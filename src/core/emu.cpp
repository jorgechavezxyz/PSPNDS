#include "emu.h"

#include "driver.h"
#include "NDSSystem.h"
#include "GPU.h"
#include "SPU.h"
#include "rasterize.h"
#include "render3D.h"
#include "slot1.h"
#include "slot2.h"
#include "armcpu.h"
#include "path.h"
#include "jit/mips_jit.h"
#ifdef HAVE_JIT
#include "arm_jit.h"
#endif
#ifdef PSP
extern unsigned pspnds_prof_2d_us;
extern unsigned pspnds_prof_3d_us;
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef PSP
#include "../frontend/psp/sound.h"
#include "../frontend/psp/ge_render2d.h"
#include "../frontend/psp/ge_render3d.h"
#include "../frontend/psp/me_audio.h"
#include "../frontend/psp/me_worker.h"
#include "psp_offload.h"
#include "psp_mmu.h"
#include "op_hist.h"
#include "hw_mark.h"
#include "jit/idle_skip.h"
extern "C" unsigned int sceKernelGetSystemTimeLow(void);
extern "C" int sceIoSync(const char *device, unsigned int unk);

static void pspnds_init_mark(const char *step)
{
	if (!pspnds_hw_mark_enabled())
		return;
	FILE *f = fopen("pspnds-hwbench.txt", "a");
	if (!f)
		f = fopen("ms0:/PSP/GAME/PSPNDS-BENCH/pspnds-hwbench.txt", "a");
	if (!f)
		return;
	fprintf(f, "init=%s free=%u\n", step, (unsigned)pspnds_probe_free_ram());
	fflush(f);
	fclose(f);
	sceIoSync("ms0:", 0);
}
#endif

volatile bool execute = false;

#ifdef PSP
static int s_cfgOffload = -1;
static int s_cfgArm7 = -1;
static void pspnds_apply_offload();

static bool file_exists(const char *path);
static unsigned s_options = PSPNDS_OPT_ALL;

static bool wanted(unsigned option, const char *offFile)
{
	return (s_options & option) && !file_exists(offFile);
}

// Write a number from 1 to 16 into "pspnds-blocksize" to test longer dynarec
// blocks. Without the file, blocks stay at one instruction.
static void pspnds_apply_block_size()
{
	int ops = 1;
	FILE *f = fopen("pspnds-blocksize", "r");
	if (f) {
		if (fscanf(f, "%d", &ops) != 1)
			ops = 1;
		fclose(f);
	}
	// The block window is shared state, so only one CPU thread may use it.
	mips_jit_set_block_size(psp_offload_arm7_parallel() ? 1 : ops);
	idle_skip_set_enabled(wanted(PSPNDS_OPT_IDLE, "pspnds-noidle"));
	arm_jit_set_groups(wanted(PSPNDS_OPT_UNITS, "pspnds-nogroup"));
	arm_jit_set_units(wanted(PSPNDS_OPT_UNITS, "pspnds-nounit"));
	pspnds_jit_fastmem = wanted(PSPNDS_OPT_MEMORY, "pspnds-nofastmem");
	extern bool pspnds_gxevent;
	pspnds_gxevent = wanted(PSPNDS_OPT_STOPS, "pspnds-nogxevent");
	extern bool pspnds_pass_stops, pspnds_time_all;
	pspnds_pass_stops = wanted(PSPNDS_OPT_STOPS, "pspnds-nopass");
	pspnds_jit_direct = wanted(PSPNDS_OPT_UNITS, "pspnds-nodirect");
	extern bool pspnds_jit_short;
	pspnds_jit_short = wanted(PSPNDS_OPT_UNITS, "pspnds-noshort");
	extern bool pspnds_jit_bios, pspnds_dma_vram;
	pspnds_jit_bios = wanted(PSPNDS_OPT_BIOS, "pspnds-nobios");
	pspnds_dma_vram = wanted(PSPNDS_OPT_MEMORY, "pspnds-novram");
	extern bool pspnds_ge2d_repeat;
	pspnds_ge2d_repeat = wanted(PSPNDS_OPT_LINES, "pspnds-norepeat");
	extern bool pspnds_ge2d_keep_direct;
	pspnds_ge2d_keep_direct = wanted(PSPNDS_OPT_LINES, "pspnds-nokeeprows");
	idle_skip_reset();
}
#endif

SoundInterface_struct *SNDCoreList[] = {
	&SNDDummy,
#ifdef PSP
	&SNDPSP,
#endif
	NULL
};

GPU3DInterface *core3DList[] = {
	&gpu3DNull,
	&gpu3DRasterize,
#ifdef PSP
	&gpu3DPspGe,
#endif
	NULL
};

static BaseDriver s_driver;
static PspNdsFrame s_frame = {};
static char s_error[256] = {};
static char s_saveDir[512] = "./";
static bool s_inited = false;
static bool s_jit = false;
#ifdef PSP
static int s_3d = PSPNDS_3D_GE;
#else
static int s_3d = PSPNDS_3D_SOFTWARE;
#endif
static const char *s_biosMode = "freebios";
static unsigned s_profCpuUs = 0;
static unsigned s_profSpuUs = 0;
static unsigned s_profFrames = 0;

static bool file_exists(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	fclose(f);
	return true;
}

static void try_load_bios()
{
	const char *pairs[][2] = {
		{ "biosnds9.bin", "biosnds7.bin" },
		{ "ROMS/biosnds9.bin", "ROMS/biosnds7.bin" },
		{ "ms0:/PSP/GAME/PSPNDS/biosnds9.bin", "ms0:/PSP/GAME/PSPNDS/biosnds7.bin" },
		{ NULL, NULL }
	};
	for (int i = 0; pairs[i][0]; i++) {
		if (file_exists(pairs[i][0]) && file_exists(pairs[i][1])) {
			CommonSettings.UseExtBIOS = true;
			strncpy(CommonSettings.ARM9BIOS, pairs[i][0], MAX_PATH - 1);
			strncpy(CommonSettings.ARM7BIOS, pairs[i][1], MAX_PATH - 1);
			CommonSettings.ARM9BIOS[MAX_PATH - 1] = 0;
			CommonSettings.ARM7BIOS[MAX_PATH - 1] = 0;
			s_biosMode = "external";
			printf("PSPNDS: using external BIOS %s / %s\n", pairs[i][0], pairs[i][1]);
			return;
		}
	}
	CommonSettings.UseExtBIOS = false;
	s_biosMode = "freebios";
}

extern "C" const char *pspnds_save_dir()
{
	return s_saveDir;
}

static void set_error(const char *msg)
{
	snprintf(s_error, sizeof(s_error), "%s", msg ? msg : "unknown error");
}

bool pspnds_init(const char *romPath, const char *saveDir)
{
	s_error[0] = 0;
	driver = &s_driver;
#ifdef PSP
	pspnds_init_mark("begin");
#endif

	path.init(romPath);
	path.LoadModulePath();
	if (saveDir && saveDir[0]) {
		if (saveDir[0] == '/' || saveDir[0] == '\\') {
			snprintf(s_saveDir, sizeof(s_saveDir), "%s", saveDir);
		} else {
			char cwd[MAX_PATH] = {};
			if (getcwd(cwd, sizeof(cwd)))
				snprintf(s_saveDir, sizeof(s_saveDir), "%s/%s", cwd, saveDir);
			else
				snprintf(s_saveDir, sizeof(s_saveDir), "%s", saveDir);
		}
		size_t n = strlen(s_saveDir);
		if (n + 1 < sizeof(s_saveDir) && s_saveDir[n - 1] != '/' && s_saveDir[n - 1] != '\\') {
			s_saveDir[n] = '/';
			s_saveDir[n + 1] = 0;
		}
		strncpy(path.pathToModule, s_saveDir, MAX_PATH - 1);
		path.pathToModule[MAX_PATH - 1] = 0;
		path.setpath(PathInfo::BATTERY, s_saveDir);
	}

	CommonSettings.use_jit = false;
	CommonSettings.jit_max_block_size = 16;
	CommonSettings.loadToMemory = false;
	CommonSettings.num_cores = 1;
	CommonSettings.advanced_timing = true;
	CommonSettings.BootFromFirmware = false;
	try_load_bios();

#ifdef PSP
	printf("PSPNDS: free RAM before NDS_Init %u\n", (unsigned)pspnds_probe_free_ram());
#endif
	if (NDS_Init() < 0) {
		set_error("NDS_Init failed");
		return false;
	}
#ifdef PSP
	printf("PSPNDS: free RAM after NDS_Init %u\n", (unsigned)pspnds_probe_free_ram());
	pspnds_init_mark("nds-init");
#endif

	slot1_Init();
	slot1_Change(NDS_SLOT1_RETAIL_AUTO);
	slot2_Init();
	slot2_Change(NDS_SLOT2_NONE);

	if (file_exists("pspnds-null3d"))
		s_3d = PSPNDS_3D_OFF;
#ifdef PSP
	op_hist_set_enabled(file_exists("pspnds-hist") ? 1 : 0);
	pspnds_apply_offload();
#endif
#ifdef PSP
	pspnds_init_mark("softraster-begin");
#endif
	if (!s_3d || !GPU->Change3DRendererByID(s_3d)) {
		GPU->Change3DRendererByID(RENDERID_NULL);
		s_3d = PSPNDS_3D_OFF;
	}
#ifdef PSP
	pspnds_init_mark("softraster-end");
#endif
	GPU->SetColorFormat(NDSColorFormat_BGR555_Rev);
	// PSPNDS presents nativeBuffer16. Resolving every frame into the custom
	// buffer copies both screens without changing the pixels we display.
	GPU->SetWillAutoResolveToCustomBuffer(false);

	printf("PSPNDS: selecting sound core\n");
#ifdef PSP
	if (SPU_ChangeSoundCore(1, 735 * 4) != 0)
		SPU_ChangeSoundCore(SNDCORE_DUMMY, 735 * 4);
	pspnds_init_mark("sound");
#else
	SPU_ChangeSoundCore(SNDCORE_DUMMY, 735 * 4);
#endif

	printf("PSPNDS: loading ROM %s\n", romPath);
#ifdef PSP
	pspnds_init_mark("rom-begin");
#endif
	int loadResult = NDS_LoadROM(romPath);
	printf("PSPNDS: NDS_LoadROM -> %d romsize=%u\n", loadResult, gameInfo.romsize);
	if (loadResult < 0) {
		set_error("NDS_LoadROM failed");
		NDS_DeInit();
		return false;
	}

#ifdef PSP
	printf("PSPNDS: free RAM after ROM load %u\n", (unsigned)pspnds_probe_free_ram());
	pspnds_init_mark("rom-end");
#endif
	printf("PSPNDS: save dir module=%s battery=%s\n", path.pathToModule, path.pathToBattery);
#ifdef PSP
	pspnds_apply_block_size();
	if (wanted(PSPNDS_OPT_JIT, "pspnds-interpreter") && pspnds_probe_free_ram() >= 768u * 1024u && mips_jit_init()) {
		s_jit = true;
		CommonSettings.use_jit = true;
#ifdef HAVE_JIT
		arm_jit_reset(true);
#endif
		printf("PSPNDS: dynarec enabled, free RAM %u\n", (unsigned)pspnds_probe_free_ram());
	} else {
		s_jit = false;
		CommonSettings.use_jit = false;
		printf("PSPNDS: dynarec fallback to interpreter, free RAM %u\n", (unsigned)pspnds_free_ram());
	}
	pspnds_init_mark("jit");
#endif
	execute = true;
	s_inited = true;
	return true;
}

void pspnds_shutdown()
{
	if (!s_inited)
		return;
	execute = false;
#ifdef PSP
	ge2d_reset();
#endif
	NDS_FreeROM();
	NDS_DeInit();
#ifdef PSP
	// The next ROM decides again whether the dynarec may run.
	mips_jit_shutdown();
#endif
	s_jit = false;
	CommonSettings.use_jit = false;
	s_inited = false;
}

#ifdef PSP
static void pspnds_apply_offload()
{
	const bool wantOffload = (s_cfgOffload >= 0)
		? (s_cfgOffload != 0)
		: wanted(PSPNDS_OPT_WORKER, "pspnds-serial");
	if (wantOffload)
		me_worker_init();
	psp_offload_set_enabled(wantOffload && me_worker_ready() ? 1 : 0);
	// ARM7 shares MMU state with ARM9, so keep the interpreter schedule unless
	// pspnds-arm7-parallel asks for the experimental second thread.
	bool arm7Parallel = false;
	if (s_cfgArm7 >= 0)
		arm7Parallel = s_cfgArm7 != 0 && psp_offload_ready();
	else
		arm7Parallel = wantOffload && file_exists("pspnds-arm7-parallel");
#ifndef PSPNDS_ARM7_ON_ME
	// The Media Engine has its own cache. armcpu_t, nds, and the sequencer are
	// still cached on both CPUs, so running ARM7 there corrupts shared state.
	// Build with ARM7_ON_ME=1 to work on it.
	if (psp_offload_using_me())
		arm7Parallel = false;
#endif
	psp_offload_set_arm7_parallel(arm7Parallel ? 1 : 0);
	// Media Engine and the main CPU do not share caches. While ARM7 runs on
	// the ME, both CPUs must see MMU state through the uncached alias.
	pspnds_mmu_set_uncached(arm7Parallel && psp_offload_using_me() ? 1 : 0);
	printf("PSPNDS: offload ready=%d me=%d arm7_parallel=%d\n",
		psp_offload_ready() ? 1 : 0,
		psp_offload_using_me() ? 1 : 0,
		psp_offload_arm7_parallel() ? 1 : 0);
}
#endif

void pspnds_set_options(unsigned options)
{
#ifdef PSP
	s_options = options;
#else
	(void)options;
#endif
}

void pspnds_configure_offload(int enableOffload, int arm7Parallel)
{
#ifdef PSP
	s_cfgOffload = enableOffload;
	s_cfgArm7 = arm7Parallel;
#else
	(void)enableOffload;
	(void)arm7Parallel;
#endif
}

bool pspnds_reconfigure(int enableOffload, int arm7Parallel, int renderer3d)
{
	if (!s_inited)
		return false;
	// SoftRasterizer is built for the current offload mode. Close it before
	// that mode changes, then construct the next renderer.
	if (GPU)
		GPU->Change3DRendererByID(RENDERID_NULL);
	pspnds_configure_offload(enableOffload, arm7Parallel);
#ifdef PSP
	pspnds_apply_offload();
	pspnds_apply_block_size();
#endif
	pspnds_set_3d_renderer(renderer3d);
	NDS_Reset();
	pspnds_set_cpu_jit(s_jit);
	execute = true;
	return true;
}

const char *pspnds_worker_backend_name()
{
#ifdef PSP
	if (!psp_offload_enabled() || !me_worker_ready())
		return "serial";
	return me_worker_backend_name();
#else
	return "serial";
#endif
}

bool pspnds_run_frame(const PspNdsPad &pad)
{
	if (!s_inited)
		return false;

	NDS_setPad(pad.right, pad.left, pad.down, pad.up, pad.select, pad.start,
		pad.b, pad.a, pad.y, pad.x, pad.l, pad.r, pad.debug, pad.lid);
	if (pad.touch)
		NDS_setTouchPos(pad.touchX, pad.touchY);
	else
		NDS_releaseTouch();
	NDS_beginProcessingInput();
	NDS_endProcessingInput();

#ifdef PSP
	unsigned t0 = sceKernelGetSystemTimeLow();
#endif
	NDS_exec<false>();
#ifdef PSP
	unsigned t1 = sceKernelGetSystemTimeLow();
#endif
	SPU_Emulate_user();
#ifdef PSP
	unsigned t2 = sceKernelGetSystemTimeLow();
	s_profCpuUs += t1 - t0;
	s_profSpuUs += t2 - t1;
	s_profFrames++;
#endif

	const NDSDisplayInfo &info = GPU->GetDisplayInfo();
	s_frame.top = info.nativeBuffer16[0];
	s_frame.bottom = info.nativeBuffer16[1];
	s_frame.width = GPU_FRAMEBUFFER_NATIVE_WIDTH;
	s_frame.height = GPU_FRAMEBUFFER_NATIVE_HEIGHT;
#ifdef PSP
	s_frame.vramTop = ge2d_screen(0);
	s_frame.vramBottom = ge2d_screen(1);
#endif
	return s_frame.top && s_frame.bottom;
}

const PspNdsFrame &pspnds_frame()
{
	return s_frame;
}

void pspnds_frame_to_ram()
{
#ifdef PSP
	ge2d_read_back();
#endif
}

void pspnds_set_2d_gpu(bool enable)
{
#ifdef PSP
	ge2d_set_enabled(enable);
#else
	(void)enable;
#endif
}

bool pspnds_2d_gpu()
{
#ifdef PSP
	return ge2d_enabled();
#else
	return false;
#endif
}

static bool write_ppm(const char *path, const uint16_t *src, int w, int h)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return false;
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	for (int i = 0; i < w * h; i++) {
		uint16_t p = src[i];
		unsigned char rgb[3];
		rgb[0] = (unsigned char)(((p >> 0) & 31) * 255 / 31);
		rgb[1] = (unsigned char)(((p >> 5) & 31) * 255 / 31);
		rgb[2] = (unsigned char)(((p >> 10) & 31) * 255 / 31);
		fwrite(rgb, 1, 3, f);
	}
	fclose(f);
	return true;
}

bool pspnds_dump_frames(const char *topPath, const char *bottomPath)
{
	if (!s_frame.top || !s_frame.bottom)
		return false;
	pspnds_frame_to_ram();
	return write_ppm(topPath, s_frame.top, s_frame.width, s_frame.height)
		&& write_ppm(bottomPath, s_frame.bottom, s_frame.width, s_frame.height);
}

const char *pspnds_last_error()
{
	return s_error;
}

void pspnds_set_frameskip(bool skip)
{
	if (skip)
		NDS_SkipNextFrame();
}

uint32_t pspnds_arm9_pc()
{
	return NDS_ARM9.instruct_adr;
}

uint32_t pspnds_arm7_pc()
{
	return NDS_ARM7.instruct_adr;
}

extern bool pspnds_fixed_rtc;

void pspnds_set_fixed_rtc(bool enable)
{
	pspnds_fixed_rtc = enable;
}

uint32_t pspnds_idle_skipped(int cpu)
{
#ifdef PSP
	const uint64_t whole = cpu ? idle_skip_stats.cycles[1] : idle_skip_stats.cycles[0];
	return (uint32_t)(whole / 1000);
#else
	(void)cpu;
	return 0;
#endif
}

uint32_t pspnds_state_hash()
{
	uint32_t h = 2166136261u;
	const uint32_t *ram = (const uint32_t *)MMU.MAIN_MEM;
	for (size_t i = 0; i < 4 * 1024 * 1024 / 4; i++)
		h = (h ^ ram[i]) * 16777619u;
	const armcpu_t *cpus[2] = { &NDS_ARM9, &NDS_ARM7 };
	for (int c = 0; c < 2; c++) {
		// R15 is left out: the dynarec does not keep the prefetch offset in it.
		for (int i = 0; i < 15; i++)
			h = (h ^ cpus[c]->R[i]) * 16777619u;
		h = (h ^ cpus[c]->CPSR.val) * 16777619u;
	}
	return h;
}

static size_t s_freeRam = 0;

size_t pspnds_probe_free_ram()
{
#ifdef PSP
	// pspSdkTotalFreeUserMemSize hangs this PPSSPP build, and
	// sceKernelTotalFreeMemSize reports the kernel partition. Probe the heap
	// only at init/load boundaries; the probe itself stalls the frame loop.
	size_t total = 0;
	void *blocks[96];
	int n = 0;
	size_t chunk = 1u << 20;
	while (n < 96) {
		void *p = malloc(chunk);
		if (p) {
			blocks[n++] = p;
			total += chunk;
		} else if (chunk > 4096) {
			chunk >>= 1;
		} else {
			break;
		}
	}
	while (n-- > 0)
		free(blocks[n]);
	s_freeRam = total;
	return total;
#else
	return 0;
#endif
}

size_t pspnds_free_ram()
{
	return s_freeRam;
}

void pspnds_set_cpu_jit(bool enable)
{
	s_jit = enable && mips_jit_available();
	CommonSettings.use_jit = s_jit;
#ifdef HAVE_JIT
	if (s_inited)
		arm_jit_reset(s_jit);
#endif
}

bool pspnds_cpu_jit_enabled()
{
	return s_jit && CommonSettings.use_jit;
}

const char *pspnds_cpu_mode_name()
{
	return pspnds_cpu_jit_enabled() ? "jit" : "interpreter";
}

void pspnds_set_audio_mute(bool mute)
{
#ifdef PSP
	psp_sound_set_mute(mute);
#else
	(void)mute;
#endif
}

bool pspnds_audio_muted()
{
#ifdef PSP
	return psp_sound_muted();
#else
	return true;
#endif
}

const char *pspnds_audio_backend_name()
{
#ifdef PSP
	return me_audio_backend_name();
#else
	return "dummy";
#endif
}

// Values match core3DList. The desktop oracle only has the software one.
void pspnds_set_3d_renderer(int renderer)
{
#ifndef PSP
	if (renderer == PSPNDS_3D_GE)
		renderer = PSPNDS_3D_SOFTWARE;
#endif
	s_3d = renderer;
	if (s_inited)
		GPU->Change3DRendererByID(s_3d);
}

int pspnds_3d_renderer()
{
	return s_3d;
}

void pspnds_profile_snapshot(unsigned *cpuUs, unsigned *spuUs, unsigned *frames)
{
	pspnds_profile_snapshot_ex(cpuUs, spuUs, NULL, NULL, NULL, NULL, frames);
}

void pspnds_profile_snapshot_ex(unsigned *cpuUs, unsigned *spuUs, unsigned *gpu2dUs, unsigned *gpu3dUs, unsigned *jitCompiled, unsigned *jitInterpreted, unsigned *frames)
{
	if (cpuUs)
		*cpuUs = s_profCpuUs;
	if (spuUs)
		*spuUs = s_profSpuUs;
	if (frames)
		*frames = s_profFrames;
#ifdef PSP
	if (gpu2dUs)
		*gpu2dUs = pspnds_prof_2d_us;
	if (gpu3dUs)
		*gpu3dUs = pspnds_prof_3d_us;
	pspnds_prof_2d_us = 0;
	pspnds_prof_3d_us = 0;
#else
	if (gpu2dUs)
		*gpu2dUs = 0;
	if (gpu3dUs)
		*gpu3dUs = 0;
#endif
#ifdef HAVE_JIT
	if (jitCompiled)
		*jitCompiled = jit_compiled_ops;
	if (jitInterpreted)
		*jitInterpreted = jit_interpreted_ops;
	jit_compiled_ops = 0;
	jit_interpreted_ops = 0;
#else
	if (jitCompiled)
		*jitCompiled = 0;
	if (jitInterpreted)
		*jitInterpreted = 0;
#endif
	s_profCpuUs = 0;
	s_profSpuUs = 0;
	s_profFrames = 0;
}

const char *pspnds_bios_mode_name()
{
	return s_biosMode;
}
