# Compatibility notes

Interpreter is the accuracy oracle. JIT, when enabled, must fall back to the interpreter on any mismatch.

Runtime core: TASEmulators/desmume `b549f71b83287f265b6d74b9e77ef5d98a617190`.
The emulation core is current DeSmuME. Xiro's MIPS dynarec is compiled against that core; the 2015 DeSmuME-PSP tree remains an engineering reference.

## Accuracy rebase

The PSP build uses current upstream MMU, GPU 2D, SPU, save, firmware, and game-database code from that SHA, with these hardware-fit patches:

- DS-mode 4 MB main RAM and a 64 KB ARM9 register window
- `POLYLIST_SIZE` 4096
- ROM streaming through the Memory Stick pager (`loadToMemory = false`)
- SoftRasterizer on the emulation thread (`num_cores = 1`)
- FreeBIOS / no external BIOS requirement

Desktop oracle and PPSSPP homebrew dumps matched exactly after 30 frames:

- Top: 1024 green pixels, 48128 red pixels
- Bottom: 1024 white pixels, 48128 blue pixels

## Homebrew baseline (PPSSPP, 64 MB / MEMSIZE=1)

| Title | Boots | Graphics | Audio | Input | Save | FPS (PPSSPP) | CPU | Notes |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| homebrew_pattern.nds | yes | matches oracle | sceAudio-thread | mapped | `.dsv` next to ROM | 5 | dynarec | Pattern ROM, 1044 bytes. GU colors and HUD verified |
| homebrew_pattern_b.nds | yes | same pattern | sceAudio | browser load | `.dsv` next to ROM | 3 | interpreter | Loaded from ROM browser |

Measured RAM on the PPSSPP 64 MB profile after the BSS cuts and dynarec:

- ELF BSS about 34.0 MB, including the 4 MB mapped JIT tables and a 2 MB code cache
- Heap probe before `NDS_Init`: 19169280 bytes
- Heap probe after `NDS_Init`: 15589376 bytes
- Heap probe after ROM load: 1888256 bytes
- Pager cache after load: 131120 bytes, 4 pages
- Homebrew pager traffic: 181 hits, 1 miss

A 2 MB host pager test read every byte correctly with 64 misses and 449 hits.

## Commercial dumps (PPSSPP, 64 MB / MEMSIZE=1)

These titles were loaded from the user's own dumps. The dumps stay outside the git repo.

| Title | Size | Boots | Graphics vs oracle | Save | FPS (PPSSPP) | Notes |
| --- | --- | --- | --- | --- | --- | --- |
| Tetris DS | 16 MB | yes | frame 30 screens and PCs match the save-aware oracle | `tetris_ds.dsv` | 15 | Dynarec title profile. Oracle compares load the same `.dsv` |
| Super Mario 64 DS | 16 MB | yes | frame 30 screens and PCs match the save-aware oracle | `mario64ds.dsv` | 3 | Frame 90 sample with 3D on. Earlier title measurements were higher |
| Castlevania: Dawn of Sorrow | 64 MB | yes | title screens match | yes | 5 | Earlier interpreter measurement, before the dynarec pass |
| Pokemon Diamond | 64 MB | yes | copyright at frame 600 matches oracle exactly; later logo and Twinleaf title appear | `pokemon_diamond.dsv` | 3-4 | Boot is slow: white, copyright, black fade, logo, then title. Screenshots taken during the fade look black even though the CPU is running |

Pager cache after the dynarec pass is 131120 bytes / 4 pages. Free RAM after load is about 1.46 MB.

## Profile

PPSSPP samples over one second:

| Title | CPU | FPS | `NDS_exec` | SPU | Present | 3D | Free RAM |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Tetris DS title | interpreter | 14 | ~0.99 s / 14 frames | ~14 us | ~18 ms | on | ~1.6 MB |
| Tetris DS title | dynarec | 15 | ~0.96 s / 15 frames | ~11 us | ~34 ms | on | ~1.5 MB |
| Super Mario 64 DS frame 90 | interpreter | 3 | ~1.08 s / 3 frames | ~2 us | ~11 ms | on | ~1.6 MB |
| Super Mario 64 DS title | interpreter | 13-14 | ~1.0 s / 13-14 frames | ~10 us | ~11-37 ms | off | ~24.4 MB before dynarec BSS |
| Super Mario 64 DS frame 90 | dynarec | 3 | ~1.13 s / 3 frames | ~1 us | ~6 ms | on | ~1.6 MB |

`NDS_exec` is the frame budget. SPU is negligible. Null 3D raises Mario from 8 FPS to 13-14 FPS on the interpreter, so SoftRasterizer is a real cost, but the ARM interpreter is still the larger share.

## Performance path

- Display: GU textures from DS BGR555 `nativeBuffer16`, with a software 555-to-565 fallback
- Frameskip: default 1 after frame 30, adaptive 1-3, adjustable 0-3 from the pause menu. Skip 0 presents every frame
- GU present is skipped on frameskipped frames
- VFPU: 16-byte framebuffer clears and audio grain copy/mute
- Audio: Media Engine drains `sceAudio` on hardware. PPSSPP currently cannot load `me-core`, so PPSSPP uses the `sceAudio-thread` fallback
- Optional BIOS: `biosnds9.bin` and `biosnds7.bin` next to the EBOOT, in `ROMS/`, or `ms0:/PSP/GAME/PSPNDS/`

## JIT

Xiro's MIPS dynarec is compiled against current DeSmuME's `HAVE_JIT` dispatch, with the mapped tables shrunk to 4 MB DS RAM. Blocks stay at one instruction so each CPU still yields on the interpreter schedule. Native memory blocks charge live memory-timing cycles before the instruction runs, then add fetch cycles after prefetch. Native ALU blocks bake constant execute cycles and only finish fetch timing after the instruction. Hot BL, B, BX, LDMIA, STMIA, Thumb BL/BX/LDR literal, and ARM CMP/TST ops use interpreter-equivalent helpers. ARM LDRB/STRB, unshifted register-offset loads/stores, and LDRH/STRH writeback forms compile natively when the destination is not PC. Cheap Thumb ALU stays interpreted because a one-instruction native block paid more than the direct decode call. Interpreted instructions call the same decode path as the interpreter. When one CPU is behind the other, the dynarec keeps running that CPU until it catches up and updates `nds_timer` after every instruction, which matches the interpreter loop.

Homebrew, Tetris DS, and Super Mario 64 DS frame-30 dumps matched the desktop oracle with the dynarec enabled. Those commercial compares loaded the same `.dsv` files as the oracle. A 16-instruction block still diverged on Tetris boot, so the block size stays 1. The interpreter remains available through `pspnds-interpreter`, and the dynarec stays off if less than 768 KB is free after load.

`POLYLIST_SIZE` remains 4096. Restoring 16384 is not safe while SoftRasterizer and the dynarec BSS are both resident.

PPSSPP is the daily test bed. Media Engine and cycle-accurate speed need real hardware.
