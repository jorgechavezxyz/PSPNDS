#include "emu.h"
#include "rom_pager.h"
#include "jit/mips_jit.h"
#include "gu_display.h"
#include "vfpu_ops.h"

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
PSP_HEAP_SIZE_KB(-1024);

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272
#define MAX_ROMS 128

static int s_running = 1;
static int s_frameskip = 1;
static bool s_adaptiveSkip = true;
static unsigned s_presentUs = 0;

static int exit_callback(int, int, void *)
{
	s_running = 0;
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

enum Layout { LAYOUT_STACKED, LAYOUT_SWAPPED, LAYOUT_TOP, LAYOUT_BOTTOM };

struct UiState {
	Layout layout;
	int cursorX;
	int cursorY;
	bool paused;
	bool dumped;
	int frames;
	int fps;
	bool stylusDown;
	size_t freeRam;
};

struct RomEntry {
	char path[512];
	char name[128];
};

static uint16_t rgb555_to_565(uint16_t p)
{
	// DeSmuME nativeBuffer16 stores DS BGR555 with red in bits 0-4.
	// PPSSPP's 565 framebuffer treats the high bits as blue, so pack BGR565.
	unsigned r = (p >> 0) & 31;
	unsigned g = (p >> 5) & 31;
	unsigned b = (p >> 10) & 31;
	return (uint16_t)((b << 11) | (g << 6) | r);
}

static void blit_screen(uint16_t *dst, int dstStride, int dx, int dy, const uint16_t *src)
{
	for (int y = 0; y < 192; y++) {
		uint16_t *row = dst + (dy + y) * dstStride + dx;
		const uint16_t *s = src + y * 256;
		for (int x = 0; x < 256; x++)
			row[x] = rgb555_to_565(s[x]);
	}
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

static void draw_cursor(uint16_t *dst, int x, int y)
{
	if (x < 0 || y < 0 || x >= SCR_WIDTH || y >= SCR_HEIGHT)
		return;
	for (int i = -3; i <= 3; i++) {
		int px = x + i;
		int py = y;
		if (px >= 0 && px < SCR_WIDTH)
			dst[py * BUF_WIDTH + px] = 0xFFFF;
		px = x;
		py = y + i;
		if (py >= 0 && py < SCR_HEIGHT)
			dst[py * BUF_WIDTH + px] = 0xFFFF;
	}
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
	const char *dirs[] = {
		"ROMS",
		"ms0:/PSP/GAME/PSPNDS/ROMS",
		"host0:/ROMS",
		NULL
	};
	int count = 0;
	for (int d = 0; dirs[d] && count < maxRoms; d++) {
		DIR *dir = opendir(dirs[d]);
		if (!dir)
			continue;
		struct dirent *ent;
		while ((ent = readdir(dir)) != NULL && count < maxRoms) {
			const char *name = ent->d_name;
			size_t n = strlen(name);
			if (n > 4 && (!strcasecmp(name + n - 4, ".nds"))) {
				snprintf(roms[count].path, sizeof(roms[count].path), "%s/%s", dirs[d], name);
				snprintf(roms[count].name, sizeof(roms[count].name), "%s", name);
				count++;
			}
		}
		closedir(dir);
		if (count > 0)
			break;
	}
	return count;
}

static void present_fb(uint16_t *fb)
{
	sceKernelDcacheWritebackAll();
	sceDisplaySetFrameBuf(fb, BUF_WIDTH, PSP_DISPLAY_PIXEL_FORMAT_565, PSP_DISPLAY_SETBUF_NEXTFRAME);
	sceDisplayWaitVblankStart();
}

static int browse_roms(uint16_t *fb, RomEntry *roms, int romCount)
{
	int selected = 0;
	SceCtrlData pad, prev = {};
	while (s_running) {
		sceCtrlReadBufferPositive(&pad, 1);
		unsigned pressed = pad.Buttons & ~prev.Buttons;
		prev = pad;
		if ((pressed & PSP_CTRL_DOWN) && selected + 1 < romCount)
			selected++;
		if ((pressed & PSP_CTRL_UP) && selected > 0)
			selected--;
		if (pressed & PSP_CTRL_CROSS)
			return selected;
		if (pressed & PSP_CTRL_CIRCLE)
			return -1;

		clear_fb(fb, 0x0000);
		draw_text(fb, 16, 12, "PSPNDS  ROM browser", 0xFFFF);
		draw_text(fb, 16, 24, "UP/DOWN select   CROSS load   CIRCLE quit", 0xBDF7);
		if (romCount == 0) {
			draw_text(fb, 16, 48, "No .nds files in ROMS/", 0xF800);
		} else {
			int first = selected > 10 ? selected - 10 : 0;
			for (int i = 0; i < 16 && first + i < romCount; i++) {
				uint16_t color = (first + i == selected) ? 0x07E0 : 0xFFFF;
				draw_text(fb, 24, 48 + i * 12, roms[first + i].name, color);
			}
		}
		present_fb(fb);
	}
	return -1;
}

static uint16_t s_hudLine[512 * 8] __attribute__((aligned(16)));
static uint16_t s_cursorTex[16 * 8] __attribute__((aligned(16)));

static void hud_clear_line()
{
	vfpu_clear16(s_hudLine, 0, 512 * 8);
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

static void hud_build_cursor()
{
	vfpu_clear16(s_cursorTex, 0, 16 * 8);
	for (int i = 0; i < 7; i++) {
		s_cursorTex[3 * 16 + i] = 0xFFFF;
		s_cursorTex[i * 16 + 3] = 0xFFFF;
	}
}

static void present(const PspNdsFrame &frame, const UiState &ui, uint16_t *fb)
{
	const uint16_t *top = frame.top;
	const uint16_t *bot = frame.bottom;
	if (ui.layout == LAYOUT_SWAPPED) {
		const uint16_t *tmp = top;
		top = bot;
		bot = tmp;
	}

	char overlay[96];
	snprintf(overlay, sizeof(overlay), "FPS %d SKIP %d%s ARM9 %08X ARM7 %08X RAM %uK",
		ui.fps, s_frameskip, s_adaptiveSkip ? "A" : "", pspnds_arm9_pc(), pspnds_arm7_pc(), (unsigned)(ui.freeRam / 1024));

	if (gu_display_ready() && top && bot) {
		gu_display_begin_frame();
		if (ui.layout == LAYOUT_TOP) {
			gu_display_draw_screen(top, 112, 40);
		} else if (ui.layout == LAYOUT_BOTTOM) {
			gu_display_draw_screen(bot, 112, 40);
		} else {
			gu_display_draw_screen(top, 0, 0);
			gu_display_draw_screen(bot, 224, 80);
		}

		hud_clear_line();
		hud_draw_text(4, overlay, 0x7FFF);
		gu_display_draw_sprite5551(s_hudLine, 512, 8, 0, 260, 480, 8);

		if (ui.paused) {
			hud_clear_line();
			hud_draw_text(16, "PAUSED", 0x03FF);
			gu_display_draw_sprite5551(s_hudLine, 512, 8, 0, 16, 480, 8);
			hud_clear_line();
			hud_draw_text(16, "TRI stacked  SQR swap  CIR top  X bot", 0x7FFF);
			gu_display_draw_sprite5551(s_hudLine, 512, 8, 0, 28, 480, 8);
			hud_clear_line();
			hud_draw_text(16, "START resume  SELECT mute  L/R skip  TRI+SQR 3D", 0x7FFF);
			gu_display_draw_sprite5551(s_hudLine, 512, 8, 0, 40, 480, 8);
		}

		hud_build_cursor();
		gu_display_draw_sprite5551(s_cursorTex, 16, 8, ui.cursorX - 3, ui.cursorY - 3, 7, 7);
		gu_display_end_frame();
		fb = gu_display_framebuffer();
		sceDisplayWaitVblankStart();
		return;
	}

	clear_fb(fb, 0x0000);
	if (top && bot) {
		if (ui.layout == LAYOUT_TOP) {
			blit_screen(fb, BUF_WIDTH, 112, 40, top);
		} else if (ui.layout == LAYOUT_BOTTOM) {
			blit_screen(fb, BUF_WIDTH, 112, 40, bot);
		} else {
			blit_screen(fb, BUF_WIDTH, 0, 0, top);
			blit_screen(fb, BUF_WIDTH, 224, 80, bot);
		}
	}

	draw_text(fb, 4, 260, overlay, 0xFFFF);

	if (ui.paused) {
		draw_text(fb, 16, 16, "PAUSED", 0xFFE0);
		draw_text(fb, 16, 28, "TRI stacked  SQR swap  CIR top  X bot", 0xFFFF);
		draw_text(fb, 16, 40, "START resume  SELECT mute  L/R skip", 0xFFFF);
		draw_text(fb, 16, 52, pspnds_3d_enabled() ? "3D raster on" : "3D raster off", 0xFFFF);
	}

	draw_cursor(fb, ui.cursorX, ui.cursorY);
	sceKernelDcacheWritebackAll();
	sceDisplaySetFrameBuf(fb, BUF_WIDTH, PSP_DISPLAY_PIXEL_FORMAT_565, PSP_DISPLAY_SETBUF_NEXTFRAME);
	sceDisplayWaitVblankStart();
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

	RomEntry roms[MAX_ROMS];
	int romCount = scan_roms(roms, MAX_ROMS);
	char romPath[512] = {};
	if (argc > 1) {
		snprintf(romPath, sizeof(romPath), "%s", argv[1]);
	} else if (romCount == 1) {
		snprintf(romPath, sizeof(romPath), "%s", roms[0].path);
	} else {
		int choice = browse_roms(fb, roms, romCount);
		if (choice < 0) {
			sceKernelExitGame();
			return 0;
		}
		snprintf(romPath, sizeof(romPath), "%s", roms[choice].path);
	}

	uint32_t romSize = 0;
	if (!rom_pager_probe(romPath, &romSize)) {
		clear_fb(fb, 0);
		draw_text(fb, 16, 16, "PSPNDS: cannot open ROM", 0xF800);
		draw_text(fb, 16, 28, romPath, 0xFFFF);
		present_fb(fb);
		sceKernelSleepThread();
	}

	char saveDir[512];
	dirname_of(romPath, saveDir, sizeof(saveDir));
	size_t saveLen = strlen(saveDir);
	if (saveLen + 1 < sizeof(saveDir) && (saveLen == 0 || saveDir[saveLen - 1] != '/')) {
		saveDir[saveLen] = '/';
		saveDir[saveLen + 1] = 0;
	}

	printf("PSPNDS: init rom=%s size=%u save=%s\n", romPath, romSize, saveDir);
	if (!pspnds_init(romPath, saveDir)) {
		clear_fb(fb, 0);
		draw_text(fb, 16, 16, "PSPNDS init failed", 0xF800);
		draw_text(fb, 16, 28, pspnds_last_error(), 0xFFFF);
		present_fb(fb);
		sceKernelSleepThread();
	}

	gu_display_init();
	fb = gu_display_framebuffer();

	pspnds_set_cpu_jit(mips_jit_available());

	UiState ui = {};
	ui.layout = LAYOUT_STACKED;
	ui.cursorX = 320;
	ui.cursorY = 160;
	ui.freeRam = pspnds_free_ram();

	SceCtrlData pad, prev = {};
	u32 lastTick = sceKernelGetSystemTimeLow();
	int fpsFrames = 0;
	size_t peakUsedHint = 0;

	while (s_running) {
		sceCtrlReadBufferPositive(&pad, 1);
		unsigned pressed = pad.Buttons & ~prev.Buttons;
		prev = pad;

		if ((pressed & PSP_CTRL_HOME) ||
			((pad.Buttons & PSP_CTRL_START) && (pad.Buttons & PSP_CTRL_SELECT) &&
				((pressed & PSP_CTRL_START) || (pressed & PSP_CTRL_SELECT) || (pressed & PSP_CTRL_LTRIGGER))))
			ui.paused = !ui.paused;

		if (ui.paused) {
			if ((pressed & PSP_CTRL_TRIANGLE) && (pad.Buttons & PSP_CTRL_SQUARE))
				pspnds_set_3d_enabled(!pspnds_3d_enabled());
			else if (pressed & PSP_CTRL_TRIANGLE)
				ui.layout = LAYOUT_STACKED;
			if ((pressed & PSP_CTRL_SQUARE) && !(pad.Buttons & PSP_CTRL_TRIANGLE))
				ui.layout = LAYOUT_SWAPPED;
			if (pressed & PSP_CTRL_CIRCLE)
				ui.layout = LAYOUT_TOP;
			if (pressed & PSP_CTRL_CROSS)
				ui.layout = LAYOUT_BOTTOM;
			if (pressed & PSP_CTRL_SELECT)
				pspnds_set_audio_mute(!pspnds_audio_muted());
			if ((pressed & PSP_CTRL_LTRIGGER) && s_frameskip > 0) {
				s_frameskip--;
				s_adaptiveSkip = false;
			}
			if ((pressed & PSP_CTRL_RTRIGGER) && s_frameskip < 3) {
				s_frameskip++;
				s_adaptiveSkip = false;
			}
			if (pressed & PSP_CTRL_START)
				ui.paused = false;
		}

		PspNdsPad nds = {};
		bool stylusMode = (pad.Buttons & PSP_CTRL_SELECT) != 0 && !ui.paused;
		if (!stylusMode) {
			nds.up = pad.Buttons & PSP_CTRL_UP;
			nds.down = pad.Buttons & PSP_CTRL_DOWN;
			nds.left = pad.Buttons & PSP_CTRL_LEFT;
			nds.right = pad.Buttons & PSP_CTRL_RIGHT;
			nds.select = pad.Buttons & PSP_CTRL_SELECT;
		} else {
			ui.cursorX += ((int)pad.Lx - 128) / 24;
			ui.cursorY += ((int)pad.Ly - 128) / 24;
			if (ui.layout == LAYOUT_BOTTOM || ui.layout == LAYOUT_TOP) {
				if (ui.cursorX < 112) ui.cursorX = 112;
				if (ui.cursorX > 367) ui.cursorX = 367;
				if (ui.cursorY < 40) ui.cursorY = 40;
				if (ui.cursorY > 231) ui.cursorY = 231;
				nds.touchX = (uint16_t)(ui.cursorX - 112);
				nds.touchY = (uint16_t)(ui.cursorY - 40);
			} else {
				int originX = (ui.layout == LAYOUT_SWAPPED) ? 0 : 224;
				int originY = (ui.layout == LAYOUT_SWAPPED) ? 0 : 80;
				if (ui.layout == LAYOUT_SWAPPED) {
					if (ui.cursorX < 0) ui.cursorX = 0;
					if (ui.cursorX > 255) ui.cursorX = 255;
					if (ui.cursorY < 0) ui.cursorY = 0;
					if (ui.cursorY > 191) ui.cursorY = 191;
				} else {
					if (ui.cursorX < 224) ui.cursorX = 224;
					if (ui.cursorX > 479) ui.cursorX = 479;
					if (ui.cursorY < 80) ui.cursorY = 80;
					if (ui.cursorY > 271) ui.cursorY = 271;
				}
				nds.touchX = (uint16_t)(ui.cursorX - originX);
				nds.touchY = (uint16_t)(ui.cursorY - originY);
			}
			if (nds.touchX > 255) nds.touchX = 255;
			if (nds.touchY > 191) nds.touchY = 191;
			nds.touch = (pad.Buttons & PSP_CTRL_CROSS) != 0;
		}

		nds.start = pad.Buttons & PSP_CTRL_START;
		nds.a = pad.Buttons & PSP_CTRL_CIRCLE;
		nds.b = pad.Buttons & PSP_CTRL_CROSS;
		nds.x = pad.Buttons & PSP_CTRL_TRIANGLE;
		nds.y = pad.Buttons & PSP_CTRL_SQUARE;
		nds.l = pad.Buttons & PSP_CTRL_LTRIGGER;
		nds.r = pad.Buttons & PSP_CTRL_RTRIGGER;

		bool skip = false;
		if (!ui.paused) {
			if (ui.frames == 0)
				printf("PSPNDS: first frame\n");
			skip = ui.frames >= 30 && s_frameskip > 0 && (ui.frames % (s_frameskip + 1)) != 0;
			pspnds_set_frameskip(skip);
			pspnds_run_frame(nds);
		}

		if (!skip || ui.paused) {
			u32 presentStart = sceKernelGetSystemTimeLow();
			present(pspnds_frame(), ui, fb);
			s_presentUs += sceKernelGetSystemTimeLow() - presentStart;
		}

		ui.frames++;
		fpsFrames++;
		u32 now = sceKernelGetSystemTimeLow();
		if (now - lastTick >= 1000000) {
			ui.fps = fpsFrames;
			fpsFrames = 0;
			lastTick = now;
			ui.freeRam = pspnds_free_ram();
			if (s_adaptiveSkip && !ui.paused && ui.frames >= 30) {
				if (ui.fps < 25 && s_frameskip < 3)
					s_frameskip++;
				else if (ui.fps > 45 && s_frameskip > 1)
					s_frameskip--;
			}
			unsigned cpuUs = 0, spuUs = 0, gpu2dUs = 0, gpu3dUs = 0, jitCompiled = 0, jitInterpreted = 0, profFrames = 0;
			pspnds_profile_snapshot_ex(&cpuUs, &spuUs, &gpu2dUs, &gpu3dUs, &jitCompiled, &jitInterpreted, &profFrames);
			FILE *prof = fopen("pspnds-profile.txt", "w");
			if (prof) {
				fprintf(prof, "rom=%s fps=%d skip=%d adaptive=%d frames=%u cpu_us=%u gpu2d_us=%u gpu3d_us=%u spu_us=%u present_us=%u jit_compiled=%u jit_interpreted=%u 3d=%d bios=%s free=%u\n",
					romPath, ui.fps, s_frameskip, s_adaptiveSkip ? 1 : 0, profFrames,
					cpuUs, gpu2dUs, gpu3dUs, spuUs, s_presentUs, jitCompiled, jitInterpreted,
					pspnds_3d_enabled() ? 1 : 0,
					pspnds_bios_mode_name(), (unsigned)pspnds_free_ram());
				fclose(prof);
			}
			s_presentUs = 0;
		}

		size_t freeRam = ui.freeRam;
		if (peakUsedHint == 0 || freeRam < peakUsedHint)
			peakUsedHint = freeRam;

		if (!ui.dumped && ui.frames >= 30) {
			pspnds_dump_frames("frame_top.ppm", "frame_bot.ppm");
			FILE *log = fopen("pspnds-baseline.txt", "w");
			if (log) {
				fprintf(log, "rom=%s size=%u frames=%d fps=%d free=%u minfree=%u cache=%u hits=%u misses=%u cpu=%s jit=%s audio=%s arm9=%08x arm7=%08x\n",
					romPath, romSize, ui.frames, ui.fps,
					(unsigned)pspnds_probe_free_ram(), (unsigned)peakUsedHint,
					(unsigned)rom_pager_cached_bytes(),
					rom_pager_hits(), rom_pager_misses(),
					pspnds_cpu_mode_name(), mips_jit_status(),
					pspnds_audio_muted() ? "muted" : pspnds_audio_backend_name(),
					pspnds_arm9_pc(), pspnds_arm7_pc());
				fclose(log);
			}
			ui.dumped = true;
		}

		if (ui.frames == 90) {
			FILE *log = fopen("pspnds-perf.txt", "w");
			if (log) {
				fprintf(log, "rom=%s frames=%d fps=%d skip=%d adaptive=%d audio=%s cpu=%s 3d=%d bios=%s free=%u cache=%u\n",
					romPath, ui.frames, ui.fps, s_frameskip, s_adaptiveSkip ? 1 : 0,
					pspnds_audio_muted() ? "muted" : pspnds_audio_backend_name(),
					pspnds_cpu_mode_name(), pspnds_3d_enabled() ? 1 : 0,
					pspnds_bios_mode_name(), (unsigned)pspnds_probe_free_ram(),
					(unsigned)rom_pager_cached_bytes());
				fclose(log);
			}
		}
	}

	pspnds_shutdown();
	mips_jit_shutdown();
	gu_display_shutdown();
	sceKernelExitGame();
	return 0;
}
