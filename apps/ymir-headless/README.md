# Ymir headless

`ymir-headless` runs a Sega Saturn without a window, audio device, or desktop session. It uses the core's software renderer by default. Each process starts with fresh in-memory backup RAM and skips the clock setup prompt. Use a [checkpoint](debugging.md) to retain progress across runs. The runner leaves the SDL profile untouched.

See [Checkpoints and SH-2 debugging](debugging.md) for batch resume, instruction stepping, disassembly, memory, breakpoints and watchpoints.

## Run a fixed number of frames

Supply a 512 KiB Saturn IPL ROM and optionally a disc image. Use a positional path or `--disc FILE` for CHD, CUE, CCD, MDS, or ISO images. The core selects the region from the disc.

```sh
ymir-headless --bios "Saturn.bin" "game.cue" --frames 1500 --screenshot title.png
ymir-headless --bios "Saturn.bin" --frames 600 --no-video
```

The process runs at full speed, prints `ok N` on completion, and exits with status 0. Startup and batch errors go to stderr and return status 1. Screenshots overwrite the specified `.png` file. Create its parent directory first.

Use `--no-video` to skip drawing. This disables screenshots and may change behavior in games that read graphics data back from the framebuffer.

## Control a running session

```sh
ymir-headless --bios "Saturn.bin" "game.cue" --stdio
```

Wait for `ready 0`, then send one command per line. Each command produces one flushed line on stdout. The emulator stays paused between commands.

```text
step 1500
step 8 Start
step 120
screenshot menu screen.png
quit
```

| Command | Behavior |
| --- | --- |
| `step N [BUTTON ...]` | Advance a positive number of frames holding exactly these player 1 buttons. Omit buttons to release all. |
| `screenshot PATH.png` | Write the latest rendered frame. Use a UTF-8 path without quotes, including any spaces. Step at least once first. |
| `save PATH.ymh` | Create a new checkpoint, including the current image and backup RAM. |
| `load PATH.ymh` | Restore a checkpoint without advancing. |
| `debug [master|slave] COMMAND` | Inspect or step a CPU. Returns a JSON object after the frame count. |
| `quit` | Print `bye N` and exit. Closing stdin also ends the session. |

Button names are case-sensitive. Use `Up Down Left Right Start A B C X Y Z L R`. For example, `step 6 Right A` holds Right and A together for six frames.

A successful step or capture returns `ok N` with the cumulative frame count. Invalid commands return `error MESSAGE` and leave the session open. Keep stderr separate from stdout.

## Build and test

Run these commands from the repository root with a C++20 compiler, CMake 3.28 or later, and Ninja. On Windows use an x64 Visual Studio developer shell.

```sh
git submodule update --init vendor/mio vendor/fmt vendor/concurrentqueue/concurrentqueue vendor/xxHash/xxHash vendor/libchdr/libchdr vendor/stb/stb
cmake -S . -B build-headless -G Ninja -DCMAKE_BUILD_TYPE=Release -DYmir_HEADLESS_ONLY=ON -DYmir_ENABLE_DEVLOG=OFF -DYmir_ENABLE_IPO=OFF -DYmir_FF_HOST_CD_DRIVES=OFF
cmake --build build-headless --target ymir-headless
ctest --test-dir build-headless -R ymir-headless --output-on-failure
```

The headless build uses an installed cereal CMake package when available. Otherwise CMake downloads the pinned cereal 1.3.2 headers on first configure. For offline builds, point `FETCHCONTENT_SOURCE_DIR_CEREAL` at an extracted cereal source directory.

The executable is in `build-headless/apps/ymir-headless/`. The headless-only build skips SDL, vcpkg, and GPU shader compilers. Standard desktop builds also include the `ymir-headless` target. Library-only builds omit all frontends.

CTest registers the CLI tests when Python 3.8 or later is available and `Ymir_ENABLE_TESTS` is on. They generate a tiny SH-2 loop in a temporary ROM and require no game files.
