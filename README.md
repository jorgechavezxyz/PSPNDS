# PSPNDS

Accuracy-first Nintendo DS emulator for PlayStation Portable.

The emulation core is current upstream DeSmuME, pinned in `PINNED.txt`. DSonPSP and Xiro's DeSmuME-PSP experimental tree are vendored as PSP engineering references.

To continue from the current state, start with `docs/handoff.md`, then `docs/compat.md`.

## Requirements

- PSP-2000 or later (64 MB RAM)
- `pspdev` toolchain (`~/pspdev`)
- PPSSPP for desktop testing
- Homebrew or legally dumped `.nds` files

## Build

```sh
export PSPDEV="$HOME/pspdev"
export PATH="$PSPDEV/bin:$PATH"
make oracle
make homebrew
make psp
```

`make oracle` builds a desktop interpreter frontend from the same DeSmuME SHA.
`make psp` produces `build/psp/EBOOT.PBP`.

## Run in PPSSPP

Copy `build/psp/EBOOT.PBP` to `ms0:/PSP/GAME/PSPNDS/` and put ROMs in `ms0:/PSP/GAME/PSPNDS/ROMS/`.

Marker files next to the EBOOT turn on test features. None are needed to play.

- `pspnds-debug`: write logs and dump `frame_top.ppm` / `frame_bot.ppm` for comparison with the desktop oracle. The dump happens after 30 frames, or after the number written in the file. The DS clock then runs from emulated time, so runs repeat exactly
- `pspnds-interpreter`: use the interpreter instead of the dynarec
- `pspnds-blocksize`: dynarec block size, 1 to 16. The default is 1. Idle-loop skipping only works at 1
- `pspnds-noidle`: turn off idle-loop skipping
- `pspnds-serial`: keep every job on the main CPU
- `pspnds-arm7-parallel`: run ARM7 on the worker thread. Experimental

## Controls

- D-Pad / analog: DS D-Pad, or stylus cursor while Select is held
- Cross/Circle/Square/Triangle: B/A/Y/X
- L/R: L/R
- Start: Start
- Select: tap for DS Select, hold for the stylus
- Cross while Select is held: touch the screen
- Start+Select: pause menu
- Pause: Triangle stacked, Square swap, Circle top, Cross bottom, Start resume, Select mute, L/R frameskip
- Pause L can set frameskip 0, the accuracy/oracle present mode
- Pause Triangle+Square toggles the 3D rasterizer
- `3D renderer` in the menus: Off, Software (matches the desktop oracle) or PSP GPU (default, much faster, not pixel exact). In `pspnds.ini` this is `3d=0`, `1` or `2`
- `2D renderer` in the menus: Software or PSP GPU (default, faster, colors can be off by a step or two). In `pspnds.ini` this is `2d=0` or `1`. Use it with the 3D renderer on PSP GPU or Off
- An existing `pspnds.ini` keeps its renderers. If it has no `3d` or `2d` line, that renderer stays on Software. The GPU renderers have not been run on a real PSP yet

## Baseline

PPSSPP 64 MB homebrew boot of `testdata/homebrew_pattern.nds` matched the desktop oracle framebuffers, including after the Xiro dynarec was wired in. Unused 666/888 brightness tables and the 3D viewer were cut from PSP BSS. GU present is skipped on frameskipped frames, and adaptive skip stays between 1 and 3 unless pause L/R overrides it.

In PPSSPP, about 14.6 MB is free after a commercial load. The ROM pager keeps a 2 MB runtime cushion. The dynarec uses one-instruction blocks, groups of register-only instructions (`pspnds-nogroup` turns these off), whole code lines that jump to each other (`pspnds-nounit`, `pspnds-nodirect` for part of them) and live cycle counts so Tetris DS, Super Mario 64 DS, and the homebrew pattern still match the save-aware desktop oracle after 30 frames. Hot ARM/Thumb control-flow and block-transfer ops run through interpreter-equivalent helpers, including ARM B. Native ARM byte and halfword loads/stores cover immediate, unshifted register-offset, and common writeback forms. Native ALU blocks bake constant cycle counts when the instruction does not need live memory timing. Cheap Thumb ALU stays on the interpreter path because a one-instruction native block was slower than the direct decode call. In PPSSPP on 2026-12-28 the Tetris DS title and the start of the Castlevania intro ran at 60 FPS, the start of the Pokemon Diamond intro at 58 and the Super Mario 64 DS title at 37. Heavier scenes are much slower: about 13 FPS in the Castlevania movie and 9 in the 3D part of the Pokemon intro. None of this has run on a real PSP yet. Profile samples put almost all frame time in `NDS_exec`; SPU time is a few dozen microseconds. Game sound plays on its own thread and is stretched at the right pitch when the game runs below full speed; the Media Engine path is compiled in and used on hardware when `me-core` can start. VFPU helpers clear framebuffers and copy/mute audio grains. Create `pspnds-interpreter` next to the EBOOT to keep the interpreter. `POLYLIST_SIZE` stays 4096 because restoring 16384 would consume the RAM the dynarec and SoftRasterizer already need.

## License

GPL-2.0-or-later, matching DeSmuME. Upstream copyright headers are preserved.
