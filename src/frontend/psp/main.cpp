#include "emu.h"
#include "rom_pager.h"
#include "jit/mips_jit.h"
#include "gu_display.h"
#include "vfpu_ops.h"
#include "me_audio.h"
#include "op_hist.h"
#include "me_worker.h"
#include "psp_offload.h"
#include "rom_browser.h"
#include "ui.h"
#include "pad_map.h"
#include "hw_mark.h"
extern unsigned int pspnds_jit_code_bytes();
extern unsigned int pspnds_jit_full_resets;

#include <algorithm>
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspdebug.h>
#include <psppower.h>
#include <pspiofilemgr.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>

PSP_MODULE_INFO("PSPNDS", 0, 0, 1);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_MAIN_THREAD_STACK_SIZE_KB(1024);
PSP_HEAP_SIZE_KB(-1024);

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272
#define MAX_ROMS PSPNDS_MAX_ROMS

volatile int pspnds_running = 1; // 0 once Home > Exit was chosen
static unsigned s_presentUs = 0;

static int exit_callback(int, int, void *)
{
	pspnds_running = 0;
	return 0;
}

static int callback_thread(SceSize, void *)
{
	int cbid = sceKernelCreateCallback("Exit Callback", exit_callback, NULL);
	sceKernelRegisterExitCallback(cbid);
	sceKernelSleepThreadCB();
	return 0;
}

static void setup_callbacks()
{
	int thid = sceKernelCreateThread("update_thread", callback_thread, 0x11, 0xFA0, 0, 0);
	if (thid >= 0)
		sceKernelStartThread(thid, 0, 0);
}

static void clear_fb(uint16_t *dst, uint16_t color)
{
	vfpu_clear16(dst, color, BUF_WIDTH * SCR_HEIGHT);
}

static const uint8_t kFont[96][5] = {
	{0,0,0,0,0},{0,0,0x5F,0,0},{0,7,0,7,0},{0x14,0x7F,0x14,0x7F,0x14},
	{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},
	{0,5,3,0,0},{0,0x1C,0x22,0x41,0},{0,0x41,0x22,0x1C,0},{0x14,0x08,0x3E,0x08,0x14},
	{0x08,0x08,0x3E,0x08,0x08},{0,0x50,0x30,0,0},{0x08,0x08,0x08,0x08,0x08},
	{0,0x60,0x60,0,0},{0x20,0x10,0x08,0x04,0x02},{0x3E,0x51,0x49,0x45,0x3E},
	{0,0x42,0x7F,0x40,0},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
	{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},
	{0x01,0x71,0x09,0x05,0x03},{0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},
	{0,0x36,0x36,0,0},{0,0x56,0x36,0,0},{0x08,0x14,0x22,0x41,0},{0x14,0x14,0x14,0x14,0x14},
	{0,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},{0x32,0x49,0x79,0x41,0x3E},
	{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
	{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
	{0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0,0x41,0x7F,0x41,0},
	{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
	{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
	{0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
	{0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
	{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
	{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0,0x7F,0x41,0x41,0},
	{0x02,0x04,0x08,0x10,0x20},{0,0x41,0x41,0x7F,0},{0x04,0x02,0x01,0x02,0x04},
	{0x40,0x40,0x40,0x40,0x40},{0,1,2,4,0},{0x20,0x54,0x54,0x54,0x78},
	{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},
	{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
	{0x7F,0x08,0x04,0x04,0x78},{0,0x44,0x7D,0x40,0},{0x20,0x40,0x44,0x3D,0},
	{0x7F,0x10,0x28,0x44,0},{0,0x41,0x7F,0x40,0},{0x7C,0x04,0x18,0x04,0x78},
	{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},{0x7C,0x14,0x14,0x14,0x08},
	{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
	{0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},
	{0x3C,0x40,0x30,0x40,0x3C},{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},
	{0x44,0x64,0x54,0x4C,0x44},{0,0x08,0x36,0x41,0},{0,0,0x7F,0,0},
	{0,0x41,0x36,0x08,0},{0x10,0x08,0x08,0x10,0x08},{0,0,0,0,0}
};

static void draw_char(uint16_t *dst, int x, int y, char ch, uint16_t color)
{
	if (ch < 32 || ch > 127)
		ch = '?';
	const uint8_t *glyph = kFont[ch - 32];
	for (int col = 0; col < 5; col++) {
		uint8_t bits = glyph[col];
		for (int row = 0; row < 7; row++) {
			if (bits & (1 << row)) {
				int px = x + col;
				int py = y + row;
				if (px >= 0 && px < SCR_WIDTH && py >= 0 && py < SCR_HEIGHT)
					dst[py * BUF_WIDTH + px] = color;
			}
		}
	}
}

static void draw_text(uint16_t *dst, int x, int y, const char *text, uint16_t color)
{
	for (int i = 0; text[i]; i++)
		draw_char(dst, x + i * 6, y, text[i], color);
}

static void dirname_of(const char *path, char *out, size_t outSize)
{
	snprintf(out, outSize, "%s", path);
	char *slash = strrchr(out, '/');
	if (slash)
		*slash = 0;
	else
		snprintf(out, outSize, ".");
}

static int scan_roms(RomEntry *roms, int maxRoms)
{
	return rom_browser_scan(roms, maxRoms);
}

static void present_fb(uint16_t *fb)
{
	sceKernelDcacheWritebackAll();
	sceDisplaySetFrameBuf(fb, BUF_WIDTH, PSP_DISPLAY_PIXEL_FORMAT_565, PSP_DISPLAY_SETBUF_NEXTFRAME);
	sceDisplayWaitVblankStart();
}

static bool file_present(const char *path);

// Shared by the library and the benchmark. Only one of them runs per boot.
static RomEntry s_roms[MAX_ROMS];

// 0 when debug files are off, else the frame to dump.
static int debug_frame()
{
	FILE *f = fopen("pspnds-debug", "r");
	if (!f)
		f = fopen("ms0:/PSP/GAME/PSPNDS/pspnds-debug", "r");
	if (!f)
		return 0;
	int frame = 30;
	if (fscanf(f, "%d", &frame) != 1 || frame < 1)
		frame = 30;
	fclose(f);
	return frame;
}

static bool autoload_requested()
{
	return file_present("pspnds-autoload")
		|| file_present("ms0:/PSP/GAME/PSPNDS/pspnds-autoload")
		|| file_present("ef0:/PSP/GAME/PSPNDS/pspnds-autoload");
}

// What can change while a game runs.
static void apply_ui_config(const UiConfig &cfg)
{
	// Changing the renderer rebuilds it, so skip that when nothing changed.
	if (cfg.renderer3d != pspnds_3d_renderer())
		pspnds_set_3d_renderer(cfg.renderer3d);
	pspnds_set_2d_gpu(cfg.renderer2d != 0);
	pspnds_set_audio_mute(cfg.mute != 0);
	me_audio_volume(cfg.volume);
}

static void save_dir_for(const char *romPath, char *saveDir, size_t saveDirSize)
{
	dirname_of(romPath, saveDir, saveDirSize);
	size_t saveLen = strlen(saveDir);
	if (saveLen + 1 < saveDirSize && (saveLen == 0 || saveDir[saveLen - 1] != '/')) {
		saveDir[saveLen] = '/';
		saveDir[saveLen + 1] = 0;
	}
}

static uint16_t s_hudLine[512 * 8] __attribute__((aligned(16)));
static uint16_t s_cursorTex[16 * 16] __attribute__((aligned(16)));

static void hud_clear_line()
{
	vfpu_clear16(s_hudLine, 0, 512 * 8);
}

static void hud_draw_plate(const char *text)
{
	int w = 8;
	if (text) {
		for (int i = 0; text[i]; i++)
			w += 6;
	}
	if (w > 500)
		w = 500;
	uint16_t pixel = 0x8000 | 0x0842;
	for (int row = 0; row < 8; row++) {
		for (int col = 0; col < w; col++)
			s_hudLine[row * 512 + col] = pixel;
	}
}

static void hud_draw_text(int x, const char *text, uint16_t color)
{
	uint16_t pixel = (uint16_t)(0x8000 | (color & 0x7FFF));
	for (int i = 0; text[i]; i++) {
		char ch = text[i];
		if (ch < 32 || ch > 127)
			ch = '?';
		const uint8_t *glyph = kFont[ch - 32];
		for (int col = 0; col < 5; col++) {
			uint8_t bits = glyph[col];
			for (int row = 0; row < 7; row++) {
				if (bits & (1 << row)) {
					int px = x + i * 6 + col;
					if (px >= 0 && px < 512)
						s_hudLine[row * 512 + px] = pixel;
				}
			}
		}
	}
}

// A ring with a dot, dark around the edge so that it shows on any picture.
static void hud_build_cursor()
{
	static const char *const shape[11] = {
		"...#####...",
		"..#ooooo#..",
		".#oo###oo#.",
		"#oo#...#oo#",
		"#o#..#..#o#",
		"#o#.#o#.#o#",
		"#o#..#..#o#",
		"#oo#...#oo#",
		".#oo###oo#.",
		"..#ooooo#..",
		"...#####..."
	};
	vfpu_clear16(s_cursorTex, 0, 16 * 16);
	for (int y = 0; y < 11; y++) {
		for (int x = 0; x < 11; x++) {
			if (shape[y][x] != '.')
				s_cursorTex[y * 16 + x] = shape[y][x] == 'o' ? 0xFFFF : 0x8000;
		}
	}
}

static void draw_screen(const uint16_t *ram, unsigned vram, const UiRect &r, bool smooth)
{
	if (!r.w)
		return;
	if (vram)
		gu_display_draw_vram(vram, r.x, r.y, r.w, r.h, smooth);
	else
		gu_display_draw_screen(ram, r.x, r.y, r.w, r.h, smooth);
}

static void present(const PspNdsFrame &frame, const UiConfig &cfg, const PadState &pad, bool stylus, const char *status)
{
	if (!frame.top || !frame.bottom)
		return;
	UiRect at[2];
	ui_place_screens(cfg, stylus, at);
	gu_display_begin_frame();
	draw_screen(frame.top, frame.vramTop, at[0], cfg.smooth != 0);
	draw_screen(frame.bottom, frame.vramBottom, at[1], cfg.smooth != 0);
	if (status[0]) {
		hud_clear_line();
		hud_draw_plate(status);
		hud_draw_text(4, status, 0x7FFF);
		gu_display_draw_sprite5551(s_hudLine, 512, 8, 0, 264, 480, 8);
	}
	const UiRect &touch = at[1];
	const bool show = cfg.pointer == UI_POINTER_ALWAYS || (cfg.pointer == UI_POINTER_USED && pad.idleUs < 1500000);
	if (touch.w && show) {
		hud_build_cursor();
		gu_display_draw_sprite5551(s_cursorTex, 16, 16,
			touch.x + (int)(pad.x * touch.w / 256.0f) - 5, touch.y + (int)(pad.y * touch.h / 192.0f) - 5, 11, 11);
	}
	gu_display_end_frame();
}

static bool file_present(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	fclose(f);
	return true;
}

static bool bench_requested()
{
	return file_present("pspnds-bench")
		|| file_present("ms0:/PSP/GAME/PSPNDS-BENCH/pspnds-bench")
		|| file_present("ef0:/PSP/GAME/PSPNDS-BENCH/pspnds-bench");
}

static int rom_rank(const char *name)
{
	if (!strcasecmp(name, "homebrew_pattern.nds"))
		return 0;
	if (!strcasecmp(name, "tetris_ds.nds"))
		return 1;
	if (!strcasecmp(name, "mario64ds.nds"))
		return 2;
	if (!strcasecmp(name, "castlevania_dos.nds"))
		return 3;
	return 10;
}

static void bench_status(uint16_t *fb, const char *line1, const char *line2, const char *line3)
{
	clear_fb(fb, 0x0000);
	draw_text(fb, 16, 16, "PSPNDS hardware benchmark", 0xFFFF);
	draw_text(fb, 16, 40, line1, 0x07E0);
	if (line2)
		draw_text(fb, 16, 56, line2, 0xFFFF);
	if (line3)
		draw_text(fb, 16, 72, line3, 0xBDF7);
	draw_text(fb, 16, 248, "Leave it running. It writes a log and exits.", 0xBDF7);
	present_fb(fb);
}

static void bench_flush(FILE *log)
{
	if (!log)
		return;
	fflush(log);
	sceIoSync("ms0:", 0);
}

static void bench_save_dir(const char *romPath, char *saveDir, size_t saveDirSize)
{
	dirname_of(romPath, saveDir, saveDirSize);
	size_t saveLen = strlen(saveDir);
	if (saveLen + 1 < saveDirSize && (saveLen == 0 || saveDir[saveLen - 1] != '/')) {
		saveDir[saveLen] = '/';
		saveDir[saveLen + 1] = 0;
	}
}

static void run_hwbench(uint16_t *fb)
{
	pspnds_hw_mark_enable(1);
	const bool quick = file_present("pspnds-bench-quick");
	const int warmup = quick ? 8 : 45;
	const int measure = quick ? 16 : 90;
	FILE *log = fopen("pspnds-hwbench.txt", "w");
	if (!log)
		log = fopen("ms0:/PSP/GAME/PSPNDS-BENCH/pspnds-hwbench.txt", "w");
	if (log) {
		fprintf(log, "step=open\n");
		bench_flush(log);
	}

	bench_status(fb, "Starting", me_worker_backend_name(), 0);
	scePowerSetClockFrequency(333, 333, 166);
	if (log) {
		fprintf(log, "step=clock\n");
		bench_flush(log);
	}

	unsigned dcacheUs = 0;
	{
		unsigned t0 = sceKernelGetSystemTimeLow();
		for (int i = 0; i < 256; i++)
			sceKernelDcacheWritebackInvalidateAll();
		dcacheUs = sceKernelGetSystemTimeLow() - t0;
	}
	if (log) {
		fprintf(log, "step=dcache dcache256_us=%u\n", dcacheUs);
		bench_flush(log);
	}

	if (log) {
		fprintf(log, "step=me-init-begin\n");
		bench_flush(log);
	}
	bench_status(fb, "Media Engine init", "Leave it running if this stays up.", 0);
	me_worker_init();
	if (log) {
		fprintf(log, "step=me-init-end worker=%s me=%d\n",
			me_worker_backend_name(), me_worker_using_me() ? 1 : 0);
		bench_flush(log);
	}
	bench_status(fb, "Media Engine ping", me_worker_backend_name(), 0);
	unsigned pingUs = me_worker_ready() ? me_worker_ping_us(256) : 0;
	if (log) {
		fprintf(log, "step=me-ping ping256_us=%u timeout=%d\n",
			pingUs, me_worker_timed_out());
		bench_flush(log);
	}

	if (log) {
		fprintf(log, "pspnds-hwbench clock=333 warmup=%d measure=%d quick=%d\n",
			warmup, measure, quick ? 1 : 0);
		fprintf(log, "worker=%s me=%d ping256_us=%u dcache256_us=%u free=%u\n",
			me_worker_backend_name(),
			me_worker_using_me() ? 1 : 0,
			pingUs, dcacheUs, (unsigned)pspnds_probe_free_ram());
		bench_flush(log);
	}

	RomEntry *roms = s_roms;
	int romCount = scan_roms(roms, MAX_ROMS);
	for (int i = 0; i < romCount; i++) {
		for (int j = i + 1; j < romCount; j++) {
			if (rom_rank(roms[j].name) < rom_rank(roms[i].name)) {
				RomEntry tmp = roms[i];
				roms[i] = roms[j];
				roms[j] = tmp;
			}
		}
	}
	if (romCount > 4)
		romCount = 4;

	if (romCount == 0 && log) {
		fprintf(log, "error=no-roms\n");
		bench_flush(log);
	}

	struct BenchConfig {
		const char *name;
		int offload;
		int arm7;
		int use3d;
	};
	const BenchConfig configs[] = {
		{ "serial_3d", 0, 0, 1 },
		{ "raster_3d", 1, 0, 1 },
		{ "arm7_3d", 1, 1, 1 },
		{ "serial_no3d", 0, 0, 0 },
	};

	PspNdsPad pad = {};
	for (int r = 0; r < romCount; r++) {
		char saveDir[512];
		bench_save_dir(roms[r].path, saveDir, sizeof(saveDir));
		pspnds_shutdown();
		pspnds_configure_offload(configs[0].offload, configs[0].arm7);
		pspnds_set_3d_renderer(configs[0].use3d);
		if (log) {
			fprintf(log, "loading rom=%s\n", roms[r].name);
			bench_flush(log);
			fclose(log);
			log = NULL;
		}
		if (!pspnds_init(roms[r].path, saveDir)) {
			log = fopen("pspnds-hwbench.txt", "a");
			if (!log)
				log = fopen("ms0:/PSP/GAME/PSPNDS-BENCH/pspnds-hwbench.txt", "a");
			if (log) {
				fprintf(log, "rom=%s error=%s\n", roms[r].name, pspnds_last_error());
				bench_flush(log);
			}
			continue;
		}
		log = fopen("pspnds-hwbench.txt", "a");
		if (!log)
			log = fopen("ms0:/PSP/GAME/PSPNDS-BENCH/pspnds-hwbench.txt", "a");
		if (log) {
			fprintf(log, "init-ok rom=%s free=%u\n", roms[r].name, (unsigned)pspnds_probe_free_ram());
			bench_flush(log);
		}
		pspnds_set_frameskip(false);

		for (int c = 0; c < 4; c++) {
			char line[128];
			snprintf(line, sizeof(line), "%s  %s", roms[r].name, configs[c].name);
			bench_status(fb, line, "Running", 0);

			if (log) {
				fprintf(log, "starting rom=%s config=%s\n", roms[r].name, configs[c].name);
				bench_flush(log);
			}
			if (log) {
				fprintf(log, "mark=frames-begin rom=%s config=%s\n", roms[r].name, configs[c].name);
				bench_flush(log);
			}
			if (log) {
				fclose(log);
				log = NULL;
			}
			if (c > 0 && !pspnds_reconfigure(configs[c].offload, configs[c].arm7, configs[c].use3d)) {
				log = fopen("pspnds-hwbench.txt", "a");
				if (!log)
					log = fopen("ms0:/PSP/GAME/PSPNDS-BENCH/pspnds-hwbench.txt", "a");
				if (log) {
					fprintf(log, "rom=%s config=%s error=reconfigure\n",
						roms[r].name, configs[c].name);
					bench_flush(log);
				}
				continue;
			}
			log = fopen("pspnds-hwbench.txt", "a");
			if (!log)
				log = fopen("ms0:/PSP/GAME/PSPNDS-BENCH/pspnds-hwbench.txt", "a");
			if (log) {
				fprintf(log, "mark=reconfigure-done rom=%s config=%s\n", roms[r].name, configs[c].name);
				bench_flush(log);
			}
			pspnds_set_frameskip(false);

			for (int f = 0; f < warmup; f++)
				pspnds_run_frame(pad);
			if (log) {
				fprintf(log, "mark=warmup-done rom=%s config=%s\n", roms[r].name, configs[c].name);
				bench_flush(log);
			}
			{
				unsigned cpuUs = 0, spuUs = 0, frames = 0;
				pspnds_profile_snapshot(&cpuUs, &spuUs, &frames);
			}

			unsigned cpuAcc = 0, spuAcc = 0, gpu2dAcc = 0, gpu3dAcc = 0;
			unsigned jitCAcc = 0, jitIAcc = 0;
			unsigned t0 = sceKernelGetSystemTimeLow();
			for (int f = 0; f < measure; f++) {
				pspnds_run_frame(pad);
				unsigned cpuUs = 0, spuUs = 0, gpu2dUs = 0, gpu3dUs = 0;
				unsigned jitC = 0, jitI = 0, frames = 0;
				pspnds_profile_snapshot_ex(&cpuUs, &spuUs, &gpu2dUs, &gpu3dUs, &jitC, &jitI, &frames);
				cpuAcc += cpuUs;
				spuAcc += spuUs;
				gpu2dAcc += gpu2dUs;
				gpu3dAcc += gpu3dUs;
				jitCAcc += jitC;
				jitIAcc += jitI;
			}
			unsigned elapsed = sceKernelGetSystemTimeLow() - t0;
			unsigned fps100 = elapsed ? (unsigned)((measure * 100000000ull) / elapsed) : 0;

			if (log) {
				fprintf(log,
					"rom=%s config=%s worker=%s me=%d offload=%d arm7=%d 3d=%d frames=%d elapsed_us=%u fps100=%u cpu_us=%u gpu2d_us=%u gpu3d_us=%u spu_us=%u jit_compiled=%u jit_interpreted=%u arm9=%08x arm7=%08x free=%u cache=%u hits=%u misses=%u\n",
					roms[r].name, configs[c].name, pspnds_worker_backend_name(),
					psp_offload_using_me() ? 1 : 0,
					configs[c].offload, configs[c].arm7, configs[c].use3d,
					measure, elapsed, fps100, cpuAcc, gpu2dAcc, gpu3dAcc, spuAcc,
					jitCAcc, jitIAcc, pspnds_arm9_pc(), pspnds_arm7_pc(),
					(unsigned)pspnds_probe_free_ram(),
					(unsigned)rom_pager_cached_bytes(),
					rom_pager_hits(), rom_pager_misses());
				bench_flush(log);
			}

			snprintf(line, sizeof(line), "%s  %u.%02u FPS", configs[c].name, fps100 / 100, fps100 % 100);
			bench_status(fb, roms[r].name, line, 0);
		}
		pspnds_shutdown();
	}

	if (log) {
		fprintf(log, "done=1\n");
		bench_flush(log);
		fclose(log);
	}
	FILE *done = fopen("pspnds-hwbench.done", "w");
	if (done) {
		fprintf(done, "ok\n");
		fflush(done);
		fclose(done);
	}
	sceIoSync("ms0:", 0);

	bench_status(fb, "Benchmark complete", "pspnds-hwbench.txt written", "You can power off and reinsert the card.");
	sceKernelDelayThread(3 * 1000 * 1000);
}

// One DS frame at 59.83 a second.
static const SceInt64 kFrameUs = 16715;

static void write_status(const UiConfig &cfg, int fps, int shown, size_t freeRam, char *out, size_t size)
{
	out[0] = 0;
	if (cfg.status == UI_STATUS_SPEED) {
		snprintf(out, size, "%d FPS", fps);
	} else if (cfg.status == UI_STATUS_FULL) {
		const int battery = scePowerIsBatteryExist() ? scePowerGetBatteryLifePercent() : -1;
		int n = snprintf(out, size, "%d FPS  shown %d", fps, shown);
		if (battery >= 0)
			n += snprintf(out + n, size - n, "  battery %d%%", battery);
		snprintf(out + n, size - n, "  free %u KB", (unsigned)(freeRam / 1024));
	}
}

int main(int argc, char **argv)
{
	setup_callbacks();
	scePowerSetClockFrequency(333, 333, 166);
	sceCtrlSetSamplingCycle(0);
	sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

	uint16_t *fb = (uint16_t *)(0x44000000);
	sceDisplaySetMode(0, SCR_WIDTH, SCR_HEIGHT);
	sceDisplaySetFrameBuf(fb, BUF_WIDTH, PSP_DISPLAY_PIXEL_FORMAT_565, PSP_DISPLAY_SETBUF_NEXTFRAME);

	if (bench_requested()) {
		run_hwbench(fb);
		me_worker_shutdown();
		sceKernelExitGame();
		return 0;
	}

	// Create a "pspnds-debug" file next to the EBOOT to get the profile, baseline,
	// and frame dumps. Normal play never writes them. The file may hold the frame
	// number to compare against the oracle; it defaults to 30.
	const int debugFrame = debug_frame();
	const bool debugFiles = debugFrame > 0;
	pspnds_set_fixed_rtc(debugFiles);

	UiConfig cfg;
	ui_config_load(&cfg);
	RomEntry *roms = s_roms;
	const int romCount = scan_roms(roms, MAX_ROMS);
	const bool argvRom = (argc > 1 && argv[1] && strlen(argv[1]) > 4 &&
		!strcasecmp(argv[1] + strlen(argv[1]) - 4, ".nds"));
	const bool oneShot = argvRom || (autoload_requested() && romCount > 0);

	RomEntry *chosen = 0; // in the library, or null for a game from the command line
	bool again = false;   // the game was reset
	while (pspnds_running) {
		char romPath[512] = {};
		if (argvRom) {
			snprintf(romPath, sizeof(romPath), "%s", argv[1]);
		} else {
			if (oneShot) {
				chosen = &roms[0];
			} else if (!again) {
				const int choice = ui_run_browser(roms, romCount, &cfg);
				if (choice < 0)
					break;
				chosen = &roms[choice];
			}
			snprintf(romPath, sizeof(romPath), "%s", chosen->path);
		}
		again = false;

		RomEntry loading = {};
		if (chosen) {
			loading = *chosen;
		} else {
			snprintf(loading.path, sizeof(loading.path), "%s", romPath);
			snprintf(loading.name, sizeof(loading.name), "%s", romPath);
			rom_browser_load_meta(&loading);
		}

		uint32_t romSize = 0;
		if (!rom_pager_probe(romPath, &romSize)) {
			ui_run_message(cfg, "Cannot open this game", romPath);
			if (oneShot)
				break;
			continue;
		}
		if (!rom_browser_valid(romPath)) {
			ui_run_message(cfg, "This is not a complete DS game", "The file may be damaged, cut short, or still zipped.");
			if (oneShot)
				break;
			continue;
		}
		ui_draw_loading(cfg, &loading, "Starting");

		char saveDir[512];
		save_dir_for(romPath, saveDir, sizeof(saveDir));

		printf("PSPNDS: init rom=%s size=%u save=%s\n", romPath, romSize, saveDir);
		// Start in the chosen renderer instead of building the default one first.
		pspnds_set_3d_renderer(cfg.renderer3d);
		pspnds_set_options(cfg.options);
		if (!pspnds_init(romPath, saveDir)) {
			ui_run_message(cfg, "This game did not start", pspnds_last_error());
			if (oneShot)
				break;
			continue;
		}

		if (!gu_display_ready())
			gu_display_init();
		apply_ui_config(cfg);

		PadState padState;
		pad_reset(&padState);
		int frames = 0, fps = 0, shownFps = 0;
		bool dumped = false;
		size_t freeRam = pspnds_free_ram();
		char status[96] = "";
		SceCtrlData pad;
		u32 lastTick = sceKernelGetSystemTimeLow();
		int fpsFrames = 0, shownFrames = 0;
		size_t lowestRam = freeRam;
		const SceInt64 runStart = sceKernelGetSystemTimeWide();
		gu_wait_us = 0;
		SceInt64 due = runStart; // when the next DS frame should start
		int skipped = 0;
		bool wasFast = false;
		UiPauseResult result = UI_PAUSE_RESUME;

		while (pspnds_running) {
			// Reading would wait for the next screen refresh, which keeps a late game late.
			sceCtrlPeekBufferPositive(&pad, 1);
			PadResult input;
			pad_map(cfg, pad, sceKernelGetSystemTimeLow(), &padState, &input);

			if (input.menu) {
				pspnds_frame_to_ram();
				me_audio_clear();
				result = (UiPauseResult)ui_run_pause(pspnds_frame(), &cfg, loading.title);
				ui_config_save(&cfg);
				if (result != UI_PAUSE_RESUME)
					break;
				apply_ui_config(cfg);
				padState.blocked = ~0u;
				padState.menuUs = 0;
				padState.lastUs = 0;
				due = sceKernelGetSystemTimeWide();
				// Time in the menu is not game time.
				lastTick = sceKernelGetSystemTimeLow();
				fpsFrames = shownFrames = 0;
				status[0] = 0;
				continue;
			}
			if (input.swap)
				cfg.mainScreen ^= 1;
			if (input.fast != wasFast) {
				wasFast = input.fast;
				me_audio_mute(wasFast || cfg.mute);
			}

			if (frames == 0)
				printf("PSPNDS: first frame\n");
			const SceInt64 late = sceKernelGetSystemTimeWide() - due;
			bool skip = false;
			if (frames >= 30) {
				if (input.fast)
					skip = skipped < 3;
				else if (cfg.frameskip && skipped < cfg.frameskip)
					skip = !cfg.adaptive || late > kFrameUs;
			}
			skipped = skip ? skipped + 1 : 0;
			pspnds_set_frameskip(skip);
			pspnds_run_frame(input.nds);

			if (!skip) {
				u32 presentStart = sceKernelGetSystemTimeLow();
				present(pspnds_frame(), cfg, padState, input.stylus, status);
				s_presentUs += sceKernelGetSystemTimeLow() - presentStart;
				shownFrames++;
			}

			// Hold the DS to its own speed. Time lost beyond a few frames is given up.
			due += kFrameUs;
			const SceInt64 left = due - sceKernelGetSystemTimeWide();
			if (input.fast || left < -4 * kFrameUs)
				due = sceKernelGetSystemTimeWide() - (input.fast ? 0 : 4 * kFrameUs);
			else if (left > 0 && !debugFiles)
				sceKernelDelayThread((SceUInt)left);

			frames++;
			fpsFrames++;
			u32 now = sceKernelGetSystemTimeLow();
			if (now - lastTick >= 1000000) {
				const unsigned span = now - lastTick;
				fps = (int)((fpsFrames * 1000000ull + span / 2) / span);
				shownFps = (int)((shownFrames * 1000000ull + span / 2) / span);
				fpsFrames = shownFrames = 0;
				lastTick = now;
				freeRam = pspnds_free_ram();
				if (freeRam < lowestRam)
					lowestRam = freeRam;
				write_status(cfg, fps, shownFps, freeRam, status, sizeof(status));
				unsigned cpuUs = 0, spuUs = 0, gpu2dUs = 0, gpu3dUs = 0, jitCompiled = 0, jitInterpreted = 0, profFrames = 0;
				pspnds_profile_snapshot_ex(&cpuUs, &spuUs, &gpu2dUs, &gpu3dUs, &jitCompiled, &jitInterpreted, &profFrames);
				FILE *prof = debugFiles ? fopen("pspnds-profile.txt", "w") : NULL;
				if (prof) {
					fprintf(prof, "rom=%s fps=%d skip=%d adaptive=%d frames=%u cpu_us=%u gpu2d_us=%u gpu3d_us=%u spu_us=%u present_us=%u jit_compiled=%u jit_interpreted=%u 3d=%d bios=%s free=%u\n",
						romPath, fps, cfg.frameskip, cfg.adaptive, profFrames,
						cpuUs, gpu2dUs, gpu3dUs, spuUs, s_presentUs, jitCompiled, jitInterpreted,
						pspnds_3d_renderer(),
						pspnds_bios_mode_name(), (unsigned)pspnds_free_ram());
					fclose(prof);
				}
				s_presentUs = 0;
			}

			if (debugFiles && !dumped && frames >= debugFrame) {
				pspnds_dump_frames("frame_top.ppm", "frame_bot.ppm");
				FILE *log = fopen("pspnds-baseline.txt", "w");
				if (log) {
					fprintf(log, "rom=%s size=%u frames=%d fps=%d free=%u minfree=%u cache=%u hits=%u misses=%u cpu=%s jit=%s audio=%s arm9=%08x arm7=%08x state=%08x run_ms=%u idle9=%u idle7=%u code=%u resets=%u ge_wait_us=%u\n",
						romPath, romSize, frames, fps,
						(unsigned)pspnds_probe_free_ram(), (unsigned)lowestRam,
						(unsigned)rom_pager_cached_bytes(),
						rom_pager_hits(), rom_pager_misses(),
						pspnds_cpu_mode_name(), mips_jit_status(),
						pspnds_audio_muted() ? "muted" : pspnds_audio_backend_name(),
						pspnds_arm9_pc(), pspnds_arm7_pc(), pspnds_state_hash(),
						(unsigned)((sceKernelGetSystemTimeWide() - runStart) / 1000),
						(unsigned)pspnds_idle_skipped(0), (unsigned)pspnds_idle_skipped(1),
						(unsigned)pspnds_jit_code_bytes(), (unsigned)pspnds_jit_full_resets,
						gu_wait_us);
					fclose(log);
				}
				dumped = true;
			}

			if (debugFiles && frames == 90) {
				op_hist_dump("pspnds-hist.txt");
				FILE *log = fopen("pspnds-perf.txt", "w");
				if (log) {
					fprintf(log, "rom=%s frames=%d fps=%d skip=%d adaptive=%d audio=%s cpu=%s 3d=%d bios=%s free=%u cache=%u\n",
						romPath, frames, fps, cfg.frameskip, cfg.adaptive,
						pspnds_audio_muted() ? "muted" : pspnds_audio_backend_name(),
						pspnds_cpu_mode_name(), pspnds_3d_renderer(),
						pspnds_bios_mode_name(), (unsigned)pspnds_probe_free_ram(),
						(unsigned)rom_pager_cached_bytes());
					fclose(log);
				}
			}
		}

		pspnds_shutdown();
		if (chosen)
			rom_browser_refresh_save(chosen);
		again = result == UI_PAUSE_RESET;
		if (result == UI_PAUSE_EXIT || (oneShot && !again))
			break;
	}

	ui_config_save(&cfg);
	me_worker_shutdown();
	mips_jit_shutdown();
	if (gu_display_ready())
		gu_display_shutdown();
	sceKernelExitGame();
	return 0;
}
