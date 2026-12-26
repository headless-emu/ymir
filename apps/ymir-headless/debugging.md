# Headless checkpoints and SH-2 debugger

Start the runner with `--stdio` and the same BIOS and disc used for gameplay. Send one line at a time. The guest waits between commands. The runner reports `ok N` for a checkpoint operation and `ok N {JSON}` for a debugger command. N counts completed video frames. Failed requests return `error MESSAGE` and leave the command loop open.

## Checkpoints

```text
step 1500
save before menu.ymh
step 5 Start
step 120
load before menu.ymh
screenshot restored.png
```

- `save PATH.ymh` creates a new file. Create the directory first. A second save to the same path fails to protect the original. Use unquoted UTF-8 paths in the command stream.
- `load PATH.ymh` restores the core, backup RAM, SMPC settings, pad state, last completed image and frame counter. It does not advance the guest. A capture immediately after loading shows the saved frame. No image is available before the first frame or in null video mode.
- For batch runs, `--load-state FILE` restores before execution. `--frames N` then advances N more frames with neutral input. `--save-state FILE` writes the result after those frames. With `--stdio --load-state FILE` the startup reply is `ready N` at the checkpoint frame.

```sh
ymir-headless --bios Saturn.bin game.cue --frames 900 --save-state boot.ymh
ymir-headless --bios Saturn.bin game.cue --load-state boot.ymh --frames 30 --screenshot frame930.png
```

Use trusted local checkpoints from the same build and video mode. The headless `.ymh` container uses Ymir's versioned core serializer with additional session data and a checksum. SDL save slots use a different container. The loader checks file integrity, IPL and Ymir disc hashes, and core compatibility before replacing the session. Ymir identifies discs by their first 16 data sectors and volume descriptors. Patches elsewhere can share this ID. Boot a rebuilt patch from scratch to verify its contents. The host clock can also affect replay.

## CPU commands

Use `debug [master|slave] COMMAND`. The default CPU is the master SH-2. Addresses are hex, optionally prefixed with `0x`. Counts, sizes and frame budgets are decimal. Read-only probes use side-effect-free accessors. No launch flag is necessary.

| Example | Result |
| --- | --- |
| `debug regs` | PC, PR, SR, GBR, VBR, MACH, MACL, R0 through R15, delay slot and sleep status |
| `debug slave regs` | Slave registers and `enabled`. Games may leave the slave powered off. |
| `debug disasm pc 8` | Decode eight instructions at PC. Substitute an even address. The default count is 8, maximum 128. |
| `debug istep 1` | Step the selected SH-2 and return registers. Default 1, maximum 100000. |
| `debug trace 12` | Record the instruction at PC before each step and return final registers. Maximum 256. |
| `debug until 060100DE 30` | Resume to the next arrival at this even PC with a 30-frame budget. |
| `debug watch 060406C8 read 10` | Stop before an instruction accessing this byte. Access can be `read`, `write` or `both`. |
| `debug read 06001000 16` | Return 1–4096 bytes in memory order as hex. |
| `debug write 06001000 11223344` | Write 1–1024 hex byte pairs to work RAM. Return the previous bytes and readback. |

The addresses above illustrate syntax and depend on the game. Writes are limited to 00200000–002FFFFF and 06000000–060FFFFF, plus their uncached aliases at 20200000 and 26000000. Save first. A data edit does not flush cached instructions or rewrite a disc.

Instruction stepping also advances other emulated components. A sleeping CPU or an interrupt can affect the observed PC. To step the slave it must be enabled. Debugger execution keeps the last pad state until a new frame input replaces it.

Breakpoints and watchpoints apply to one run, with a default budget of 60 frames and maximum 3600. Ymir checks the upcoming PC after executing an instruction, so an address already at PC targets its next occurrence. The watchpoint covers one byte including wider accesses overlapping it. Check `reason` for `breakpoint`, `watchpoint`, `limit`, `illegal_pc` or `unaligned_pc`. A limit advances time. On a hit, inspect `stop_cpu` and `stop_pc`. The register fields belong to the requested CPU. Watchpoints also report access direction, start address, size and matching byte mask. A stop can occur mid-frame. Screenshots show the last completed frame until the next video update.
