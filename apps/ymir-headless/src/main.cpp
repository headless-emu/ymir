#include "session.hpp"

#include <ymir/util/dev_log.hpp>

#include <stb_image_write.h>

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ymir::peripheral::Button;

constexpr std::string_view kHelp = R"(Usage: ymir-headless --bios IPL.bin [DISC] (--frames N | --stdio) [options]

  --bios FILE       Saturn IPL ROM (512 KiB)
  -d, --disc FILE   Disc image (optional, also accepted as a positional path)
  --frames N        Run N frames at full speed and exit
  --screenshot PNG  Save the last frame in batch mode
  --load-state FILE Restore a .ymh checkpoint before running
  --save-state FILE Save a new .ymh checkpoint after --frames
  --stdio           Wait for commands on stdin
  --no-video        Use the null renderer, disabling screenshots
  -h, --help        Display this help

Commands: step N [BUTTON ...], screenshot PATH.png, save PATH.ymh, load PATH.ymh, quit
Debug: debug [master|slave] regs | disasm [PC|ADDR] [COUNT] | read ADDR SIZE
       debug [master|slave] istep [COUNT] | trace [COUNT] | until ADDR [FRAMES] | watch ADDR read|write|both [FRAMES]
       debug [master|slave] write ADDR HEXBYTES (work RAM only)
Addresses are hexadecimal. Counts and sizes are decimal.
Buttons: Up Down Left Right Start A B C X Y Z L R (player 1)
)";

struct Options {
    fs::path bios;
    fs::path disc;
    fs::path screenshot;
    fs::path loadState;
    fs::path saveState;
    uint64 frames = 0;
    bool interactive = false;
    bool video = true;
};

uint64 FrameCount(std::string_view text) {
    uint64 count = 0;
    const auto end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, count);
    if (ec != std::errc{} || ptr != end || count == 0) {
        throw std::invalid_argument("expected a positive frame count");
    }
    return count;
}

Options ParseOptions(const std::vector<fs::path> &args) {
    Options opts;
    for (size_t i = 0; i < args.size(); ++i) {
        const auto &arg = args[i];
        auto value = [&]() -> const fs::path & {
            if (++i == args.size() || args[i].empty()) {
                throw std::invalid_argument("missing value for " + arg.string());
            }
            return args[i];
        };
        if (arg == "--bios") {
            opts.bios = value();
        } else if (arg == "--frames") {
            opts.frames = FrameCount(value().string());
        } else if (arg == "--load-state") {
            opts.loadState = value();
        } else if (arg == "--save-state") {
            opts.saveState = value();
        } else if (arg == "--stdio") {
            opts.interactive = true;
        } else if (arg == "--no-video") {
            opts.video = false;
        } else if (arg == "--screenshot") {
            opts.screenshot = value();
        } else if (arg == "--disc" || arg == "-d" || !arg.native().starts_with('-')) {
            if (!opts.disc.empty()) {
                throw std::invalid_argument("only one disc may be specified");
            }
            opts.disc = arg == "--disc" || arg == "-d" ? value() : arg;
        } else {
            throw std::invalid_argument("unknown option: " + arg.string());
        }
    }
    if (opts.bios.empty() || opts.interactive == (opts.frames != 0)) {
        throw std::invalid_argument("specify --bios and exactly one of --frames N or --stdio");
    }
    if (!opts.screenshot.empty() && (opts.interactive || !opts.video)) {
        throw std::invalid_argument("--screenshot requires --frames and video");
    }
    if (!opts.saveState.empty() && opts.interactive) {
        throw std::invalid_argument("--save-state requires --frames");
    }
    return opts;
}

void Boot(ymir::Saturn &saturn, const Options &opts) {
    std::ifstream in(opts.bios, std::ios::binary | std::ios::ate);
    if (!in) {
        throw std::runtime_error("cannot open BIOS file");
    }
    std::vector<uint8> ipl(ymir::sys::kIPLSize);
    if (in.tellg() != static_cast<std::streamoff>(ipl.size()) ||
        !in.seekg(0).read(reinterpret_cast<char *>(ipl.data()), ipl.size())) {
        throw std::runtime_error("expected a readable 512 KiB Saturn BIOS");
    }
    saturn.LoadIPL(std::span<uint8, ymir::sys::kIPLSize>(ipl));

    // Keep each session independent of the user's profile and skip the first-boot clock prompt.
    ymir::bup::BackupMemory backup;
    backup.CreateInMemory(ymir::sys::kInternalBackupRAMSize);
    if (!saturn.mem.SetInternalBackupRAM(std::move(backup))) {
        throw std::runtime_error("cannot initialize backup RAM");
    }
    saturn.SMPC.LoadPersistentData({.STE = true});

    if (!opts.disc.empty()) {
        ymir::media::Disc disc;
        auto report = [](ymir::media::MessageType type, std::string message) {
            if (type == ymir::media::MessageType::Error || type == ymir::media::MessageType::NotValid) {
                std::cerr << message << '\n';
            }
        };
        if (!ymir::media::LoadDisc(opts.disc, disc, false, report)) {
            throw std::runtime_error("cannot load disc image");
        }
        saturn.LoadDisc(std::move(disc));
    }
    saturn.Reset(true);
}

struct Screen : headless::Session {

    void Setup(ymir::Saturn &saturn, bool render) {
        video = render;
        if (!video) {
            if (auto result = saturn.VDP.UseNullRenderer(); !result) {
                throw std::runtime_error(result.Error().message);
            }
            return;
        }
        // Complete the software frame on the emulation thread before acknowledging a step.
        saturn.configuration.swRenderer.threadedVDP1 = false;
        saturn.configuration.swRenderer.threadedVDP2 = false;
        saturn.configuration.swRenderer.threadedDeinterlacer = false;
        if (auto result = saturn.VDP.UseSoftwareRenderer(); !result) {
            throw std::runtime_error(result.Error().message);
        }
        saturn.VDP.SetSoftwareRenderCallback({this, [](uint32 *fb, uint32 w, uint32 h, void *ctx) {
                                                  auto &screen = *static_cast<Screen *>(ctx);
                                                  screen.width = w;
                                                  screen.height = h;
                                                  screen.pixels.assign(fb, fb + w * h);
                                              }});
    }

    void Save(const fs::path &path) const {
        if (pixels.empty()) {
            throw std::runtime_error("no rendered frame available");
        }
        if (path.extension() != ".png") {
            throw std::invalid_argument("expected a .png output path");
        }
        std::ofstream out(path, std::ios::binary);
        auto write = [](void *ctx, void *data, int size) {
            static_cast<std::ostream *>(ctx)->write(static_cast<const char *>(data), size);
        };
        const bool encoded = out && stbi_write_png_to_func(write, static_cast<std::ostream *>(&out), width, height, 4,
                                                           pixels.data(), width * 4);
        out.close();
        if (!encoded || !out) {
            throw std::runtime_error("cannot write screenshot");
        }
    }
};

Button ReadButtons(std::istream &input) {
    static constexpr std::pair<std::string_view, Button> names[] = {
        {"Up", Button::Up},       {"Down", Button::Down}, {"Left", Button::Left}, {"Right", Button::Right},
        {"Start", Button::Start}, {"A", Button::A},       {"B", Button::B},       {"C", Button::C},
        {"X", Button::X},         {"Y", Button::Y},       {"Z", Button::Z},       {"L", Button::L},
        {"R", Button::R},
    };
    Button buttons = Button::Default;
    for (std::string name; input >> name;) {
        auto it = std::ranges::find(names, name, &std::pair<std::string_view, Button>::first);
        if (it == std::end(names)) {
            throw std::invalid_argument("unknown button: " + name);
        }
        buttons &= ~it->second; // active low
    }
    return buttons;
}

void Run(const Options &opts) {
    Screen screen;
    auto &buttons = screen.buttons;
    auto saturn = std::make_unique<ymir::Saturn>();
    screen.Setup(*saturn, opts.video);
    auto &port = saturn->SMPC.GetPeripheralPort1();
    port.SetPeripheralReportCallback({&buttons, [](ymir::peripheral::PeripheralReport &report, void *ctx) {
                                          report.report.controlPad.buttons = *static_cast<Button *>(ctx);
                                      }});
    if (!port.ConnectControlPad()) {
        throw std::runtime_error("cannot connect control pad");
    }
    Boot(*saturn, opts);

    auto &frame = screen.frame;
    // A debugger stop can return from RunFrame before VBlank. Instruction steps can also cross it.
    saturn->VDP.GetRenderer().Callbacks.VDP2DrawFinished = {&frame, [](void *ctx) { ++*static_cast<uint64 *>(ctx); }};

    auto step = [&](uint64 count) {
        for (uint64 i = 0; i < count; ++i) {
            saturn->RunFrame();
        }
    };
    if (!opts.loadState.empty()) {
        headless::LoadCheckpoint(*saturn, screen, opts.loadState);
    }
    if (!opts.interactive) {
        buttons = Button::Default;
        step(opts.frames);
        if (!opts.saveState.empty()) {
            headless::SaveCheckpoint(*saturn, screen, opts.saveState);
        }
        if (!opts.screenshot.empty()) {
            screen.Save(opts.screenshot);
        }
        std::cout << "ok " << frame << std::endl;
        return;
    }

    std::cout << "ready " << frame << std::endl;
    for (std::string line; std::getline(std::cin, line);) {
        std::istringstream input(line);
        std::string command;
        input >> command;
        std::string result;
        try {
            if (command == "step") {
                std::string number;
                input >> number;
                const auto count = FrameCount(number);
                buttons = ReadButtons(input);
                step(count);
            } else if (command == "screenshot" || command == "save" || command == "load") {
                std::string path;
                std::getline(input >> std::ws, path);
                const fs::path file(std::u8string(path.begin(), path.end()));
                if (command == "save") {
                    headless::SaveCheckpoint(*saturn, screen, file);
                } else if (command == "load") {
                    headless::LoadCheckpoint(*saturn, screen, file);
                } else {
                    screen.Save(file);
                }
            } else if (command == "debug") {
                result = " " + headless::Debug(*saturn, input);
            } else if (command == "quit") {
                std::cout << "bye " << frame << std::endl;
                return;
            } else {
                throw std::invalid_argument("expected step, screenshot, save, load, debug or quit");
            }
            std::cout << "ok " << frame << result << std::endl;
        } catch (const std::exception &e) {
            std::string message = e.what();
            std::replace_if(
                message.begin(), message.end(), [](char c) { return c == '\n' || c == '\r'; }, ' ');
            std::cout << "error " << message << std::endl;
        }
    }
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) {
#else
int main(int argc, char **argv) {
#endif
    devlog::output = stderr;
    try {
        const std::vector<fs::path> args(argv + 1, argv + argc);
        if (std::ranges::find(args, "--help") != args.end() || std::ranges::find(args, "-h") != args.end()) {
            std::cout << kHelp;
            return 0;
        }
        Run(ParseOptions(args));
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "ymir-headless: " << e.what() << '\n';
        return 1;
    }
}
