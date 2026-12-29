# Compatibility notes

Interpreter is the accuracy oracle. JIT, when enabled, must fall back to the interpreter on any mismatch.

Runtime core: TASEmulators/desmume `b549f71b83287f265b6d74b9e77ef5d98a617190`.
The emulation core is current DeSmuME. Xiro's MIPS dynarec is compiled against that core; the 2015 DeSmuME-PSP tree remains an engineering reference.

## Accuracy rebase

The PSP build uses current upstream MMU, GPU 2D, SPU, save, firmware, and game-database code from that SHA, with these hardware-fit patches:

- DS-mode 4 MB main RAM and a 64 KB ARM9 register window
- `POLYLIST_SIZE` 4096
- ROM streaming through the Memory Stick pager (`loadToMemory = false`)
- SoftRasterizer split across the emulation thread and the Media Engine / worker
- FreeBIOS / no external BIOS requirement

Desktop oracle and PPSSPP homebrew dumps matched exactly after 30 frames:

- Top: 1024 green pixels, 48128 red pixels
- Bottom: 1024 white pixels, 48128 blue pixels

## Homebrew baseline (PPSSPP, 64 MB / MEMSIZE=1)

| Title | Boots | Graphics | Audio | Input | Save | FPS (PPSSPP) | CPU | Notes |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| homebrew_pattern.nds | yes | matches oracle | sceAudio-thread | mapped | `.dsv` next to ROM | 4 | dynarec | Pattern ROM, 1044 bytes. Worker offload left FPS at 4 |
| homebrew_pattern_b.nds | yes | same pattern | sceAudio | browser load | `.dsv` next to ROM | 3 | interpreter | Loaded from ROM browser |

Measured RAM on the PPSSPP 64 MB profile after the BSS cuts and dynarec:

- ELF BSS about 25.8 MB, including a 3 MB code cache (2 MB until the evening of 2026-12-28). The dynarec block tables for main RAM are now allocated in pages as code is found, which cut BSS by about 8.8 MB. The heap probes below predate that change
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
| Tetris DS | 16 MB | yes | frame 30 screens and PCs match the save-aware oracle | `tetris_ds.dsv` | 12-15 | Dynarec title after VFPU copies and interpreted-op helpers. Oracle compares load the same `.dsv` |
| Super Mario 64 DS | 16 MB | yes | frame 30 screens and PCs match the save-aware oracle | `mario64ds.dsv` | 3 | Frame 90 sample with 3D on. Earlier title measurements were higher |
| Castlevania: Dawn of Sorrow | 64 MB | yes | title screens match | yes | 5 | Earlier interpreter measurement, before the dynarec pass |
| Pokemon Diamond | 64 MB | yes | copyright at frame 600 matches oracle exactly; later logo and Twinleaf title appear | `pokemon_diamond.dsv` | 3-4 | Boot is slow: white, copyright, black fade, logo, then title. Screenshots taken during the fade look black even though the CPU is running |

With the 2026-12-28 build the pager cache is 4163060 bytes and 12.6 to 14.2 MB is free after load, in PPSSPP. Earlier builds had 4 pages and about 1.46 MB.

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
- Frameskip starts after frame 30. `adaptive=1` skips up to `frameskip` frames in a row, and only while the game is more than a frame late. `adaptive=0` always skips that many. `frameskip=0` presents every frame
- The main loop holds the game to 59.83 frames a second. Debug runs (`pspnds-debug`) are not held back
- `options_off` in `pspnds.ini` holds the `PSPNDS_OPT_*` bits that are off. A `pspnds-no...` marker file still turns its part off
- GU present is skipped on frameskipped frames
- VFPU: 16-byte framebuffer clears, audio grain copy/mute, DMA and scanline copies, and 16-bit copy-or pixel paths
- Audio: dedicated `sceAudio-thread`. The Media Engine / worker is reserved for SoftRasterizer and, on hardware, ARM7
- SoftRasterizer: when the worker is ready, one half of clear, raster, and post-process runs on the Media Engine or PPSSPP worker thread
- ARM7: stays on the interpreter schedule in PPSSPP. It does the same on hardware by default. Create `pspnds-arm7-parallel` to run it on a worker thread. Only a build made with `make psp ARM7_ON_ME=1` puts it on the Media Engine, or `pspnds-serial` to keep every job on the main CPU
- Optional BIOS: `biosnds9.bin` and `biosnds7.bin` next to the EBOOT, in `ROMS/`, or `ms0:/PSP/GAME/PSPNDS/`

## JIT

Xiro's MIPS dynarec is compiled against current DeSmuME's `HAVE_JIT` dispatch, with the mapped tables shrunk to 4 MB DS RAM. Blocks stay at one instruction so each CPU still yields on the interpreter schedule. Native memory blocks charge live memory-timing cycles before the instruction runs, then add fetch cycles after prefetch. Native ALU blocks bake constant execute cycles and only finish fetch timing after the instruction. Hot BL, B, BX, BLX, LDMIA/STMIA/LDMDB/STMDB, Thumb BL/BX/LDR literal, ARM CMP/TST, MCR/MRC, MRS/MSR, SWP/SWPB, MLA, and the remaining interpreted ARM ALU forms use interpreter-equivalent helpers. ARM ANDS/ORRS/EORS/MOVS/MVNS, SUBS, and ADDS compile natively when the destination is not PC. ARM LDR/STR/LDRB/STRB register-offset forms compile natively for LSL#imm, and LDRH/STRH compile natively when the destination is not PC. Cheap Thumb ALU stays interpreted because a one-instruction native block paid more than the direct decode call. Interpreted instructions that have no helper still call the same decode path as the interpreter. When one CPU is behind the other, the dynarec keeps running that CPU until it catches up and updates `nds_timer` after every instruction, which matches the interpreter loop.

Homebrew, Tetris DS, and Super Mario 64 DS frame-30 dumps matched the desktop oracle with the dynarec enabled. Those commercial compares loaded the same `.dsv` files as the oracle. After native flag-setting ALU, halfword loads/stores, shifted register-offset loads/stores, and the extra helpers, homebrew stayed about 4 FPS, Tetris title stayed about 12-15 FPS, and Mario frame 90 stayed about 3 FPS. Tetris ARM9 interpreted-op counts fell because those forms no longer take the decode path, but size-1 dynarec overhead still dominates. A 16-instruction block used to diverge on Tetris boot. Those bugs are fixed, and sizes 1 and 16 now match the oracle exactly in the runs listed under "Exact state checks". Size 1 stays the default until that is confirmed on hardware. The interpreter remains available through `pspnds-interpreter`, and the dynarec stays off if less than 768 KB is free after load.

`POLYLIST_SIZE` remains 4096. Restoring 16384 is not safe while SoftRasterizer and the dynarec BSS are both resident.

PPSSPP is the daily test bed. Media Engine and cycle-accurate speed need real hardware.

## Media Engine / worker offload

PPSSPP cannot load `me-core`, so the same jobs run on a main-CPU worker thread there. Forced ARM7 overlap in PPSSPP still matched Tetris DS frame-30 screens and PCs, but title FPS fell from 15 to 12 and timer catch-up warnings appeared. That path is now off everywhere unless `pspnds-arm7-parallel` exists. Default PPSSPP offload keeps ARM9/ARM7 interleaved and only splits SoftRasterizer. Tetris title stayed about 15 FPS, Mario frame 90 stayed about 3 FPS, and homebrew stayed about 4 FPS.

## Hardware bench

PSP-2000+ at 333 MHz, warmup 45, measure 90. The bench wrote `done=1`.

| Title | serial_3d | raster_3d | arm7_3d | serial_no3d |
| --- | --- | --- | --- | --- |
| homebrew_pattern.nds | 1.35 | 1.35 | 2.45 | 1.35 |
| Tetris DS | 15.14 | 15.12 | 1.05 | 15.15 |
| Super Mario 64 DS | 0.72 | 0.73 | 1.01 | 0.73 |
| Castlevania: Dawn of Sorrow | 1.65 | 3.31 | 0.84 | 5.49 |

FPS is `fps100 / 100`. Homebrew ARM7 PCs stayed `037f8000`. Tetris serial PCs were `02008060` / `038042ac`. The first ARM7-on-ME commercial runs changed those PCs and dropped JIT compile counts to 0. Media Engine ARM7 now uses the uncached MMU alias so both CPUs see the same RAM. That coherency change has not been remeasured on hardware yet, and the ARM7-on-ME path is now an opt-in build (`ARM7_ON_ME=1`).

`serial_3d` ran first in each title, while the dynarec was still compiling and the ROM cache was empty (Castlevania: 6467 blocks compiled and 3230 cache misses, against 38 and 86 in the next mode). Its Castlevania result is therefore not a fair baseline for the other columns.

## Idle-loop skipping

With the dynarec at block size 1, a CPU that polls memory in a short loop is skipped ahead (`src/core/jit/idle_skip.cpp`). It covers main RAM, ARM7 work RAM, DISPSTAT, VCOUNT and the card status register. Emulated time stays exact: every run below has the same state hash as the oracle, with skipping on and off. `pspnds-noidle` turns it off.

Time to reach a frame in PPSSPP, frameskip off:

| Title | Frames | Off | On |
| --- | --- | --- | --- |
| homebrew_pattern.nds | 30 | 11.4 s | 1.4 s |
| Tetris DS | 60 | 8.4 s | 5.0 s |
| Tetris DS | 300 | 30.3 s | 23.7 s |
| Pokemon Diamond | 200 | 31.3 s | 26.2 s |
| Castlevania: Dawn of Sorrow | 60 | 19.5 s | 17.5 s |
| Super Mario 64 DS | 60 | 26.8 s | 25.0 s |

These frames are boot and loading, where games poll most. An instrumented oracle run of 3000 frames shows less to gain later: from frame 300 on, polling loops take 0 to 2.3% of ARM9 frame time, and both CPUs are already halted for 77 to 95% of it. That covers Tetris DS gameplay, Mario's title, Castlevania's menus and Pokemon's intro.

On the Tetris DS title (frames 300 to 360) a frame takes 217 ms, and 59 ms with the 3D rasterizer off. About 28 ms of that is 2D. Software 3D is the largest cost there.

## 3D on the PSP GPU

`3D renderer: PSP GPU` (`3d=2`) draws the DS 3D layer with the GE (`src/frontend/psp/ge_render3d.cpp`). It is the default for a fresh install since 2026-12-27. Use `3d=1` for exact pixels.

Time per frame in PPSSPP, frameskip off. PPSSPP only estimates GE time, so check these on hardware:

| Scene | Frames | 3D off | Software | PSP GPU |
| --- | --- | --- | --- | --- |
| Tetris DS title | 300-360 | 59.0 ms | 217.0 ms | 63.5 ms |
| Super Mario 64 DS title | 200-240 | 121.5 ms | 464.1 ms | 127.2 ms |
| Castlevania: Dawn of Sorrow intro | 560-600 | 62.7 ms | 285.4 ms | 69.0 ms |

The state hash equals the software renderer's in every run. Pictures against the software renderer, as pixels that differ by more than 32 of 255 on the 3D screen: Tetris title about 820 of 49152 (texel choice on the scaled buttons), Mario title 41, Castlevania none at frame 420 and 289 at frame 600. PPSSPP's Vulkan and software renderers agree.

Not drawn, or approximate:

- Fog and edge marking are not drawn
- The depth plane of a clear image is ignored
- Toon and highlight colors are looked up per vertex, not per pixel
- See-through polygons with the same polygon ID blend over each other. The DS draws only the first
- Shadow polygons ignore the polygon ID check
- Depth is 16-bit, scaled to the range each frame uses
- Textures wider or taller than 512 lose every other texel
- Display capture of the 3D layer stores GE pixels, so games that capture it can end up with a different state hash

The test scenes use none of fog, edge marking, shadow, toon or mirrored textures, so that code has not been run on a real case.

## 2D on the PSP GPU

`2D renderer: PSP GPU` (`2d=1`) lets the GE put the DS layers together (`src/frontend/psp/ge_render2d.cpp`, `src/core/gpu2d_lines.h`). The CPU still reads tiles and sprites line by line at the moment the DS draws them, so mid-frame scrolling and VRAM changes keep their timing. The GE does palettes, priority, windows, blending, brightness and master brightness. It is the default for a fresh install since 2026-12-27. The GE rounds colors differently, so use `2d=0` for exact pixels.

Time per frame in PPSSPP, frameskip off, 3D on the GPU in both columns. PPSSPP only estimates GE time, so check these on hardware. Measured before the dynarec work in the next section:

| Scene | Frames | Software 2D | GPU 2D |
| --- | --- | --- | --- |
| Tetris DS title | 300-360 | 64.9 ms | 40.5 ms |
| Castlevania: Dawn of Sorrow intro | 560-600 | 69.2 ms | 49.0 ms |
| Pokemon Diamond intro | 400-800 | 75.5 ms | 58.7 ms |
| Super Mario 64 DS title | 200-240 | 127.9 ms | 101.2 ms |

The state hash equals software 2D in every run, also when both renderers are switched every few frames. Pictures differ from software 2D by at most 17 of 255 (two color steps), in fades and blends only.

The game scenes use few 2D features, so a throwaway build forced these on in Tetris, Castlevania, Pokemon and Mario: both windows, alpha blending on every layer, brightness with master brightness, see-through sprites, rotated sprites, affine and extended backgrounds, a scroll change on every line and a palette change every third line. All stayed within the same 17 of 255.

The CPU draws the whole line, as before, when it uses:

- Display capture, VRAM display or main memory display mode
- Sprite windows, mosaic or bitmap sprites
- 3D from the software renderer (so set `3d=2` or `3d=0` with `2d=1`)
- More than 32 different palettes in one frame on one engine

It needs 0.1 to 0.5 MB more RAM than software 2D.

Known problem: with PPSSPP's Vulkan backend on a Mac, blended text can vanish on one screen (Pokemon Diamond, frame 420). PPSSPP's OpenGL and software renderers draw it correctly. The cause is not known. Use OpenGL to judge `2d=1`.

## Dynarec overhead

At block size 1, most of the CPU time was spent around each DS instruction, not on it: a save/restore trampoline, reading the opcode back from DS memory, and decoding it again to work out its cycles. That is now settled when the block is compiled:

- `arm_jit_invoke()` calls a block directly, with the registers it uses declared to the compiler
- `runAhead()` in `NDSSystem.cpp` is a tight catch-up loop for one CPU
- Single-instruction blocks jump to a finish routine picked for the CPU and mode, and plain loads and stores work out their own address and cost (`emit_access_cost()`)
- Hot helpers receive their opcode from a small stub
- CMP and TST with an immediate or plain register have their own helpers, and ARM7 work RAM has a short path

Time per frame in PPSSPP, 3D and 2D on the GPU, frameskip off:

| Scene | Frames | Before | After |
| --- | --- | --- | --- |
| Tetris DS title | 300-360 | 40.5 ms | 30.7 ms |
| Castlevania: Dawn of Sorrow intro | 560-600 | 49.0 ms | 36.9 ms |
| Pokemon Diamond intro | 400-800 | 58.7 ms | 44.2 ms |
| Super Mario 64 DS title | 200-240 | 101.2 ms | 63.0 ms |

The state hash is the same before and after, and matches the oracle on all five test ROMs at block sizes 1 and 16. PPSSPP counts instructions and does not model cache misses, so the gain on hardware will differ.

What is left per frame, from a throwaway timing build (its timers add a little to every figure):

| Scene | Whole frame | Reading 2D lines | Sound | DS instructions |
| --- | --- | --- | --- | --- |
| Tetris, 300-360 | 37.1 ms | 10.3 ms | 2.7 ms | 25,900 |
| Castlevania, 560-600 | 45.4 ms | 7.8 ms | 3.1 ms | 36,800 |
| Pokemon, 440-600 | 49.7 ms | 12.0 ms | 7.6 ms | 42,800 |
| Mario, 200-240 | 72.7 ms | 10.8 ms | 4.4 ms | 77,600 |

The code run for one DS instruction takes about 0.33 us on average in Tetris, down from 0.63 us. No single opcode stands out any more.

## Kept 2D lines and faster sound

With `2d=1`, a line is read again only when something it shows has changed (`src/core/gpu2d_dirty.h`, `src/core/gpu2d_lines.h`). `MMU.cpp` stamps every write that changes video memory, sprite memory, palettes or 2D registers. Background rows are kept by map line, so vertical scrolling reuses them. Rotated backgrounds, rotated sprites and extended palettes are still read every line. Any new code that writes video memory directly must call the matching `ge2d_note_` function, or old lines stay on screen.

The sound mixer works on one channel at a time and gives the same samples as before. It takes 29 to 51% less time in the four games.

Time per frame in PPSSPP, 3D and 2D on the GPU, frameskip off:

| Scene | Frames | Before | After |
| --- | --- | --- | --- |
| Tetris DS title | 300-360 | 30.7 ms | 25.0 ms |
| Castlevania: Dawn of Sorrow intro | 560-600 | 36.9 ms | 28.8 ms |
| Pokemon Diamond intro | 400-800 | 44.2 ms | 31.4 ms |
| Super Mario 64 DS title | 200-240 | 63.0 ms | 52.6 ms |

Checks, all in PPSSPP:

- State hashes match the oracle on all five test ROMs
- A throwaway build read every kept line again and compared it: no stale line in five games, with the forced features listed under "2D on the PSP GPU", or while switching renderers and skipping frames
- Pictures stay within the same 17 of 255 of software 2D
- Sound samples were hashed before and after in five games and are identical. A damaged ADPCM header (step index above 88) now uses the last table row instead of reading past the table

PPSSPP's OpenGL renderer can miss a change of one or two pixels in a texture it already holds. Kept rows carry a stamp in their unused padding to avoid that.

## Game sound

The PSP build used to play no game sound, because its fetch and post-process functions did nothing. Since 2026-12-28 samples go from the core to `me_audio_submit()` line by line, and the output thread stretches them to fill real time at the right pitch (`src/frontend/psp/audio_stretch.h`). It follows the game's speed. The emulated machine never sees any of this.

- Recorded output in PPSSPP, after the first sound, in Tetris, Castlevania, Pokemon and Mario: the stretcher never ran dry, no block came late, nothing was dropped. Mario has silent stretches, which are in the core's own samples too
- Pitch measured within 3 cents on a test chord at 0.055 to 3 times normal speed
- About 1% of the CPU and 53 KB more static data
- Sound trails the picture by an estimated 4 to 7 DS frames plus about 23 ms
- At 5 to 11 FPS it repeats and drones. Nobody has judged the sound by ear yet
- The hand-over between threads is only safe while both run on the main CPU, not on the Media Engine

## Groups of instructions

At block size 1 the dynarec now compiles a run of register-only instructions plus one last instruction of any kind as one entry (`compile_group()` in `src/core/jit/arm_jit.cpp`). `pspnds-nogroup` turns this off.

- A group stays inside one 32-byte line, so each code fetch has a known cost. It runs only if its last instruction would start before the other CPU's time and the end of the timeslice. Otherwise one instruction is interpreted
- Code is compiled on its second visit, and loads and stores share routines. Without this the 2 MB code cache overflowed in Mario
- A write to code must go through `pspnds_jit_invalidate()`, which cuts every group that covers it. A slot inside a group must never be cleared without `pspnds_jit_break_groups()`
- `charged_read()` and `charged_write()` in `blockdecoder.cpp` must agree with `charge_arm()` and `charge_thumb()`
- Code that rewrites itself all the time runs about half as fast as before. No game scene shows this
- The CPUs trade places only 950 to 4,100 times a frame, not after almost every instruction. In Tetris, Castlevania and Mario, 84 to 87% of instructions run while the other CPU is halted

`MVNS` with a rotated constant set the wrong carry flag in the dynarec. It now goes to the interpreter.

Time per frame in PPSSPP with groups and sound, 3D and 2D on the GPU, frameskip off:

| Scene | Frames | Before | After | FPS |
| --- | --- | --- | --- | --- |
| Tetris DS title | 300-360 | 25.0 ms | 21.4 ms | 46.8 |
| Castlevania: Dawn of Sorrow intro | 560-600 | 28.8 ms | 24.6 ms | 40.7 |
| Pokemon Diamond intro | 400-800 | 31.4 ms | 25.5 ms | 39.2 |
| Super Mario 64 DS title | 200-240 | 52.6 ms | 41.6 ms | 24.0 |

Checks on this build, all in PPSSPP. **Nothing here has run on a real PSP**, whose 16 KB instruction cache PPSSPP does not model:

- 25 parts of the machine (private memories, video memory, I/O, banked registers, clocks, cache model, scheduler, sound state) and `state=` equal the oracle: homebrew 200, Tetris 330 and 1000, Castlevania 200 and 600, Mario 200, Pokemon 420 and 1000, and four of these with `pspnds-noidle`
- `state=` also equal with block size 16, `pspnds-nogroup` and `pspnds-interpreter` in spot checks
- 15 runs of random stress ROMs with self-modifying code on both CPUs: all equal
- `state=` covers only main RAM and the registers, so use the wider check when changing the dynarec

## Units: whole lines of code that run on

The dynarec now compiles from an instruction to the end of its 32-byte line, with loads, stores and branches included (`compile_unit()` in `src/core/jit/arm_jit.cpp`, runner in `arm_jit_run.S`). Units jump straight to each other, so a loop runs until the other CPU's turn, the end of the timeslice or a hardware access. `pspnds-nounit` turns this off and leaves the groups above.

- Before each load, store or branch a unit checks that it would still start in time. No undo is needed, so it also works while both CPUs are awake
- An access outside plain memory first stores the clock and the instruction's address, then ends the run by adding `JIT_LINK_STOP` to its cost. Keep that number out of any comparison with a fetch cost (`emit_max_access()`)
- Code-fetch cost is fixed inside a line. Leaving a line in ARM9 main memory asks the emulated code cache (`arm_jit_fetch9`, which must match `CacheController::Cached()`)
- A write to compiled code drops every unit in that line. A line rewritten more than 16 times in about a second is interpreted
- While units run, the CPU pointer is `$s4`, not `$k0`. `arm_jit_run.S` lists the registers and repeats offsets from `armcpu_t` and `ArmRunEnv`

The scheduler also got cheaper. It keeps the time of the next event other than display, and works it out again only when `nds_events_changed` is set. **Code that starts, stops or moves such an event must set that flag.**

| Scene | Frames | Groups | Units | FPS |
| --- | --- | --- | --- | --- |
| Tetris DS title | 300-360 | 21.4 ms | 18.6 ms | 53.7 |
| Castlevania: Dawn of Sorrow intro | 560-600 | 24.6 ms | 21.6 ms | 46.2 |
| Pokemon Diamond intro | 400-800 | 25.5 ms | 21.8 ms | 45.8 |
| Super Mario 64 DS title | 200-240 | 41.6 ms | 35.7 ms | 28.0 |

These are PPSSPP figures. **Nothing here has run on a real PSP.** Generated code after these scenes is 1.70 MB for Tetris and 1.60 MB for Castlevania, against 1.75 and 1.70 MB with units off. Mario and Pokemon each fill the 2 MB cache once, with units on or off. Free memory is unchanged, about 12.5 to 14.2 MB. PPSSPP does not show what that costs in the PSP's 16 KB instruction cache, so compare with `pspnds-nounit` on hardware. `pspnds-baseline.txt` now has `code=` (bytes) and `resets=` (times the 2 MB code cache filled up).

Checks, all equal to an oracle built from the source before this change:

- 25 parts of the machine: homebrew 200, Tetris 330 and 1000, Castlevania 600, Mario 200 and 500, Pokemon 420 and 1000, plus Castlevania 420 and Pokemon 420 with `pspnds-noidle`
- `state=` and screens on all five ROMs with units on, `pspnds-noidle`, `pspnds-nogroup`, `pspnds-nounit` and `pspnds-interpreter`
- 19 runs of random stress ROMs: self-modifying code, timer reads, CPUs that sleep until a timer or the other CPU wakes them, and loops across slice ends
- Pictures byte-identical to the build before in four scenes. Sound output ran dry only during startup in four games

Code that rewrites itself all the time is slower again: one stress ROM took about 2.6 times as long as with units off. No game scene shows this.

## Exact state checks

`pspnds-debug` and the oracle both print `state=`, a hash of main RAM and both register files except R15. These runs matched the oracle in PCs and state, at block sizes 1 and 16, in PPSSPP:

| Title | Frames | Screens |
| --- | --- | --- |
| homebrew_pattern.nds | 30 | match |
| Tetris DS | 60, 300 | match at 60; at 300 some blended pixels differ by one color step, and the PSP interpreter differs too |
| Super Mario 64 DS | 100 | match |
| Castlevania: Dawn of Sorrow | 100 | match |
| Pokemon Diamond | 60, 120 | match |

### 2026-12-28, later: a tie bug fixed, and three small speedups

**Bug fixed (present since instruction groups).** When both CPUs are at exactly the same time, ARM9 runs one instruction and ARM7 follows in the same pass. If ARM9's instruction asked for the scheduler (an IPC interrupt, for example), ARM7 must still run exactly one instruction. `runAhead()` let it run a whole group or unit. It now gets a limit of one instruction. Found with `irqfuzz.py`, random ROMs with real interrupts, halts and DMA.

**Faster loads and stores.** `arm_mem_*` in `arm_jit_run.S` handle main memory, DTCM and ARM7 work RAM, with the timing model built in; anything else goes to the C++ functions. Offsets are checked by static_asserts. Off: `pspnds-nofastmem`.

**3D FIFO events** no longer force a rescan of every event. `s_nextOther` leaves the FIFO out; `Sequencer::nextOther()` adds it. Use that, never `s_nextOther` alone. Off: `pspnds-nogxevent`.

**Stops that find nothing to do** are passed inside `armInnerLoop()` by `pass_stop()`: no interrupt would be taken, no event is due or has moved. Off: `pspnds-nopass`.

`gpu2d_us` and `gpu3d_us` are now estimates from one frame in 17. `pspnds-alltimes` times every frame, at a cost.

PPSSPP, ms per frame: Tetris 18.6 to 17.2, Castlevania 21.6 to 20.3, Pokemon 21.8 to 20.8, Mario 35.7 to 33.7. Not run on a real PSP.

### 2026-12-28, evening: finished units, kept extended-palette rows, two bugs fixed

**Units run more instructions themselves.** `direct_kind()` in `arm_jit.cpp` picks them, `direct_*` in `blockdecoder.cpp` run them: BX and BLX with a register, LDM and STM, LDRSH and LDRSB, the ALU and multiply forms that groups leave out, CLZ, MRS, and conditional loads and stores. ARM only, not Thumb. Off: `pspnds-nodirect`.

**Extended-palette backgrounds are kept.** `s_directKey` in `gpu2d_lines.h` holds what each row was made from. A row is converted again only when its map, tiles, scroll, control register or palette changed. `ge2d_note_all()` (reset, loaded state, renderer switched) voids them all. A layer that scrolls every frame gains nothing. Off: `pspnds-nokeeprows`.

**Bug fixed: ARM7 could sleep for about two frames (present since units).** A slow access in a unit adds `JIT_LINK_STOP` to the clock to end the run. `arm_jit_done` took it off by clearing two bits, which is wrong when the clock is just below zero, as ARM7's can be at the start of a slice. It then stood about a million cycles ahead. The number is now taken off by rounding.

**Bug fixed in the interpreter: Thumb NEG of 0x80000000.** It subtracted as signed numbers, which C++ leaves undefined, and the desktop compiler dropped the overflow flag. The dynarec was right. This changes the oracle, so build it again: older ones differ on `fuzz.py` seed 53.

| Scene | Frames | Before | Now | FPS |
| --- | --- | --- | --- | --- |
| Tetris DS title | 300-360 | 17.2 ms | 16.6 ms | 60 |
| Castlevania: Dawn of Sorrow intro | 560-600 | 20.3 ms | 18.5 ms | 54 |
| Pokemon Diamond intro | 400-800 | 20.8 ms | 18.3 ms | 55 |
| Super Mario 64 DS title | 200-240 | 33.7 ms | 29.0 ms | 34 |

16.6 ms is the floor: the main loop waits for the screen and the pad. Free memory 12.4 to 14.1 MB, generated code up to 1.69 MB. **PPSSPP only. Nothing here has run on a real PSP.**

Checks: 60 of 60 random stress runs exact, 25 machine parts equal in 9 game runs, `state=` equal on four commercial ROMs, GPU pictures byte-identical to the build before in four scenes (PPSSPP's OpenGL renderer; its Vulkan one sometimes drops sprites). Sound recordings and loading save states were not checked again.

## Shorter paths for small slices, still pictures, the BIOS and DMA

Ideas 3 to 7 of the second round, 2026-12-28. PPSSPP only. **Nothing here has run on a real PSP.**

| Scene | Before (ms) | Now (ms) | Now, without the wait for the screen (ms) |
|---|---|---|---|
| Tetris DS title | 16.6 | 16.7 | 13.2 |
| Castlevania intro, frames 560 to 600 | 18.5 | 16.7 | 14.3 |
| Pokemon Diamond intro, frames 400 to 800 | 18.3 | 17.4 | 16.2 |
| Super Mario 64 DS title | 29.0 | 27.0 | 27.0 |

The last column comes from a timing build. The real build waits for the screen, so it cannot go below about 16.6 ms.

**Later scenes are far slower**, and were before this change too: Castlevania's movie (frames 1500 to 2000) takes about 77 ms a frame, Pokemon frames 1200 to 1700 about 114 ms. The first is CPU work. In the second the time is spread over compiled code, geometry commands and `gfx3d_execute3D()`; near frame 2500 `gpu3d_us` is about 100 ms a frame. The cause is not known yet.

What was added:

- **Short slices** (`compile_short`, `arm_jit_short`): when a CPU has too few cycles left for a whole unit, a copy of the instruction that checks the clock runs instead of C++. Made after 64 visits. Off: `pspnds-noshort`. The code cache grew from 2 to 3 MB for this
- **Unchanged 2D lines** (`GeRepeatLine()` in `gpu2d_lines.h`): a line that repeats the one above, as it did in the last frame, is skipped if no register, palette, sprite or video memory write came in between. `ge2d_note_register()` ignores writes of the value already there, and DISP3DCNT. Off: `pspnds-norepeat`
- **ARM9 BIOS code is compiled** as units, with the BIOS fetch costs (2 in order, 8 after a jump). Off: `pspnds-nobios`
- **DMA from main memory to video or sprite memory** is copied in blocks (`dma_to_video()` in `MMU.cpp`). LCDC addresses from 0x068A4000 up keep the old path. Off: `pspnds-novram`
- `ge_wait_us` in `pspnds-baseline.txt` is the total time spent waiting for the graphics chip

Not kept: volume and pan on the VFPU was exact but slightly slower in every scene. Not built: drawing without waiting for the graphics chip. In PPSSPP that wait is only 0.03 to 0.05 ms a frame, so the gain can only be read from `ge_wait_us` on a real PSP, and the picture could come a frame later.

**Bug fixed, older than this change:** when both CPUs were due at the same time, the ARM9's single step could move `nds_timer` past the branch. ARM7 code seen for the first time then read a clock a few cycles late. `armcpu_exec()` now puts the clock back.

Checks, against an oracle built from older source:

- `state=` in 2500 frames of Tetris, Castlevania and Pokemon and 1500 of Mario. The code cache filled once in the last two
- 25 parts of the machine in nine runs: homebrew 200, Tetris 330 and 1000, Castlevania 600, Mario 200 and 500, Pokemon 1000, plus Castlevania 420 and Pokemon 420 with `pspnds-noidle`
- GPU pictures equal to the build before in seven scenes
- A build that also works out every skipped line: about 570,000 skipped, none wrong
- 84 random programs. Of 37 harsher ones, 24 match and 13 do not. Those 13 also failed before this change. Causes found: programs that run off the end of memory, the same address run as both ARM and Thumb code (a limit of this dynarec), and reads of addresses with no memory behind them. `k2` seed 6 is not explained
