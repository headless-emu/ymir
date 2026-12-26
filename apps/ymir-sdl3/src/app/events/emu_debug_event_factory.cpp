#include "emu_debug_event_factory.hpp"

#include "emu_event_factory.hpp"

#include <app/shared_context.hpp>

#include <ymir/hw/sh1/sh1.hpp>
#include <ymir/hw/sh2/sh2.hpp>
#include "../../../../common/sh2_format.hpp"
#include <ymir/hw/vdp/vdp.hpp>
#include <ymir/media/saturn_header.hpp>
#include <ymir/sys/bus.hpp>
#include <ymir/util/dev_log.hpp>

#include <fmt/format.h>

#include <algorithm>

namespace app::events::emu::debug {

namespace grp {
    struct base {
        static constexpr bool enabled = true;
        static constexpr devlog::Level level = devlog::level::debug;
        static constexpr std::string_view name = "Emulator";
    };
} // namespace grp

EmuEvent ExecuteSH2Division(bool master, bool div64) {
    if (div64) {
        return RunFunction([=](SharedContext &ctx) {
            auto &sh2 = ctx.saturn.GetSH2(master);
            sh2.GetProbe().ExecuteDiv64();
        });
    } else {
        return RunFunction([=](SharedContext &ctx) {
            auto &sh2 = ctx.saturn.GetSH2(master);
            sh2.GetProbe().ExecuteDiv32();
        });
    }
}

EmuEvent WriteMainMemory(uint32 address, uint8 value, bool enableSideEffects) {
    if (enableSideEffects) {
        return RunFunction([=](SharedContext &ctx) { ctx.saturn.GetMainBus().Write<uint8>(address, value); });
    } else {
        return RunFunction([=](SharedContext &ctx) { ctx.saturn.GetMainBus().Poke<uint8>(address, value); });
    }
}

EmuEvent WriteSH1Memory(uint32 address, uint8 value, bool enableSideEffects) {
    if (enableSideEffects) {
        return RunFunction([=](SharedContext &ctx) {
            auto &sh1 = ctx.saturn.GetSH1();
            sh1.GetProbe().MemWriteByte(address, value);
        });
    } else {
        return RunFunction([=](SharedContext &ctx) {
            auto &sh1 = ctx.saturn.GetSH1();
            sh1.GetProbe().MemPokeByte(address, value);
        });
    }
}

EmuEvent WriteSH2Memory(uint32 address, uint8 value, bool enableSideEffects, bool master, bool bypassCache) {
    if (enableSideEffects) {
        return RunFunction([=](SharedContext &ctx) {
            auto &sh2 = ctx.saturn.GetSH2(master);
            sh2.GetProbe().MemWriteByte(address, value, bypassCache);
        });
    } else {
        return RunFunction([=](SharedContext &ctx) {
            auto &sh2 = ctx.saturn.GetSH2(master);
            sh2.GetProbe().MemPokeByte(address, value, bypassCache);
        });
    }
}

// event to output specified disasm view into a formatted output
EmuEvent DumpDisasmView(uint32 start, uint32 end, bool master, bool disasmDump, bool binaryDump) {
    return RunFunction([=](SharedContext &ctx) {
        // early return on no dump option /w message
        if (!disasmDump && !binaryDump) {
            ctx.DisplayMessage("No dump mode selected!");
            return;
        }

        // address space ranges
        constexpr uint32 kAddrMin = 0x00000000u;
        constexpr uint32 kAddrMax = 0xFFFFFFFEu;

        // align addresses
        uint32 rangeStart = start & ~1u;
        uint32 rangeEnd = end & ~1u;
        // ensure range order
        if (rangeEnd < rangeStart) {
            std::swap(rangeStart, rangeEnd);
        }
        // clamp bounds
        rangeStart = std::clamp(rangeStart, kAddrMin, kAddrMax);
        rangeEnd = std::clamp(rangeEnd, kAddrMin, kAddrMax);
        if (rangeStart > rangeEnd) {
            // should never happen, handle anyway
            ctx.DisplayMessage("Invalid disassembly range");
            return;
        }

        // fetch dump path, try creating dir
        const auto dumpPath = ctx.profile.GetPath(ProfilePath::Dumps);
        std::error_code ec{};
        std::filesystem::create_directories(dumpPath, ec);
        if (ec) {
            devlog::warn<grp::base>("Could not create dump directory {}: {}", dumpPath, ec.message());
            ctx.DisplayMessage("Failed to create dump directory");
            return;
        }

        // add prefix for msh-2/ssh-2
        const char sh2Prefix = master ? 'm' : 's';

        // sanitize string for safe filesystem use
        auto sanitizeFilename = [](std::string_view input, size_t maxLen = 32) -> std::string {
            std::string result;
            result.reserve(std::min(input.size(), maxLen));
            for (char c : input) {
                if (result.size() >= maxLen)
                    break;
                if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') {
                    result += c;
                } else if (!result.empty() && result.back() != '_') {
                    result += '_';
                }
            }
            while (!result.empty() && result.back() == '_') {
                result.pop_back();
            }
            return result.empty() ? "Unknown" : result;
        };

        // extract game identification from disc header
        std::string productNumber;
        std::string gameTitle;
        {
            std::unique_lock lock{ctx.locks.disc};
            const ymir::media::SaturnHeader &discHeader = ctx.saturn.GetDiscHeader();
            productNumber = sanitizeFilename(discHeader.productNumber, 16);
            gameTitle = sanitizeFilename(discHeader.gameTitle, 32);
        }
        if (productNumber.empty() || productNumber == "Unknown") {
            productNumber = "NoDisc";
        }
        if (gameTitle.empty() || gameTitle == "Unknown") {
            gameTitle = "NoGame";
        }

        // fetch saturn bus
        auto &bus = ctx.saturn.GetMainBus();

        // disasm dump guard
        if (disasmDump) {
            const auto outPath = dumpPath / fmt::format("{}sh2-disasm_{:08X}_{:08X}_{}_{}.txt", sh2Prefix, rangeStart,
                                                        rangeEnd, productNumber, gameTitle);

            // get disasm output file stream
            std::ofstream out{outPath, std::ios::trunc};
            if (!out) {
                devlog::warn<grp::base>("Failed to open disassembly dump file {}", outPath);
                ctx.DisplayMessage("Failed to open disassembly dump file");
                return;
            }

            // iterate over address range
            for (uint32 addr = rangeStart;; addr += sizeof(uint16)) {
                // fetch opcode from bus, then disasm
                const uint16 opcode = bus.Peek<uint16>(addr);
                const auto &disasm = ymir::sh2::Disassemble(opcode);

                // write to output with newline
                out << ::app::sh2fmt::FormatInstruction(addr, opcode, disasm) << "\n";
                if (addr >= rangeEnd) {
                    break;
                }
            }

            ctx.DisplayMessage(fmt::format("{}SH2 disassembly written to {}", (master ? "M" : "S"), outPath));
        }

        // bin dump guard
        if (binaryDump) {
            // get path for binary dump
            const auto outPath = dumpPath / fmt::format("{}sh2-disasm-bindump_{:08X}_{:08X}_{}_{}.bin", sh2Prefix,
                                                        rangeStart, rangeEnd, productNumber, gameTitle);

            // get bin output file stream
            std::ofstream out{outPath, std::ios::binary | std::ios::trunc};
            if (!out) {
                devlog::warn<grp::base>("Failed to open disassembly bin dump file {}", outPath);
                ctx.DisplayMessage("Failed to open disassembly bin dump file");
                return;
            }

            for (uint32 addr = rangeStart;; addr += sizeof(uint16)) {
                // fetch opcode from bus
                const uint16 opcode = bus.Peek<uint16>(addr);

                // write to output
                const uint8 bytes[2] = {static_cast<uint8>(opcode >> 8u), static_cast<uint8>(opcode & 0xFFu)};
                out.write(reinterpret_cast<const char *>(bytes), sizeof(bytes));
                if (addr >= rangeEnd) {
                    break;
                }
            }

            ctx.DisplayMessage(fmt::format("{}SH2 bin dump written to {}", (master ? "M" : "S"), outPath));
        }
    });
}

EmuEvent AddSH2Breakpoint(bool master, uint32 address) {
    return RunFunction([=](SharedContext &ctx) {
        auto &sh2 = ctx.saturn.GetSH2(master);
        std::unique_lock lock{ctx.locks.breakpoints};
        /* TODO: const bool added = */ sh2.AddBreakpoint(address);
    });
}

EmuEvent RemoveSH2Breakpoint(bool master, uint32 address) {
    return RunFunction([=](SharedContext &ctx) {
        auto &sh2 = ctx.saturn.GetSH2(master);
        std::unique_lock lock{ctx.locks.breakpoints};
        /* TODO: const bool removed = */ sh2.RemoveBreakpoint(address);
    });
}

EmuEvent ReplaceSH2Breakpoints(bool master, const std::set<uint32> &addresses) {
    return RunFunction([=](SharedContext &ctx) {
        auto &sh2 = ctx.saturn.GetSH2(master);
        std::unique_lock lock{ctx.locks.breakpoints};
        sh2.ReplaceBreakpoints(addresses);
    });
}

EmuEvent ClearSH2Breakpoints(bool master) {
    return RunFunction([=](SharedContext &ctx) {
        auto &sh2 = ctx.saturn.GetSH2(master);
        std::unique_lock lock{ctx.locks.breakpoints};
        sh2.ClearBreakpoints();
    });
}

EmuEvent SetLayerEnabled(ymir::vdp::Layer layer, bool enabled) {
    return RunFunction([=](SharedContext &ctx) {
        auto &vdp = ctx.saturn.GetVDP();
        vdp.SetLayerEnabled(layer, enabled);
    });
}

EmuEvent VDP2SetCRAMColor555(uint32 index, ymir::vdp::Color555 color) {
    return RunFunction([=](SharedContext &ctx) {
        auto &vdp = ctx.saturn.GetVDP();
        vdp.GetProbe().VDP2SetCRAMColor555(index, color);
    });
}

EmuEvent VDP2SetCRAMColor888(uint32 index, ymir::vdp::Color888 color) {
    return RunFunction([=](SharedContext &ctx) {
        auto &vdp = ctx.saturn.GetVDP();
        vdp.GetProbe().VDP2SetCRAMColor888(index, color);
    });
}

} // namespace app::events::emu::debug
