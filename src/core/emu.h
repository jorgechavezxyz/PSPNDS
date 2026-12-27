#pragma once

#include <stddef.h>
#include <stdint.h>

struct PspNdsFrame {
	const uint16_t *top;
	const uint16_t *bottom;
	int width;
	int height;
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
bool pspnds_reconfigure(int enableOffload, int arm7Parallel, int enable3d);
const char *pspnds_worker_backend_name();
bool pspnds_run_frame(const PspNdsPad &pad);
const PspNdsFrame &pspnds_frame();
bool pspnds_dump_frames(const char *topPath, const char *bottomPath);
const char *pspnds_last_error();
void pspnds_set_frameskip(bool skip);
uint32_t pspnds_arm9_pc();
uint32_t pspnds_arm7_pc();
size_t pspnds_free_ram();
size_t pspnds_probe_free_ram();
void pspnds_set_cpu_jit(bool enable);
bool pspnds_cpu_jit_enabled();
const char *pspnds_cpu_mode_name();
void pspnds_set_audio_mute(bool mute);
bool pspnds_audio_muted();
const char *pspnds_audio_backend_name();
void pspnds_set_3d_enabled(bool enable);
bool pspnds_3d_enabled();
void pspnds_profile_snapshot(unsigned *cpuUs, unsigned *spuUs, unsigned *frames);
void pspnds_profile_snapshot_ex(unsigned *cpuUs, unsigned *spuUs, unsigned *gpu2dUs, unsigned *gpu3dUs, unsigned *jitCompiled, unsigned *jitInterpreted, unsigned *frames);
const char *pspnds_bios_mode_name();
