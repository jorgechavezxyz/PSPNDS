# Handoff

This is the pickup note for PSPNDS. Read this, then `README.md` and `docs/compat.md`.

## Goal

Accuracy-first Nintendo DS emulator for PSP-2000 and later (64 MB RAM). The source of truth is current desktop DeSmuME, not the old PSP ports. Speed work comes after the core matches that oracle. Do not dumb games down or drop accuracy to chase FPS.

Full-speed melonDS-class accuracy is not realistic on a 333 MHz Allegrex with 64 MB RAM. PPSSPP is the daily test bed. Media Engine, VFPU, cache, and timing still need a real-hardware pass.

## Pinned trees

See `PINNED.txt`.

- Runtime core: TASEmulators/desmume `b549f71b83287f265b6d74b9e77ef5d98a617190`
- PSP JIT / frontend reference: Xiro28/DesmumePSPExperimental `4a549e319ccc07791a5053009386d174cdbabbdf`
- UX / old-core reference: PSP-Archive/DSonPSP `d55b99780fbc9d2af2c88e8847138f57c0b761b4`

`third_party/desmume` is the runtime core. The Xiro and DSonPSP trees are vendored references, not the emulation core.

## Layout

- `src/core/` PSP adaptations: ROM pager, memory budget, dynarec glue
- `src/core/jit/` Xiro MIPS dynarec, rebased onto current DeSmuME and forced to one-instruction blocks
- `src/frontend/psp/` native boot, ROM browser, input, GU present, audio, pause menu
- `src/frontend/host/oracle.cpp` desktop interpreter frontend
- `tools/make_homebrew_rom.py` builds `testdata/homebrew_pattern.nds`
- `tools/ppsspp/run.sh` copies the EBOOT onto a PPSSPP memstick
- `docs/compat.md` measured compatibility, RAM, and profile notes

Commercial dumps and battery saves stay outside this repo.

## Build and test

```sh
export PSPDEV="$HOME/pspdev"
export PATH="$PSPDEV/bin:$PATH"
make oracle
make homebrew
make psp
make compare
```

`make compare` runs the homebrew ROM on the desktop oracle for 30 frames and writes `build/oracle-out/frame_top.ppm` and `frame_bot.ppm`.

PSP build output is `build/psp/EBOOT.PBP`. Copy it to `ms0:/PSP/GAME/PSPNDS/` and put ROMs in `ms0:/PSP/GAME/PSPNDS/ROMS/`. On first homebrew boot, PSPNDS writes `frame_top.ppm` and `frame_bot.ppm` after 30 frames.

Create `pspnds-interpreter` next to the EBOOT to keep the interpreter. The dynarec also stays off if less than 768 KB is free after load.

Oracle compares for commercial titles must load the same `.dsv` the PSP build wrote. A fresh boot without that save will not match.

## Accuracy rules that are currently load-bearing

- Interpreter is the oracle. A JIT mismatch is a bug.
- Dynarec blocks stay at size 1. A 16-instruction block diverged on Tetris DS boot.
- `CommonSettings.advanced_timing` stays true.
- `CommonSettings.loadToMemory` stays false. ROMs stream through the 32 KB page cache.
- `POLYLIST_SIZE` stays 4096. Restoring 16384 is not safe while SoftRasterizer and the dynarec BSS are both resident.
- Cheap Thumb ALU stays on the interpreter path. Compiling those ops as size-1 native blocks dropped Tetris title from 15 FPS to 12 FPS.
- Native memory blocks charge live MMU cycles before the instruction, then finish fetch cycles after prefetch.
- When one CPU is behind the other, the dynarec keeps running that CPU until it catches up and updates `nds_timer` after every instruction.

## Current measured state

PPSSPP 64 MB profile, latest notes in `docs/compat.md`:

- Homebrew pattern matches the desktop oracle after 30 frames
- Tetris DS frame 30 screens and PCs match the save-aware oracle; title about 15 FPS with dynarec
- Super Mario 64 DS frame 30 screens and PCs match; frame 90 about 3 FPS with 3D on
- Castlevania: Dawn of Sorrow 64 MB boots; earlier interpreter title measurement was about 5 FPS
- Pokemon Diamond 64 MB boots; copyright at frame 600 matches the oracle
- After a commercial load the dynarec leaves about 1.46 MB free; pager cache is 4 pages
- Almost all frame time is in `NDS_exec`. SPU is negligible. SoftRasterizer is a real cost on Mario, but ARM emulation is still the larger share
- Dynarec is only about as fast as the interpreter on Tetris title (15 vs 14 FPS)

## What is already in the tree

- Current DeSmuME core on PSP, with DS-mode 4 MB main RAM
- Desktop oracle and save-aware commercial compares
- ROM pager with a 2 MB heap cushion
- Xiro MIPS dynarec wired to current `HAVE_JIT` dispatch
- Hot helpers for ARM B/BL/BX/LDMIA/STMIA/CMP/TST and Thumb BL/BLX/BX/LDR literal
- Native ARM byte/halfword loads and stores for immediate, unshifted register-offset, and common writeback forms
- GU present from DS BGR555 `nativeBuffer16`
- Dual audio: Media Engine on hardware, `sceAudio-thread` fallback in PPSSPP
- VFPU framebuffer clears and audio grain copy/mute
- `.dsv` saves next to the ROM

## What to do next

1. Keep oracle matches while cutting ARM time. Size-1 dynarec overhead is the current ceiling.
2. Find remaining hot interpreted ops that can compile or use helpers without breaking Tetris/Mario/homebrew frame-30 matches.
3. Re-measure Castlevania and Pokemon Diamond after the dynarec pass. Those FPS notes are older.
4. Run a real PSP-2000+ hardware pass for Media Engine audio, cache, and timing. PPSSPP cannot load `me-core`.
5. Only after accuracy holds, try larger dynarec blocks with a proven interleaving scheme.

Do not raise block size, turn off advanced timing, load whole ROMs into RAM, or skip ARM7/3D work unless a later accuracy check still matches the oracle.
