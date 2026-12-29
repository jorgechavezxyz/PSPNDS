#pragma once

#include <stddef.h>
#include <stdint.h>

struct PspNdsFrame {
	const uint16_t *top;
	const uint16_t *bottom;
	int width;
	int height;
	// With 2D on the GE the screens are in VRAM (8888, 256 wide), at these offsets.
	// top and bottom are out of date then, until pspnds_frame_to_ram(). Else 0.
	unsigned vramTop, vramBottom;
};

struct PspNdsPad {
	bool right, left, down, up;
	bool select, start, b, a, y, x;
	bool l, r, debug, lid;
	bool touch;
	uint16_t touchX, touchY;
};

bool pspnds_init(const char *romPath, const char *saveDir);
void pspnds_shutdown();
void pspnds_configure_offload(int enableOffload, int arm7Parallel);
bool pspnds_reconfigure(int enableOffload, int arm7Parallel, int renderer3d);
const char *pspnds_worker_backend_name();
bool pspnds_run_frame(const PspNdsPad &pad);
const PspNdsFrame &pspnds_frame();
void pspnds_frame_to_ram();
bool pspnds_dump_frames(const char *topPath, const char *bottomPath);
const char *pspnds_last_error();
void pspnds_set_frameskip(bool skip);
uint32_t pspnds_arm9_pc();
uint32_t pspnds_arm7_pc();
// Time skipped in polling loops since load, in thousands of ARM9 cycles.
uint32_t pspnds_idle_skipped(int cpu);
// Drive the DS clock from emulated time. Set before pspnds_init().
void pspnds_set_fixed_rtc(bool enable);
// Hash of main RAM and both register files, for comparing a run to the oracle.
uint32_t pspnds_state_hash();
size_t pspnds_free_ram();
size_t pspnds_probe_free_ram();
void pspnds_set_cpu_jit(bool enable);
bool pspnds_cpu_jit_enabled();
const char *pspnds_cpu_mode_name();
void pspnds_set_audio_mute(bool mute);
bool pspnds_audio_muted();
const char *pspnds_audio_backend_name();
enum { PSPNDS_3D_OFF = 0, PSPNDS_3D_SOFTWARE = 1, PSPNDS_3D_GE = 2 };
void pspnds_set_3d_renderer(int renderer);
int pspnds_3d_renderer();
// Composite 2D on the GE. PSP only.
void pspnds_set_2d_gpu(bool enable);
bool pspnds_2d_gpu();
void pspnds_profile_snapshot(unsigned *cpuUs, unsigned *spuUs, unsigned *frames);
void pspnds_profile_snapshot_ex(unsigned *cpuUs, unsigned *spuUs, unsigned *gpu2dUs, unsigned *gpu3dUs, unsigned *jitCompiled, unsigned *jitInterpreted, unsigned *frames);
const char *pspnds_bios_mode_name();

// Optimizations. All are exact, so they only change the speed. They are read when
// a game starts. A pspnds-no... file next to the EBOOT still turns its part off.
enum {
	PSPNDS_OPT_JIT = 1,      // compile DS code instead of interpreting it
	PSPNDS_OPT_UNITS = 2,    // compile whole lines that jump to each other
	PSPNDS_OPT_IDLE = 4,     // skip loops that only wait
	PSPNDS_OPT_STOPS = 8,    // pass scheduler stops that find nothing to do
	PSPNDS_OPT_MEMORY = 16,  // short paths for memory and DMA
	PSPNDS_OPT_BIOS = 32,    // compile the ARM9 BIOS too
	PSPNDS_OPT_LINES = 64,   // keep 2D lines that did not change
	PSPNDS_OPT_WORKER = 128, // second thread, or the Media Engine
	PSPNDS_OPT_ALL = 255
};
void pspnds_set_options(unsigned options);
