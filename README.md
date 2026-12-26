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

On first boot with `testdata/homebrew_pattern.nds`, PSPNDS writes `frame_top.ppm` and `frame_bot.ppm` after 30 frames so the result can be compared with the desktop oracle.

## Controls

- D-Pad / analog: DS D-Pad, or stylus cursor when Select is held
- Cross/Circle/Square/Triangle: B/A/Y/X
- L/R: L/R
- Start: Start
- Select: Select, or stylus modifier
- Analog click / Note: tap stylus
- Home or Start+Select: pause menu
- Pause: Triangle stacked, Square swap, Circle top, Cross bottom, Start resume, Select mute, L/R frameskip
- Pause L can set frameskip 0, the accuracy/oracle present mode
- Pause Triangle+Square toggles the 3D rasterizer

## Baseline

PPSSPP 64 MB homebrew boot of `testdata/homebrew_pattern.nds` matched the desktop oracle framebuffers, including after the Xiro dynarec was wired in. Unused 666/888 brightness tables and the 3D viewer were cut from PSP BSS. GU present is skipped on frameskipped frames, and adaptive skip stays between 1 and 3 unless pause L/R overrides it.

After a commercial load the dynarec BSS leaves about 1.5 MB free, so the pager keeps a 4-page cache and a 2 MB runtime cushion. The dynarec uses one-instruction blocks and live cycle counts so Tetris DS, Super Mario 64 DS, and the homebrew pattern still match the save-aware desktop oracle after 30 frames. Hot ARM/Thumb control-flow and block-transfer ops run through interpreter-equivalent helpers, including ARM B. Native ARM byte and halfword loads/stores cover immediate, unshifted register-offset, and common writeback forms. Native ALU blocks bake constant cycle counts when the instruction does not need live memory timing. Cheap Thumb ALU stays on the interpreter path because a one-instruction native block was slower than the direct decode call. Tetris DS title measured 15 FPS with the dynarec in the latest PPSSPP samples, with `NDS_exec` about 0.96 s per 15 frames. Super Mario 64 DS at frame 90 measured about 3 FPS with the dynarec. Profile samples put almost all frame time in `NDS_exec`; SPU time is a few dozen microseconds. Audio output runs on a worker thread in PPSSPP; the Media Engine path is compiled in and used on hardware when `me-core` can start. VFPU helpers clear framebuffers and copy/mute audio grains. Create `pspnds-interpreter` next to the EBOOT to keep the interpreter. `POLYLIST_SIZE` stays 4096 because restoring 16384 would consume the RAM the dynarec and SoftRasterizer already need.

## License

GPL-2.0-or-later, matching DeSmuME. Upstream copyright headers are preserved.
