#include "session.hpp"

#include "../../common/sh2_format.hpp"

#include <charconv>
#include <iterator>
#include <optional>
#include <stdexcept>

namespace headless {
namespace {

    using Probe = ymir::sh2::SH2::Probe;
    using Break = ymir::debug::DebugBreakInfo;
    using Flags = ymir::debug::WatchpointFlags;

    uint32 Number(std::string_view text, int base, uint32 limit = UINT32_MAX) {
        if (base == 16 && (text.starts_with("0x") || text.starts_with("0X"))) {
            text.remove_prefix(2);
        }
        uint32 value = 0;
        const auto end = text.data() + text.size();
        const auto [ptr, ec] = std::from_chars(text.data(), end, value, base);
        if (ec != std::errc{} || ptr != end || value > limit || (base == 10 && value == 0)) {
            throw std::invalid_argument(base == 16 ? "invalid hex value" : "invalid count or size");
        }
        return value;
    }

    void CheckRange(uint32 address, uint32 length) {
        if (length - 1 > UINT32_MAX - address) {
            throw std::invalid_argument("address range wraps");
        }
    }

    std::string Registers(const Probe &p) {
        std::string out = fmt::format(R"("pc":"{:08X}","pr":"{:08X}","sr":"{:08X}","gbr":"{:08X}","vbr":"{:08X}",)",
                                      p.PC(), p.PR(), p.SR().u32, p.GBR(), p.VBR());
        out += fmt::format(R"("mach":"{:08X}","macl":"{:08X}","delay_slot":{},"sleep":{})", p.MAC().H, p.MAC().L,
                           p.IsInDelaySlot(), p.GetSleepState());
        if (p.IsInDelaySlot()) {
            out += fmt::format(R"(,"target":"{:08X}")", p.DelaySlotTarget());
        }
        for (uint8 i = 0; i < 16; ++i) {
            out += fmt::format(R"(,"r{}":"{:08X}")", i, p.R(i));
        }
        return out;
    }

    std::string Instruction(const Probe &p, uint32 address) {
        const auto opcode = p.PeekInstruction(address, false);
        return app::sh2fmt::FormatInstruction(address, opcode, ymir::sh2::Disassemble(opcode));
    }

    std::string Disassemble(const Probe &p, uint32 address, uint32 count) {
        CheckRange(address, count * 2);
        if (address & 1) {
            throw std::invalid_argument("SH-2 instruction address must be even");
        }
        std::string lines = R"("instructions":[)";
        for (uint32 i = 0; i < count; ++i, address += 2) {
            if (i) {
                lines += ',';
            }
            lines += '"' + Instruction(p, address) + '"';
        }
        return lines + "]";
    }

    std::string Read(const Probe &p, uint32 address, uint32 count) {
        CheckRange(address, count);
        std::string data;
        data.reserve(count * 2);
        for (uint32 i = 0; i < count; ++i) {
            fmt::format_to(std::back_inserter(data), "{:02X}", p.MemPeekByte(address + i, false));
        }
        return data;
    }

    std::string Write(Probe &p, uint32 address, std::string_view hex) {
        if (hex.empty() || hex.size() > 2048 || hex.size() % 2 != 0) {
            throw std::invalid_argument("expected 1-1024 bytes as contiguous hex pairs");
        }
        const auto count = static_cast<uint32>(hex.size() / 2);
        // Limit pokes to the two physical 1 MiB work RAM banks and their uncached aliases.
        const uint32 physical = address & ~0x20000000u;
        const uint32 bank = physical & 0xFFF00000u;
        if ((bank != 0x00200000 && bank != 0x06000000) || physical - bank + count > 0x100000) {
            throw std::invalid_argument("write must stay within one work RAM bank");
        }
        std::vector<uint8> bytes;
        for (size_t i = 0; i < hex.size(); i += 2) {
            bytes.push_back(static_cast<uint8>(Number(hex.substr(i, 2), 16, 255)));
        }
        const auto old = Read(p, address, count);
        for (uint32 i = 0; i < count; ++i) {
            p.MemPokeByte(address + i, bytes[i], false);
        }
        return fmt::format(R"("address":"{:08X}","previous":"{}","data":"{}")", address, old, Read(p, address, count));
    }

    // Keep the expensive tracing mode and the stop callback scoped to one bounded run.
    struct DebugRun {
        ymir::Saturn &saturn;
        ymir::sh2::SH2 &cpu;
        std::optional<Break> stop;

        DebugRun(ymir::Saturn &saturn, ymir::sh2::SH2 &cpu)
            : saturn(saturn)
            , cpu(cpu) {
            saturn.EnableDebugTracing(true);
            saturn.SetDebugBreakRaisedCallback({this, [](const Break &info, void *ctx) {
                                                    auto &run = *static_cast<DebugRun *>(ctx);
                                                    if (!run.stop) {
                                                        run.stop = info;
                                                    }
                                                }});
        }

        ~DebugRun() {
            cpu.ClearBreakpoints();
            cpu.ClearWatchpoints();
            saturn.SetDebugBreakRaisedCallback({});
            saturn.EnableDebugTracing(false);
        }

        std::string Run(uint32 frames) {
            for (uint32 i = 0; i < frames && !stop; ++i) {
                saturn.RunFrame();
            }
            if (!stop) {
                return R"("reason":"limit")";
            }
            const auto &d = stop->details;
            auto reason = [](std::string_view name, const auto &event) {
                return fmt::format(R"("reason":"{}","stop_cpu":"{}","stop_pc":"{:08X}")", name,
                                   event.master ? "master" : "slave", event.pc);
            };
            switch (stop->event) {
            case Break::Event::SH2Breakpoint: return reason("breakpoint", d.sh2Breakpoint);
            case Break::Event::SH2IllegalPC: return reason("illegal_pc", d.sh2IllegalPC);
            case Break::Event::SH2UnalignedPC: return reason("unaligned_pc", d.sh2UnalignedPC);
            case Break::Event::SH2Watchpoint: {
                const auto &w = d.sh2Watchpoint;
                return reason("watchpoint", w) + fmt::format(R"(,"address":"{:08X}","access":"{}","size":{},"mask":{})",
                                                             w.address, w.write ? "write" : "read", w.size, w.mask);
            }
            }
            throw std::runtime_error("unknown SH-2 debug stop");
        }
    };

} // namespace

std::string Debug(ymir::Saturn &saturn, std::istream &input) {
    std::string op;
    input >> op;
    const bool slave = op == "slave";
    if (slave || op == "master") {
        input >> op;
    }
    auto &cpu = slave ? saturn.slaveSH2 : saturn.masterSH2;
    auto &probe = cpu.GetProbe();
    std::vector<std::string> args;
    for (std::string arg; input >> arg;) {
        args.push_back(arg);
    }

    std::string result;
    if (op == "regs" && args.empty()) {
        result = Registers(probe);
    } else if (op == "disasm" && args.size() <= 2) {
        const auto addr = args.empty() || args[0] == "pc" || args[0] == "PC" ? probe.PC() : Number(args[0], 16);
        result = Disassemble(probe, addr, args.size() < 2 ? 8 : Number(args[1], 10, 128));
    } else if (op == "read" && args.size() == 2) {
        const auto addr = Number(args[0], 16);
        result = fmt::format(R"("address":"{:08X}","data":"{}")", addr, Read(probe, addr, Number(args[1], 10, 4096)));
    } else if (op == "write" && args.size() == 2) {
        result = Write(probe, Number(args[0], 16), args[1]);
    } else if ((op == "istep" || op == "trace") && args.size() <= 1) {
        const bool trace = op == "trace";
        const auto count = args.empty() ? 1 : Number(args[0], 10, trace ? 256 : 100000);
        if (slave && !saturn.slaveSH2Enabled) {
            throw std::invalid_argument("slave SH-2 is disabled");
        }
        std::string lines;
        uint32 steps = 0;
        while (steps < count && (!slave || saturn.slaveSH2Enabled)) {
            if (trace) {
                if (steps) {
                    lines += ',';
                }
                lines += '"' + Instruction(probe, probe.PC()) + '"';
            }
            if (slave) {
                saturn.StepSlaveSH2();
            } else {
                saturn.StepMasterSH2();
            }
            ++steps;
        }
        result = fmt::format(R"("steps":{},)", steps) + Registers(probe);
        if (trace) {
            result += R"(,"trace":[)" + lines + "]";
        }
    } else if ((op == "until" && (args.size() == 1 || args.size() == 2)) ||
               (op == "watch" && (args.size() == 2 || args.size() == 3))) {
        const auto address = Number(args[0], 16);
        const bool watch = op == "watch";
        const auto frames = args.size() > (watch ? 2u : 1u) ? Number(args.back(), 10, 3600) : 60;
        DebugRun run(saturn, cpu);
        if (watch) {
            const auto &mode = args[1];
            if (mode != "read" && mode != "write" && mode != "both") {
                throw std::invalid_argument("expected read, write or both");
            }
            cpu.AddWatchpoint(address, mode == "read"    ? Flags::Read
                                       : mode == "write" ? Flags::Write
                                                         : Flags::Read | Flags::Write);
        } else {
            if (address & 1) {
                throw std::invalid_argument("SH-2 instruction address must be even");
            }
            cpu.AddBreakpoint(address);
        }
        result = run.Run(frames);
        result += "," + Registers(probe);
    } else {
        throw std::invalid_argument("invalid debug command or arguments");
    }
    return fmt::format(R"({{"cpu":"{}","enabled":{},{}}})", slave ? "slave" : "master",
                       !slave || saturn.slaveSH2Enabled, result);
}

} // namespace headless
