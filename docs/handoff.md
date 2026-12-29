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
- `src/frontend/psp/` native boot, ROM browser, GU present, audio
  - `ui.cpp` game list, loading, pause menu. `ui_settings.cpp` settings, button mapping, custom layout. `ui_draw.cpp` drawing and menu input
  - `ui_config.cpp` settings file, and `ui_place_screens()`, the only place that knows where the DS screens go
  - `pad_map.cpp` PSP buttons and stick to DS buttons, stylus and shortcuts. It has no PSP calls, so it can be tested on a desktop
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

PSP build output is `build/psp/EBOOT.PBP`. Copy it to `ms0:/PSP/GAME/PSPNDS/` and put ROMs in `ms0:/PSP/GAME/PSPNDS/ROMS/`. With a `pspnds-debug` file next to the EBOOT, PSPNDS writes `frame_top.ppm` and `frame_bot.ppm` after 30 frames.

Create `pspnds-interpreter` next to the EBOOT to keep the interpreter. The dynarec also stays off if less than 768 KB is free after load. Create `pspnds-serial` to keep ARM and SoftRasterizer on the main CPU. Create `pspnds-arm7-parallel` to run ARM7 on the worker. It reaches the Media Engine only in a `make psp ARM7_ON_ME=1` build. Create `pspnds-debug` for logs, frame dumps and the state hash, and `pspnds-blocksize` holding 1 to 16 to change the dynarec block size.

Oracle compares for commercial titles must load the same `.dsv` the PSP build wrote. A fresh boot without that save will not match.

## Accuracy rules that are currently load-bearing

- Interpreter is the oracle. A JIT mismatch is a bug.
- Dynarec blocks default to size 1. At that size, groups of register-only instructions are compiled together (`pspnds-nogroup` turns this off). The rules for them are under "Groups of instructions" in `docs/compat.md`. Sizes 1 and 16 match the oracle state hash on all five test ROMs in PPSSPP (see `docs/compat.md`), but longer runs and hardware are still to be checked. Use `pspnds-blocksize` to test.
- On top of groups, whole lines are compiled as units that jump to each other (`pspnds-nounit` turns this off). The rules, including when to set `nds_events_changed`, are under "Units" in `docs/compat.md`.
- `CommonSettings.advanced_timing` stays true.
- `CommonSettings.loadToMemory` stays false. ROMs stream through the 32 KB page cache.
- `POLYLIST_SIZE` stays 4096. Restoring 16384 is not safe while SoftRasterizer and the dynarec BSS are both resident.
- Cheap Thumb ALU stays on the interpreter path. Compiling those ops as size-1 native blocks dropped Tetris title from 15 FPS to 12 FPS.
- Native memory blocks charge live MMU cycles before the instruction, then finish fetch cycles after prefetch.
- `emit_access_cost()` must agree with `charge_arm()` and `charge_thumb()`. Any register emitted code uses must be in the clobber list of `arm_jit_invoke()`.
- Idle-loop skipping must keep the state hash equal to the oracle. Check with and without `pspnds-noidle`.
- When one CPU is behind the other, the dynarec keeps running that CPU until it catches up and updates `nds_timer` after every instruction.

## Current measured state

PPSSPP 64 MB profile, latest notes in `docs/compat.md`:

- Homebrew pattern matches the desktop oracle after 30 frames
- Tetris DS frame 30 screens and PCs match the save-aware oracle; title about 12-15 FPS with dynarec
- Super Mario 64 DS frame 30 screens and PCs match; frame 90 about 3 FPS with 3D on
- Castlevania: Dawn of Sorrow 64 MB boots; earlier interpreter title measurement was about 5 FPS
- Pokemon Diamond 64 MB boots; copyright at frame 600 matches the oracle
- After a commercial load 12.6 to 14.2 MB is free and the pager cache is about 4.2 MB (PPSSPP)
- Almost all frame time is in `NDS_exec`. SoftRasterizer is a real cost on Mario, but ARM emulation is still the larger share
- With 3D and 2D on the GPU, PPSSPP takes 16.6 ms a frame on the Tetris title, 18.5 ms on the Castlevania intro, 18.3 ms on the Pokemon intro and 29.0 ms on the Mario title. A full-speed frame is 16.7 ms. The FPS lines above are older

Real PSP-2000+ hardware bench, 333 MHz, warmup 45 / measure 90, `done=1`:

- Media Engine ping succeeded: `ping256_us=2752`, `me=1`
- Homebrew serial 1.35 FPS; ARM7 on the Media Engine 2.45 FPS
- Tetris DS serial 15.14 FPS; SoftRasterizer offload 15.12 FPS; 3D off 15.15 FPS
- Super Mario 64 DS serial 0.72 FPS; 3D off 0.73 FPS
- Castlevania serial 1.65 FPS; 3D off 5.49 FPS
- The first ARM7-on-ME commercial runs diverged and slowed down: Tetris 1.05 FPS with different PCs. The Media Engine and the main CPU do not share caches. The next hardware build routes MMU state through the uncached alias while ARM7 runs on the ME. That path still needs a hardware retest.

## What is already in the tree

- Current DeSmuME core on PSP, with DS-mode 4 MB main RAM
- Desktop oracle and save-aware commercial compares
- ROM pager with a 2 MB heap cushion
- Xiro MIPS dynarec wired to current `HAVE_JIT` dispatch
- Hot helpers for ARM B/BL/BX/BLX/LDMIA/STMIA/LDMDB/STMDB/CMP/TST, MCR/MRC, MRS/MSR, SWP/SWPB, MLA, remaining interpreted ARM ALU, and Thumb BL/BLX/BX/LDR literal
- Native ARM flag-setting ALU for ANDS/ORRS/EORS/MOVS/MVNS/SUBS/ADDS when Rd is not PC
- Native ARM byte/halfword loads and stores for immediate, LSL#imm register-offset, and common writeback forms
- GU present from DS BGR555 `nativeBuffer16`
- Dual audio: dedicated `sceAudio-thread`
- Media Engine / worker offload for SoftRasterizer; ARM7 overlap only by opt-in
- VFPU framebuffer clears, audio grain copy/mute, DMA/scanline copies, and 16-bit copy-or paths
- `.dsv` saves next to the ROM

## What to do next

1. Run the 2026-12-28 build on hardware. The dynarec work, instruction groups, game sound, GPU 3D and GPU 2D have only been run in PPSSPP. Running DS instructions is the largest cost left in PPSSPP. See "Dynarec overhead" and "Kept 2D lines and faster sound" in `docs/compat.md`.
   Game sound now plays, stretched below full speed. It still has to be judged by ear.
2. Native ADC/SBC/RSC/BIC_S/TEQ/CMN and native CMP still need an accuracy proof; helpers already cover those interpreted forms.
3. Re-measure Castlevania and Pokemon Diamond after the dynarec pass. Those FPS notes are older.
4. Retest Media Engine ARM7 on hardware after the uncached-MMU coherency change. SoftRasterizer offload did not move Tetris or Mario on the first hardware pass.
5. Finish 3D on the PSP GE (`src/frontend/psp/ge_render3d.cpp`, `3d=2`). It works on the Tetris, Mario and Castlevania scenes in PPSSPP. Still to do: run it on hardware, then fog, edge marking and the polygon ID rule for see-through polygons. See `docs/compat.md`.
   2D on the GE (`src/frontend/psp/ge_render2d.cpp`, `2d=1`) works in PPSSPP too. Still to do: run it on hardware, and sprite windows and mosaic, which the CPU still draws.
6. Units now cover loads and stores and most ARM instructions. The newest notes are the two last sections of `docs/compat.md`.

Do not raise block size, turn off advanced timing, load whole ROMs into RAM, or skip ARM7/3D work unless a later accuracy check still matches the oracle.
