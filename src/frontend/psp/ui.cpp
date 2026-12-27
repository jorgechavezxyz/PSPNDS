#include "ui.h"

#include "vfpu_ops.h"

#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <psprtc.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272

static uint16_t *s_fb = 0;
static uint16_t s_canvas[BUF_WIDTH * SCR_HEIGHT] __attribute__((aligned(16)));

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

struct Theme {
	uint16_t bg;
	uint16_t bg2;
	uint16_t paper;
	uint16_t ink;
	uint16_t dim;
	uint16_t accent;
	uint16_t sel;
	uint16_t line;
	uint16_t good;
};

static uint16_t rgb565(unsigned r, unsigned g, unsigned b)
{
	return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static Theme theme_of(int light)
{
	Theme t;
	if (light) {
		t.bg = rgb565(239, 230, 214);
		t.bg2 = rgb565(226, 214, 194);
		t.paper = rgb565(247, 241, 230);
		t.ink = rgb565(42, 36, 28);
		t.dim = rgb565(122, 108, 90);
		t.accent = rgb565(168, 62, 42);
		t.sel = rgb565(232, 214, 186);
		t.line = rgb565(196, 178, 150);
		t.good = rgb565(46, 110, 72);
	} else {
		t.bg = rgb565(28, 24, 20);
		t.bg2 = rgb565(38, 32, 26);
		t.paper = rgb565(230, 215, 190);
		t.ink = rgb565(236, 226, 208);
		t.dim = rgb565(154, 138, 116);
		t.accent = rgb565(196, 86, 58);
		t.sel = rgb565(62, 50, 38);
		t.line = rgb565(78, 66, 52);
		t.good = rgb565(126, 176, 122);
	}
	return t;
}

static uint16_t *canvas()
{
	return s_canvas;
}

static void put_px(int x, int y, uint16_t color)
{
	if (x >= 0 && x < SCR_WIDTH && y >= 0 && y < SCR_HEIGHT)
		s_canvas[y * BUF_WIDTH + x] = color;
}

static void fill_rect(int x, int y, int w, int h, uint16_t color)
{
	if (w <= 0 || h <= 0)
		return;
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > SCR_WIDTH) w = SCR_WIDTH - x;
	if (y + h > SCR_HEIGHT) h = SCR_HEIGHT - y;
	for (int row = 0; row < h; row++) {
		uint16_t *dst = s_canvas + (y + row) * BUF_WIDTH + x;
		for (int col = 0; col < w; col++)
			dst[col] = color;
	}
}

static void hline(int x, int y, int w, uint16_t color)
{
	fill_rect(x, y, w, 1, color);
}

static uint16_t dim_px(uint16_t p, unsigned keep)
{
	unsigned r = (p >> 11) & 31;
	unsigned g = (p >> 5) & 63;
	unsigned b = p & 31;
	r = (r * keep) / 255;
	g = (g * keep) / 255;
	b = (b * keep) / 255;
	return (uint16_t)((r << 11) | (g << 5) | b);
}

static void scrim(unsigned keep)
{
	for (int y = 0; y < SCR_HEIGHT; y++) {
		uint16_t *row = s_canvas + y * BUF_WIDTH;
		for (int x = 0; x < SCR_WIDTH; x++)
			row[x] = dim_px(row[x], keep);
	}
}

static void draw_char(int x, int y, char ch, uint16_t color, int scale)
{
	if (ch < 32 || ch > 127)
		ch = '?';
	const uint8_t *glyph = kFont[ch - 32];
	for (int col = 0; col < 5; col++) {
		uint8_t bits = glyph[col];
		for (int row = 0; row < 7; row++) {
			if (bits & (1 << row)) {
				for (int sy = 0; sy < scale; sy++)
					for (int sx = 0; sx < scale; sx++)
						put_px(x + col * scale + sx, y + row * scale + sy, color);
			}
		}
	}
}

static void draw_text(int x, int y, const char *text, uint16_t color, int scale = 1)
{
	if (!text)
		return;
	for (int i = 0; text[i]; i++)
		draw_char(x + i * 6 * scale, y, text[i], color, scale);
}

static int text_width(const char *text, int scale = 1)
{
	return text ? (int)strlen(text) * 6 * scale : 0;
}

static void draw_text_clip(int x, int y, int maxW, const char *text, uint16_t color, int scale = 1)
{
	if (!text)
		return;
	int maxChars = maxW / (6 * scale);
	if (maxChars <= 0)
		return;
	char buf[96];
	snprintf(buf, sizeof(buf), "%s", text);
	if ((int)strlen(buf) > maxChars) {
		if (maxChars > 3) {
			buf[maxChars - 3] = '.';
			buf[maxChars - 2] = '.';
			buf[maxChars - 1] = '.';
		}
		buf[maxChars] = 0;
	}
	draw_text(x, y, buf, color, scale);
}

static void draw_icon(const RomEntry &rom, int x, int y, int scale, const Theme &th)
{
	int size = 32 * scale;
	fill_rect(x - 2, y - 2, size + 4, size + 4, th.line);
	fill_rect(x, y, size, size, th.bg2);
	if (!rom.hasIcon) {
		draw_text(x + 4, y + size / 2 - 4, rom.gameCode[0] ? rom.gameCode : "NDS", th.dim);
		return;
	}
	for (int iy = 0; iy < 32; iy++) {
		for (int ix = 0; ix < 32; ix++) {
			uint16_t p = rom.icon[iy * 32 + ix];
			if (!p)
				continue;
			for (int sy = 0; sy < scale; sy++)
				for (int sx = 0; sx < scale; sx++)
					put_px(x + ix * scale + sx, y + iy * scale + sy, p);
		}
	}
}

static void format_size(uint32_t size, char *out, size_t outSize)
{
	if (size >= 1024 * 1024)
		snprintf(out, outSize, "%u MB", (unsigned)((size + 512 * 1024) / (1024 * 1024)));
	else
		snprintf(out, outSize, "%u KB", (unsigned)((size + 1023) / 1024));
}

static void clock_text(char *out, size_t outSize)
{
	ScePspDateTime t;
	if (sceRtcGetCurrentClockLocalTime(&t) < 0) {
		snprintf(out, outSize, "--:--");
		return;
	}
	snprintf(out, outSize, "%02d:%02d", t.hour, t.minute);
}

static void draw_header(const Theme &th, const char *section)
{
	fill_rect(0, 0, SCR_WIDTH, 28, th.bg2);
	hline(0, 28, SCR_WIDTH, th.line);
	draw_text(12, 10, "PSPNDS", th.accent, 1);
	draw_text(60, 10, section, th.ink, 1);
	char clock[16];
	clock_text(clock, sizeof(clock));
	draw_text(SCR_WIDTH - 12 - text_width(clock), 10, clock, th.dim, 1);
	fill_rect(SCR_WIDTH - 78, 8, 22, 12, th.accent);
	draw_text(SCR_WIDTH - 75, 10, "DS", th.paper, 1);
}

static void draw_footer(const Theme &th, const char *text)
{
	fill_rect(0, 248, SCR_WIDTH, 24, th.bg2);
	hline(0, 248, SCR_WIDTH, th.line);
	draw_text(12, 256, text, th.dim, 1);
}

static void blit_canvas_to_fb()
{
	if (!s_fb)
		s_fb = s_canvas;
	if (s_fb != s_canvas) {
		for (int y = 0; y < SCR_HEIGHT; y++)
			memcpy(s_fb + y * BUF_WIDTH, s_canvas + y * BUF_WIDTH, SCR_WIDTH * sizeof(uint16_t));
	}
}

void ui_set_framebuffer(uint16_t *fb)
{
	s_fb = fb ? fb : s_canvas;
}

void ui_present()
{
	blit_canvas_to_fb();
	sceKernelDcacheWritebackAll();
	sceDisplaySetFrameBuf(s_fb, BUF_WIDTH, PSP_DISPLAY_PIXEL_FORMAT_565, PSP_DISPLAY_SETBUF_NEXTFRAME);
	sceDisplayWaitVblankStart();
}

void ui_config_defaults(UiConfig *cfg)
{
	cfg->theme = 0;
	cfg->shell = 0;
	cfg->layout = UI_LAYOUT_STACKED;
	cfg->frameskip = 1;
	cfg->adaptive = 1;
	cfg->hud = 1;
	cfg->mute = 0;
	cfg->enable3d = 1;
}

static const char *config_paths[] = {
	"pspnds.ini",
	"ms0:/PSP/GAME/PSPNDS/pspnds.ini",
	"ef0:/PSP/GAME/PSPNDS/pspnds.ini",
	NULL
};

void ui_config_load(UiConfig *cfg)
{
	ui_config_defaults(cfg);
	FILE *f = 0;
	for (int i = 0; config_paths[i] && !f; i++)
		f = fopen(config_paths[i], "r");
	if (!f)
		return;
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		char key[32], val[64];
		if (sscanf(line, "%31[^=]=%63s", key, val) != 2)
			continue;
		int n = atoi(val);
		if (!strcmp(key, "theme")) cfg->theme = n ? 1 : 0;
		else if (!strcmp(key, "shell")) cfg->shell = n ? 1 : 0;
		else if (!strcmp(key, "layout")) cfg->layout = (n < 0 || n > 3) ? 0 : n;
		else if (!strcmp(key, "frameskip")) cfg->frameskip = (n < 0) ? 0 : (n > 3 ? 3 : n);
		else if (!strcmp(key, "adaptive")) cfg->adaptive = n ? 1 : 0;
		else if (!strcmp(key, "hud")) cfg->hud = n ? 1 : 0;
		else if (!strcmp(key, "mute")) cfg->mute = n ? 1 : 0;
		else if (!strcmp(key, "3d")) cfg->enable3d = n ? 1 : 0;
	}
	fclose(f);
}

void ui_config_save(const UiConfig *cfg)
{
	FILE *f = fopen("pspnds.ini", "w");
	if (!f)
		f = fopen("ms0:/PSP/GAME/PSPNDS/pspnds.ini", "w");
	if (!f)
		return;
	fprintf(f, "theme=%d\nshell=%d\nlayout=%d\nframeskip=%d\nadaptive=%d\nhud=%d\nmute=%d\n3d=%d\n",
		cfg->theme, cfg->shell, cfg->layout, cfg->frameskip, cfg->adaptive, cfg->hud, cfg->mute, cfg->enable3d);
	fclose(f);
}

static void favourites_path(char *out, size_t outSize)
{
	snprintf(out, outSize, "pspnds-favourites.txt");
}

static void load_favourites(RomEntry *roms, int romCount)
{
	FILE *f = fopen("pspnds-favourites.txt", "r");
	if (!f)
		f = fopen("ms0:/PSP/GAME/PSPNDS/pspnds-favourites.txt", "r");
	if (!f)
		return;
	char line[160];
	while (fgets(line, sizeof(line), f)) {
		size_t n = strlen(line);
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = 0;
		for (int i = 0; i < romCount; i++) {
			if (!strcasecmp(roms[i].name, line))
				roms[i].favourite = true;
		}
	}
	fclose(f);
}

static void save_favourites(RomEntry *roms, int romCount)
{
	char path[64];
	favourites_path(path, sizeof(path));
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	for (int i = 0; i < romCount; i++) {
		if (roms[i].favourite)
			fprintf(f, "%s\n", roms[i].name);
	}
	fclose(f);
}

static int visible_count(RomEntry *roms, int romCount, bool favOnly)
{
	int n = 0;
	for (int i = 0; i < romCount; i++) {
		if (!favOnly || roms[i].favourite)
			n++;
	}
	return n;
}

static int visible_index(RomEntry *roms, int romCount, bool favOnly, int vis)
{
	int n = 0;
	for (int i = 0; i < romCount; i++) {
		if (favOnly && !roms[i].favourite)
			continue;
		if (n == vis)
			return i;
		n++;
	}
	return -1;
}

static void paper_bg(const Theme &th)
{
	vfpu_clear16(s_canvas, th.bg, BUF_WIDTH * SCR_HEIGHT);
	for (int y = 32; y < 248; y += 8)
		hline(0, y, SCR_WIDTH, th.bg2);
}

static void draw_marquee(RomEntry *roms, int romCount, int selected, bool favOnly, const Theme &th)
{
	paper_bg(th);
	draw_header(th, favOnly ? "FAVOURITES" : "LIBRARY");
	int visN = visible_count(roms, romCount, favOnly);
	if (visN <= 0) {
		draw_text(24, 80, romCount ? "No favourites yet. SQUARE stars a game." : "No .nds files in ROMS/", th.ink);
		draw_footer(th, "CIRCLE quit    START settings");
		return;
	}
	int idx = visible_index(roms, romCount, favOnly, selected);
	RomEntry &rom = roms[idx];
	fill_rect(16, 44, 448, 188, th.paper);
	fill_rect(16, 44, 6, 188, th.accent);
	draw_icon(rom, 40, 68, 3, th);
	draw_text_clip(152, 68, 290, rom.title, th.bg, 2);
	draw_text_clip(152, 92, 290, rom.name, th.dim, 1);
	char meta[96];
	char sizeText[24];
	format_size(rom.size, sizeText, sizeof(sizeText));
	snprintf(meta, sizeof(meta), "%s   %s   %s", rom.gameCode[0] ? rom.gameCode : "HOME", sizeText,
		rom.hasSave ? "SAVE" : "NO SAVE");
	draw_text(152, 110, meta, th.bg, 1);
	if (rom.favourite)
		draw_text(152, 128, "FAVOURITE", th.accent, 1);

	int first = selected > 2 ? selected - 2 : 0;
	for (int i = 0; i < 5 && first + i < visN; i++) {
		int row = visible_index(roms, romCount, favOnly, first + i);
		int y = 156 + i * 14;
		uint16_t color = (first + i == selected) ? th.accent : th.dim;
		if (first + i == selected)
			fill_rect(148, y - 2, 300, 13, th.sel);
		draw_text_clip(156, y, 280, roms[row].title, first + i == selected ? th.bg : th.dim, 1);
	}

	char foot[96];
	snprintf(foot, sizeof(foot), "%d / %d    CROSS play   TRIANGLE shelf   SQUARE star", selected + 1, visN);
	draw_footer(th, foot);
}

static void draw_shelf(RomEntry *roms, int romCount, int selected, bool favOnly, const Theme &th)
{
	paper_bg(th);
	draw_header(th, favOnly ? "FAVOURITES" : "SHELF");
	int visN = visible_count(roms, romCount, favOnly);
	if (visN <= 0) {
		draw_text(24, 80, romCount ? "No favourites yet. SQUARE stars a game." : "No .nds files in ROMS/", th.ink);
		draw_footer(th, "CIRCLE quit    START settings");
		return;
	}
	const int cols = 4;
	const int rows = 2;
	int pageSize = cols * rows;
	int page = selected / pageSize;
	int first = page * pageSize;
	for (int i = 0; i < pageSize && first + i < visN; i++) {
		int idx = visible_index(roms, romCount, favOnly, first + i);
		int col = i % cols;
		int row = i / cols;
		int x = 28 + col * 112;
		int y = 48 + row * 96;
		bool sel = (first + i == selected);
		fill_rect(x - 6, y - 6, 100, 90, sel ? th.sel : th.paper);
		if (sel)
			fill_rect(x - 6, y - 6, 4, 90, th.accent);
		draw_icon(roms[idx], x + 16, y, 2, th);
		draw_text_clip(x - 2, y + 68, 92, roms[idx].title, sel ? th.ink : th.dim, 1);
		if (roms[idx].favourite)
			draw_text(x + 78, y, "*", th.accent, 1);
	}
	char foot[96];
	snprintf(foot, sizeof(foot), "%d / %d    CROSS play   TRIANGLE marquee   L/R page", selected + 1, visN);
	draw_footer(th, foot);
}

enum SettingsPage { SET_ROOT, SET_DISPLAY, SET_INTERFACE, SET_ABOUT };

static void draw_settings(const Theme &th, const UiConfig &cfg, SettingsPage page, int sel, const char *overTitle)
{
	if (overTitle)
		scrim(90);
	else
		paper_bg(th);
	draw_header(th, "SETTINGS");
	if (overTitle)
		draw_text_clip(12, 36, 450, overTitle, th.dim, 1);

	const char *root[] = { "Display", "Interface", "About", "Back" };
	const char *display[] = { "Layout", "3D rasterizer", "Frameskip", "Adaptive skip", "HUD", "Back" };
	const char *iface[] = { "Theme", "Browser", "Back" };
	const char **rows = root;
	int count = 4;
	if (page == SET_DISPLAY) { rows = display; count = 6; }
	if (page == SET_INTERFACE) { rows = iface; count = 3; }
	if (page == SET_ABOUT) { rows = 0; count = 0; }

	if (page == SET_ABOUT) {
		draw_text(20, 52, "Accuracy-first Nintendo DS on PSP", th.ink);
		draw_text(20, 70, "Interpreter is the oracle. Dynarec blocks stay size 1.", th.dim);
		draw_text(20, 86, "Advanced timing stays on. ROMs stream from the pager.", th.dim);
		draw_text(20, 102, "PPSSPP is the daily test bed.", th.dim);
		draw_text(20, 126, "CROSS / CIRCLE  back", th.accent);
		draw_footer(th, "CIRCLE back");
		return;
	}

	for (int i = 0; i < count; i++) {
		int y = 56 + i * 24;
		if (i == sel) {
			fill_rect(0, y - 6, 300, 22, th.sel);
			fill_rect(0, y - 6, 4, 22, th.accent);
		}
		draw_text(20, y, rows[i], i == sel ? th.ink : th.dim, 1);
		char value[32] = "";
		if (page == SET_DISPLAY) {
			if (i == 0) {
				const char *names[] = { "Stacked", "Swapped", "Top", "Bottom" };
				snprintf(value, sizeof(value), "%s", names[cfg.layout]);
			} else if (i == 1) snprintf(value, sizeof(value), "%s", cfg.enable3d ? "On" : "Off");
			else if (i == 2) snprintf(value, sizeof(value), "%d", cfg.frameskip);
			else if (i == 3) snprintf(value, sizeof(value), "%s", cfg.adaptive ? "On" : "Off");
			else if (i == 4) snprintf(value, sizeof(value), "%s", cfg.hud ? "On" : "Off");
		} else if (page == SET_INTERFACE) {
			if (i == 0) snprintf(value, sizeof(value), "%s", cfg.theme ? "Light" : "Dark");
			if (i == 1) snprintf(value, sizeof(value), "%s", cfg.shell ? "Shelf" : "Marquee");
		}
		if (value[0])
			draw_text(320, y, value, th.accent, 1);
	}
	draw_footer(th, "UP/DOWN move   CROSS change   CIRCLE back");
}

static int run_settings(UiConfig *cfg, const char *overTitle)
{
	SettingsPage page = SET_ROOT;
	int sel = 0;
	SceCtrlData pad, prev = {};
	sceCtrlReadBufferPositive(&prev, 1);
	while (1) {
		sceCtrlReadBufferPositive(&pad, 1);
		unsigned pressed = pad.Buttons & ~prev.Buttons;
		prev = pad;
		Theme th = theme_of(cfg->theme);
		int count = page == SET_ROOT ? 4 : page == SET_DISPLAY ? 6 : page == SET_INTERFACE ? 3 : 1;
		if (pressed & PSP_CTRL_UP) sel = (sel + count - 1) % count;
		if (pressed & PSP_CTRL_DOWN) sel = (sel + 1) % count;
		if (pressed & PSP_CTRL_CIRCLE) {
			if (page == SET_ROOT)
				return 0;
			page = SET_ROOT;
			sel = 0;
		}
		if (pressed & (PSP_CTRL_CROSS | PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) {
			int dir = (pressed & PSP_CTRL_LEFT) ? -1 : 1;
			if (page == SET_ROOT) {
				if (sel == 0) { page = SET_DISPLAY; sel = 0; }
				else if (sel == 1) { page = SET_INTERFACE; sel = 0; }
				else if (sel == 2) { page = SET_ABOUT; sel = 0; }
				else return 0;
			} else if (page == SET_ABOUT) {
				page = SET_ROOT;
				sel = 2;
			} else if (page == SET_DISPLAY) {
				if (sel == 0) cfg->layout = (cfg->layout + dir + 4) % 4;
				else if (sel == 1) cfg->enable3d = !cfg->enable3d;
				else if (sel == 2) cfg->frameskip = (cfg->frameskip + dir + 4) % 4;
				else if (sel == 3) cfg->adaptive = !cfg->adaptive;
				else if (sel == 4) cfg->hud = !cfg->hud;
				else { page = SET_ROOT; sel = 0; }
			} else if (page == SET_INTERFACE) {
				if (sel == 0) cfg->theme = !cfg->theme;
				else if (sel == 1) cfg->shell = !cfg->shell;
				else { page = SET_ROOT; sel = 1; }
			}
		}
		draw_settings(th, *cfg, page, sel, overTitle);
		ui_present();
	}
}

int ui_run_browser(RomEntry *roms, int romCount, UiConfig *cfg)
{
	load_favourites(roms, romCount);
	int selected = 0;
	bool favOnly = false;
	int settle = 12;
	SceCtrlData pad, prev = {};
	sceCtrlReadBufferPositive(&prev, 1);
	while (1) {
		sceCtrlReadBufferPositive(&pad, 1);
		unsigned pressed = pad.Buttons & ~prev.Buttons;
		prev = pad;
		if (settle > 0) {
			settle--;
			pressed = 0;
		}
		int visN = visible_count(roms, romCount, favOnly);
		if (visN > 0) {
			if (selected >= visN)
				selected = visN - 1;
			if (pressed & PSP_CTRL_DOWN) selected = (selected + 1) % visN;
			if (pressed & PSP_CTRL_UP) selected = (selected + visN - 1) % visN;
			if (cfg->shell) {
				if (pressed & PSP_CTRL_RIGHT) selected = (selected + 1) % visN;
				if (pressed & PSP_CTRL_LEFT) selected = (selected + visN - 1) % visN;
				if (pressed & PSP_CTRL_RTRIGGER) selected = selected + 8 < visN ? selected + 8 : visN - 1;
				if (pressed & PSP_CTRL_LTRIGGER) selected = selected >= 8 ? selected - 8 : 0;
			} else {
				if (pressed & PSP_CTRL_RTRIGGER) selected = selected + 5 < visN ? selected + 5 : visN - 1;
				if (pressed & PSP_CTRL_LTRIGGER) selected = selected >= 5 ? selected - 5 : 0;
			}
			if (pressed & PSP_CTRL_SQUARE) {
				int idx = visible_index(roms, romCount, favOnly, selected);
				if (idx >= 0) {
					roms[idx].favourite = !roms[idx].favourite;
					save_favourites(roms, romCount);
				}
			}
			if (pressed & PSP_CTRL_CROSS) {
				int idx = visible_index(roms, romCount, favOnly, selected);
				ui_config_save(cfg);
				return idx;
			}
		}
		if (pressed & PSP_CTRL_TRIANGLE)
			cfg->shell = !cfg->shell;
		if (pressed & PSP_CTRL_SELECT) {
			favOnly = !favOnly;
			selected = 0;
		}
		if (pressed & PSP_CTRL_START) {
			run_settings(cfg, 0);
			ui_config_save(cfg);
		}
		if (pressed & PSP_CTRL_CIRCLE)
			return -1;

		Theme th = theme_of(cfg->theme);
		if (cfg->shell)
			draw_shelf(roms, romCount, selected, favOnly, th);
		else
			draw_marquee(roms, romCount, selected, favOnly, th);
		ui_present();
	}
}

void ui_draw_loading(const RomEntry *rom, const char *stage)
{
	UiConfig cfg;
	ui_config_load(&cfg);
	Theme th = theme_of(cfg.theme);
	paper_bg(th);
	draw_header(th, "LOADING");
	if (rom) {
		draw_icon(*rom, 24, 56, 3, th);
		draw_text_clip(140, 64, 310, rom->title, th.ink, 2);
		draw_text_clip(140, 90, 310, rom->name, th.dim, 1);
	}
	draw_text(24, 168, stage ? stage : "Starting", th.ink, 1);
	fill_rect(24, 188, 432, 6, th.line);
	fill_rect(24, 188, 280, 6, th.accent);
	draw_footer(th, "Accuracy-first core. Please wait.");
	ui_present();
}

void ui_draw_message(const char *title, const char *detail)
{
	UiConfig cfg;
	ui_config_load(&cfg);
	Theme th = theme_of(cfg.theme);
	paper_bg(th);
	draw_header(th, "PSPNDS");
	draw_text(24, 80, title ? title : "Error", th.accent, 1);
	draw_text_clip(24, 100, 430, detail ? detail : "", th.ink, 1);
	draw_footer(th, "HOME exits");
	ui_present();
}

static uint16_t rgb555_to_565(uint16_t p)
{
	unsigned r = (p >> 0) & 31;
	unsigned g = (p >> 5) & 31;
	unsigned b = (p >> 10) & 31;
	return (uint16_t)((b << 11) | (g << 6) | r);
}

static void blit_screen(int dx, int dy, const uint16_t *src)
{
	if (!src)
		return;
	for (int y = 0; y < 192; y++) {
		uint16_t *row = s_canvas + (dy + y) * BUF_WIDTH + dx;
		const uint16_t *s = src + y * 256;
		for (int x = 0; x < 256; x++)
			row[x] = rgb555_to_565(s[x]);
	}
}

static void draw_game_frame(const PspNdsFrame &frame, int layout)
{
	vfpu_clear16(s_canvas, 0, BUF_WIDTH * SCR_HEIGHT);
	const uint16_t *top = frame.top;
	const uint16_t *bot = frame.bottom;
	if (layout == UI_LAYOUT_SWAPPED) {
		const uint16_t *tmp = top;
		top = bot;
		bot = tmp;
	}
	if (layout == UI_LAYOUT_TOP)
		blit_screen(112, 40, top);
	else if (layout == UI_LAYOUT_BOTTOM)
		blit_screen(112, 40, bot);
	else {
		blit_screen(0, 0, top);
		blit_screen(224, 80, bot);
	}
}

void ui_draw_play_overlay(const UiPlayState &play, const char *overlay)
{
	if (play.hud && overlay)
		draw_text(4, 260, overlay, rgb565(220, 220, 220), 1);
	int x = play.cursorX;
	int y = play.cursorY;
	for (int i = -3; i <= 3; i++) {
		put_px(x + i, y, 0xFFFF);
		put_px(x, y + i, 0xFFFF);
	}
}

static void draw_pause_menu(const Theme &th, const char *gameTitle, int sel, const UiConfig &cfg, int page)
{
	scrim(88);
	fill_rect(0, 0, SCR_WIDTH, 36, th.bg);
	draw_text(16, 8, "PSPNDS", th.accent, 1);
	draw_text(64, 8, page ? "DISPLAY" : "PAUSED", th.ink, 1);
	draw_text_clip(16, 22, 360, gameTitle ? gameTitle : "", th.dim, 1);

	if (page == 0) {
		const char *rows[] = { "Resume", "Display", "Mute", "Quit to library", "Exit" };
		for (int i = 0; i < 5; i++) {
			int y = 88 + i * 22;
			if (i == sel) {
				fill_rect(0, y - 4, 280, 22, th.sel);
				fill_rect(0, y - 4, 4, 22, th.accent);
			}
			draw_text(18, y, rows[i], i == sel ? th.ink : th.dim, 1);
			if (i == 2)
				draw_text(200, y, cfg.mute ? "On" : "Off", th.accent, 1);
		}
	} else {
		const char *rows[] = { "Layout", "3D rasterizer", "Frameskip", "HUD", "Back" };
		const char *layouts[] = { "Stacked", "Swapped", "Top", "Bottom" };
		for (int i = 0; i < 5; i++) {
			int y = 88 + i * 22;
			if (i == sel) {
				fill_rect(0, y - 4, 300, 22, th.sel);
				fill_rect(0, y - 4, 4, 22, th.accent);
			}
			draw_text(18, y, rows[i], i == sel ? th.ink : th.dim, 1);
			char value[24] = "";
			if (i == 0) snprintf(value, sizeof(value), "%s", layouts[cfg.layout]);
			if (i == 1) snprintf(value, sizeof(value), "%s", cfg.enable3d ? "On" : "Off");
			if (i == 2) snprintf(value, sizeof(value), "%d", cfg.frameskip);
			if (i == 3) snprintf(value, sizeof(value), "%s", cfg.hud ? "On" : "Off");
			if (value[0])
				draw_text(220, y, value, th.accent, 1);
		}
	}
	fill_rect(0, 248, SCR_WIDTH, 24, th.bg);
	draw_text(12, 256, "CROSS select   CIRCLE resume   START+SELECT hold opens this menu", th.dim, 1);
}

int ui_run_pause(const PspNdsFrame &frame, UiPlayState *play, UiConfig *cfg, const char *gameTitle)
{
	int sel = 0;
	int page = 0;
	bool chordArmed = false;
	SceCtrlData pad, prev = {};
	sceCtrlReadBufferPositive(&prev, 1);
	while (1) {
		sceCtrlReadBufferPositive(&pad, 1);
		unsigned pressed = pad.Buttons & ~prev.Buttons;
		prev = pad;
		int count = 5;
		if (pressed & PSP_CTRL_UP) sel = (sel + count - 1) % count;
		if (pressed & PSP_CTRL_DOWN) sel = (sel + 1) % count;
		if (!(pad.Buttons & PSP_CTRL_START) && !(pad.Buttons & PSP_CTRL_SELECT))
			chordArmed = true;
		if (pressed & PSP_CTRL_CIRCLE) {
			if (page == 1) {
				page = 0;
				sel = 1;
			} else {
				return UI_PAUSE_RESUME;
			}
		}
		if ((pressed & PSP_CTRL_HOME) ||
			(chordArmed && (pad.Buttons & PSP_CTRL_START) && (pad.Buttons & PSP_CTRL_SELECT) &&
				((pressed & PSP_CTRL_START) || (pressed & PSP_CTRL_SELECT))))
			return UI_PAUSE_RESUME;

		if (pressed & (PSP_CTRL_CROSS | PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) {
			int dir = (pressed & PSP_CTRL_LEFT) ? -1 : 1;
			if (page == 0) {
				if (sel == 0) return UI_PAUSE_RESUME;
				if (sel == 1) { page = 1; sel = 0; }
				if (sel == 2) cfg->mute = !cfg->mute;
				if (sel == 3) return UI_PAUSE_QUIT_LIST;
				if (sel == 4) return UI_PAUSE_EXIT;
			} else {
				if (sel == 0) cfg->layout = (cfg->layout + dir + 4) % 4;
				else if (sel == 1) cfg->enable3d = !cfg->enable3d;
				else if (sel == 2) {
					cfg->frameskip = (cfg->frameskip + dir + 4) % 4;
					cfg->adaptive = 0;
				} else if (sel == 3) cfg->hud = !cfg->hud;
				else { page = 0; sel = 1; }
			}
		}

		play->layout = cfg->layout;
		play->frameskip = cfg->frameskip;
		play->adaptive = cfg->adaptive;
		play->hud = cfg->hud;
		draw_game_frame(frame, play->layout);
		draw_pause_menu(theme_of(cfg->theme), gameTitle, sel, *cfg, page);
		ui_present();
	}
}
