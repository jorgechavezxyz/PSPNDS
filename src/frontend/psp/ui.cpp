#include "ui.h"
#include "ui_font.h"
#include "vfpu_ops.h"

#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272

static uint16_t *s_fb = 0;
static uint16_t s_canvas[BUF_WIDTH * SCR_HEIGHT] __attribute__((aligned(16)));
static uint16_t s_backdrop[BUF_WIDTH * SCR_HEIGHT] __attribute__((aligned(16)));
static uint16_t s_ambient[BUF_WIDTH * SCR_HEIGHT] __attribute__((aligned(16)));
static int s_ambientKey = -1;
static int s_ambientLight = -1;

static const char *const k2dNames[] = { "Software", "PSP GPU" };
static const char *const k3dNames[] = { "Off", "Software", "PSP GPU" };

enum FontId { FONT_UI = 0, FONT_HD, FONT_TITLE };

enum PromptBtn {
	PB_NONE = 0,
	PB_CROSS,
	PB_CIRCLE,
	PB_SQUARE,
	PB_TRIANGLE,
	PB_START,
	PB_SELECT,
	PB_L,
	PB_R,
	PB_LR,
	PB_DPAD,
	PB_HOME
};

struct Prompt {
	PromptBtn btn;
	const char *label;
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
	uint16_t badge;
	uint16_t badgeInk;
	int light;
};

static uint16_t rgb565(unsigned r, unsigned g, unsigned b)
{
	// PPSSPP's 565 framebuffer treats the high bits as blue.
	return (uint16_t)(((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3));
}

static uint16_t mix565(uint16_t a, uint16_t b, unsigned t)
{
	unsigned ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
	unsigned br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
	unsigned r = (ar * (255 - t) + br * t) / 255;
	unsigned g = (ag * (255 - t) + bg * t) / 255;
	unsigned bl = (ab * (255 - t) + bb * t) / 255;
	return (uint16_t)((r << 11) | (g << 5) | bl);
}

static Theme theme_of(int light)
{
	Theme t;
	t.light = light ? 1 : 0;
	if (light) {
		t.bg = rgb565(244, 242, 238);
		t.bg2 = rgb565(228, 226, 220);
		t.paper = rgb565(252, 250, 246);
		t.ink = rgb565(22, 22, 24);
		t.dim = rgb565(118, 116, 112);
		t.accent = rgb565(36, 92, 168);
		t.sel = rgb565(214, 224, 236);
		t.line = rgb565(196, 192, 184);
		t.good = rgb565(36, 122, 78);
		t.badge = rgb565(36, 92, 168);
		t.badgeInk = rgb565(248, 248, 246);
	} else {
		t.bg = rgb565(8, 8, 10);
		t.bg2 = rgb565(18, 18, 22);
		t.paper = rgb565(24, 24, 28);
		t.ink = rgb565(236, 236, 238);
		t.dim = rgb565(132, 132, 140);
		t.accent = rgb565(92, 164, 232);
		t.sel = rgb565(28, 36, 48);
		t.line = rgb565(42, 42, 48);
		t.good = rgb565(110, 186, 138);
		t.badge = rgb565(92, 164, 232);
		t.badgeInk = rgb565(8, 8, 10);
	}
	return t;
}

static void put_px(int x, int y, uint16_t color)
{
	if (x >= 0 && x < SCR_WIDTH && y >= 0 && y < SCR_HEIGHT)
		s_canvas[y * BUF_WIDTH + x] = color;
}

static void blend_px(int x, int y, uint16_t color, unsigned a)
{
	if (a == 0 || x < 0 || x >= SCR_WIDTH || y < 0 || y >= SCR_HEIGHT)
		return;
	if (a >= 255) {
		s_canvas[y * BUF_WIDTH + x] = color;
		return;
	}
	uint16_t dst = s_canvas[y * BUF_WIDTH + x];
	s_canvas[y * BUF_WIDTH + x] = mix565(dst, color, a);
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

static const UiGlyph *font_glyphs(FontId font)
{
	if (font == FONT_HD)
		return kFontHd;
	if (font == FONT_TITLE)
		return kFontTitle;
	return kFontUi;
}

static const uint8_t *font_atlas(FontId font)
{
	if (font == FONT_HD)
		return kFontHdAtlas;
	if (font == FONT_TITLE)
		return kFontTitleAtlas;
	return kFontUiAtlas;
}

static void draw_glyph(int x, int y, const UiGlyph &g, const uint8_t *atlas, uint16_t color)
{
	const uint8_t *src = atlas + g.offset;
	for (int row = 0; row < g.h; row++) {
		for (int col = 0; col < g.w; col++)
			blend_px(x + g.xoff + col, y + g.yoff + row, color, src[row * g.w + col]);
	}
}

static void draw_text(int x, int y, const char *text, uint16_t color, FontId font = FONT_UI)
{
	if (!text)
		return;
	const UiGlyph *glyphs = font_glyphs(font);
	const uint8_t *atlas = font_atlas(font);
	for (int i = 0; text[i]; i++) {
		unsigned char ch = (unsigned char)text[i];
		if (ch < 32 || ch > 126)
			ch = '?';
		const UiGlyph &g = glyphs[ch - 32];
		draw_glyph(x, y, g, atlas, color);
		x += g.advance;
	}
}

static int text_width(const char *text, FontId font = FONT_UI)
{
	if (!text)
		return 0;
	const UiGlyph *glyphs = font_glyphs(font);
	int w = 0;
	for (int i = 0; text[i]; i++) {
		unsigned char ch = (unsigned char)text[i];
		if (ch < 32 || ch > 126)
			ch = '?';
		w += glyphs[ch - 32].advance;
	}
	return w;
}

static void draw_text_clip(int x, int y, int maxW, const char *text, uint16_t color, FontId font = FONT_UI)
{
	if (!text)
		return;
	const UiGlyph *glyphs = font_glyphs(font);
	int ellipsis = text_width("...", font);
	int w = 0;
	int n = 0;
	while (text[n]) {
		unsigned char ch = (unsigned char)text[n];
		if (ch < 32 || ch > 126)
			ch = '?';
		int adv = glyphs[ch - 32].advance;
		if (w + adv > maxW)
			break;
		w += adv;
		n++;
	}
	if (!text[n]) {
		draw_text(x, y, text, color, font);
		return;
	}
	char buf[96];
	int keep = n;
	while (keep > 0 && w + ellipsis > maxW) {
		unsigned char ch = (unsigned char)text[keep - 1];
		if (ch < 32 || ch > 126)
			ch = '?';
		w -= glyphs[ch - 32].advance;
		keep--;
	}
	if (keep > 95)
		keep = 95;
	memcpy(buf, text, keep);
	buf[keep] = 0;
	draw_text(x, y, buf, color, font);
	draw_text(x + w, y, "...", color, font);
}

static void draw_wordmark(int x, int y, uint16_t color)
{
	for (int row = 0; row < kWordmarkH; row++) {
		for (int col = 0; col < kWordmarkW; col++)
			blend_px(x + col, y + row, color, kWordmark[row * kWordmarkW + col]);
	}
}

static float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static unsigned cov_circle(float px, float py, float cx, float cy, float r)
{
	float c = r + 0.5f - sqrtf((px - cx) * (px - cx) + (py - cy) * (py - cy));
	if (c <= 0.0f)
		return 0;
	if (c >= 1.0f)
		return 255;
	return (unsigned)(c * 255.0f);
}

static float dist_seg(float px, float py, float ax, float ay, float bx, float by)
{
	float vx = bx - ax, vy = by - ay;
	float wx = px - ax, wy = py - ay;
	float den = vx * vx + vy * vy;
	float t = den <= 0.0f ? 0.0f : clampf((wx * vx + wy * vy) / den, 0.0f, 1.0f);
	float dx = px - (ax + t * vx);
	float dy = py - (ay + t * vy);
	return sqrtf(dx * dx + dy * dy);
}

static unsigned cov_stroke(float d, float w)
{
	float c = w * 0.5f + 0.5f - d;
	if (c <= 0.0f)
		return 0;
	if (c >= 1.0f)
		return 255;
	return (unsigned)(c * 255.0f);
}

static unsigned cov_round_rect(float px, float py, float x, float y, float w, float h, float rad)
{
	float cx = x + w * 0.5f;
	float cy = y + h * 0.5f;
	float hw = w * 0.5f - rad;
	float hh = h * 0.5f - rad;
	float qx = fabsf(px - cx) - hw;
	float qy = fabsf(py - cy) - hh;
	float ox = qx > 0.0f ? qx : 0.0f;
	float oy = qy > 0.0f ? qy : 0.0f;
	float outside = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - rad;
	float c = 0.5f - outside;
	if (c <= 0.0f)
		return 0;
	if (c >= 1.0f)
		return 255;
	return (unsigned)(c * 255.0f);
}

static uint16_t face_color(PromptBtn btn)
{
	if (btn == PB_CROSS)
		return rgb565(86, 168, 232);
	if (btn == PB_CIRCLE)
		return rgb565(232, 86, 86);
	if (btn == PB_SQUARE)
		return rgb565(220, 112, 180);
	return rgb565(86, 196, 118);
}

static unsigned face_symbol(PromptBtn btn, float x, float y, float cx, float cy)
{
	if (btn == PB_CROSS) {
		unsigned a = cov_stroke(dist_seg(x, y, cx - 3.05f, cy - 3.05f, cx + 3.05f, cy + 3.05f), 1.7f);
		unsigned b = cov_stroke(dist_seg(x, y, cx + 3.05f, cy - 3.05f, cx - 3.05f, cy + 3.05f), 1.7f);
		return a > b ? a : b;
	}
	if (btn == PB_CIRCLE) {
		float d = sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));
		return cov_stroke(fabsf(d - 3.15f), 1.55f);
	}
	if (btn == PB_SQUARE) {
		float qx = fabsf(x - cx) - 2.55f;
		float qy = fabsf(y - cy) - 2.55f;
		float ox = qx > 0.0f ? qx : 0.0f;
		float oy = qy > 0.0f ? qy : 0.0f;
		float outside = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - 0.55f;
		return cov_stroke(fabsf(outside), 1.45f);
	}
	float d = dist_seg(x, y, cx, cy - 3.55f, cx + 3.65f, cy + 2.75f);
	float e = dist_seg(x, y, cx + 3.65f, cy + 2.75f, cx - 3.65f, cy + 2.75f);
	float f = dist_seg(x, y, cx - 3.65f, cy + 2.75f, cx, cy - 3.55f);
	if (e < d) d = e;
	if (f < d) d = f;
	return cov_stroke(d, 1.5f);
}

static int draw_face_btn(int x, int y, PromptBtn btn)
{
	const int size = 15;
	float cx = x + size * 0.5f;
	float cy = y + size * 0.5f;
	uint16_t body = rgb565(34, 34, 40);
	uint16_t rim = rgb565(86, 86, 94);
	uint16_t ink = face_color(btn);
	for (int row = 0; row < size; row++) {
		for (int col = 0; col < size; col++) {
			float px = x + col + 0.5f;
			float py = y + row + 0.5f;
			unsigned outer = cov_circle(px, py, cx, cy, 7.15f);
			if (!outer)
				continue;
			unsigned inner = cov_circle(px, py, cx, cy, 6.05f);
			uint16_t fill = mix565(rim, body, inner);
			unsigned sym = face_symbol(btn, px, py, cx, cy);
			if (sym)
				fill = mix565(fill, ink, sym);
			blend_px(x + col, y + row, fill, outer);
		}
	}
	return size;
}

static int pill_width(const char *text)
{
	return text_width(text) + 12;
}

static int draw_pill(int x, int y, const char *text, const Theme &th, bool on)
{
	int w = pill_width(text);
	int h = 15;
	uint16_t body = on ? th.accent : rgb565(34, 34, 40);
	uint16_t rim = on ? th.accent : rgb565(86, 86, 94);
	uint16_t ink = on ? th.badgeInk : rgb565(230, 230, 232);
	if (th.light && !on) {
		body = rgb565(52, 52, 58);
		rim = rgb565(92, 92, 98);
	}
	for (int row = 0; row < h; row++) {
		for (int col = 0; col < w; col++) {
			float px = x + col + 0.5f;
			float py = y + row + 0.5f;
			unsigned outer = cov_round_rect(px, py, (float)x, (float)y, (float)w, (float)h, 7.2f);
			if (!outer)
				continue;
			unsigned inner = cov_round_rect(px, py, (float)x + 1.0f, (float)y + 1.0f, (float)w - 2.0f, (float)h - 2.0f, 6.2f);
			blend_px(x + col, y + row, mix565(rim, body, inner), outer);
		}
	}
	draw_text(x + 6, y + 1, text, ink);
	return w;
}

static int draw_shoulder(int x, int y, const char *text)
{
	int w = 16;
	int h = 15;
	uint16_t body = rgb565(34, 34, 40);
	uint16_t rim = rgb565(86, 86, 94);
	for (int row = 0; row < h; row++) {
		for (int col = 0; col < w; col++) {
			float px = x + col + 0.5f;
			float py = y + row + 0.5f;
			unsigned outer = cov_round_rect(px, py, (float)x, (float)y, (float)w, (float)h, 3.4f);
			if (!outer)
				continue;
			unsigned inner = cov_round_rect(px, py, (float)x + 1.0f, (float)y + 1.0f, (float)w - 2.0f, (float)h - 2.0f, 2.6f);
			blend_px(x + col, y + row, mix565(rim, body, inner), outer);
		}
	}
	draw_text(x + (w - text_width(text)) / 2, y + 1, text, rgb565(230, 230, 232));
	return w;
}

static int draw_dpad(int x, int y)
{
	const int size = 15;
	float cx = x + size * 0.5f;
	float cy = y + size * 0.5f;
	uint16_t body = rgb565(34, 34, 40);
	uint16_t rim = rgb565(86, 86, 94);
	uint16_t ink = rgb565(230, 230, 232);
	for (int row = 0; row < size; row++) {
		for (int col = 0; col < size; col++) {
			float px = x + col + 0.5f;
			float py = y + row + 0.5f;
			unsigned arm = cov_round_rect(px, py, cx - 2.6f, (float)y + 0.4f, 5.2f, 14.2f, 1.6f);
			unsigned bar = cov_round_rect(px, py, (float)x + 0.4f, cy - 2.6f, 14.2f, 5.2f, 1.6f);
			unsigned outer = arm > bar ? arm : bar;
			if (!outer)
				continue;
			unsigned innerArm = cov_round_rect(px, py, cx - 1.6f, (float)y + 1.4f, 3.2f, 12.2f, 1.0f);
			unsigned innerBar = cov_round_rect(px, py, (float)x + 1.4f, cy - 1.6f, 12.2f, 3.2f, 1.0f);
			unsigned inner = innerArm > innerBar ? innerArm : innerBar;
			uint16_t fill = mix565(rim, body, inner);
			float dx = fabsf(px - cx);
			float dy = fabsf(py - cy);
			if ((dx < 0.85f && dy > 3.6f && dy < 5.8f) || (dy < 0.85f && dx > 3.6f && dx < 5.8f))
				fill = ink;
			blend_px(x + col, y + row, fill, outer);
		}
	}
	return size;
}

static int draw_prompt_btn(int x, int y, PromptBtn btn, const Theme &th)
{
	if (btn == PB_CROSS || btn == PB_CIRCLE || btn == PB_SQUARE || btn == PB_TRIANGLE)
		return draw_face_btn(x, y, btn);
	if (btn == PB_START)
		return draw_pill(x, y, "START", th, false);
	if (btn == PB_SELECT)
		return draw_pill(x, y, "SELECT", th, false);
	if (btn == PB_HOME)
		return draw_pill(x, y, "HOME", th, false);
	if (btn == PB_L)
		return draw_shoulder(x, y, "L");
	if (btn == PB_R)
		return draw_shoulder(x, y, "R");
	if (btn == PB_LR) {
		int w = draw_shoulder(x, y, "L");
		draw_text(x + w + 2, y + 1, "/", th.dim);
		return w + 2 + text_width("/") + 2 + draw_shoulder(x + w + 2 + text_width("/") + 2, y, "R");
	}
	if (btn == PB_DPAD)
		return draw_dpad(x, y);
	return 0;
}

static int prompt_width(const Prompt &p, const Theme &th)
{
	int w = 0;
	if (p.btn == PB_START)
		w = pill_width("START");
	else if (p.btn == PB_SELECT)
		w = pill_width("SELECT");
	else if (p.btn == PB_HOME)
		w = pill_width("HOME");
	else if (p.btn == PB_L || p.btn == PB_R)
		w = 16;
	else if (p.btn == PB_LR)
		w = 16 + 2 + text_width("/") + 2 + 16;
	else if (p.btn != PB_NONE)
		w = 15;
	if (p.label && p.label[0])
		w += (w ? 5 : 0) + text_width(p.label);
	(void)th;
	return w;
}

static void draw_star(int x, int y, uint16_t color)
{
	const float cx = x + 4.5f;
	const float cy = y + 4.6f;
	for (int row = 0; row < 10; row++) {
		for (int col = 0; col < 10; col++) {
			float px = x + col + 0.5f;
			float py = y + row + 0.5f;
			float dx = px - cx;
			float dy = py - cy;
			float ang = atan2f(dy, dx) + 1.5707963f;
			if (ang < 0.0f)
				ang += 6.2831853f;
			float sector = 1.2566371f;
			float local = fmodf(ang, sector);
			float t = fabsf(local - sector * 0.5f) / (sector * 0.5f);
			float radius = 4.3f * (1.0f - t) + 1.85f * t;
			float d = sqrtf(dx * dx + dy * dy);
			float c = radius + 0.45f - d;
			if (c <= 0.0f)
				continue;
			unsigned a = c >= 1.0f ? 255 : (unsigned)(c * 255.0f);
			blend_px(x + col, y + row, color, a);
		}
	}
}

static void draw_icon(const RomEntry &rom, int x, int y, int scale, const Theme &th)
{
	int size = 32 * scale;
	fill_rect(x + 2, y + 3, size, size, th.light ? rgb565(196, 192, 184) : rgb565(0, 0, 0));
	fill_rect(x, y, size, size, th.bg2);
	if (!rom.hasIcon) {
		fill_rect(x + scale, y + scale, size - 2 * scale, size - 2 * scale, th.paper);
		int inset = 6 * scale;
		hline(x + inset, y + inset, size - 2 * inset, th.line);
		hline(x + inset, y + size - inset - 1, size - 2 * inset, th.line);
		fill_rect(x + inset, y + inset, 1, size - 2 * inset, th.line);
		fill_rect(x + size - inset - 1, y + inset, 1, size - 2 * inset, th.line);
		fill_rect(x + inset + 2 * scale, y + size / 2 - scale, size - 2 * inset - 4 * scale, 2 * scale, th.line);
		const char *code = rom.gameCode[0] ? rom.gameCode : "NDS";
		draw_text(x + (size - text_width(code)) / 2, y + size / 2 - 10 * scale, code, th.dim);
		return;
	}
	for (int iy = 0; iy < 32; iy++) {
		for (int ix = 0; ix < 32; ix++) {
			uint16_t p = rom.icon[iy * 32 + ix];
			if (!p)
				p = th.bg2;
			for (int sy = 0; sy < scale; sy++)
				for (int sx = 0; sx < scale; sx++)
					put_px(x + ix * scale + sx, y + iy * scale + sy, p);
		}
	}
}

static void stroke_rect(int x, int y, int w, int h, uint16_t color)
{
	hline(x, y, w, color);
	hline(x, y + h - 1, w, color);
	fill_rect(x, y, 1, h, color);
	fill_rect(x + w - 1, y, 1, h, color);
}

static void format_size(uint32_t size, char *out, size_t outSize)
{
	if (size >= 1024 * 1024)
		snprintf(out, outSize, "%u MB", (unsigned)((size + 512 * 1024) / (1024 * 1024)));
	else
		snprintf(out, outSize, "%u KB", (unsigned)((size + 1023) / 1024));
}

static void draw_ds_badge(int x, int y, const Theme &th)
{
	for (int row = 0; row < 14; row++) {
		for (int col = 0; col < 24; col++) {
			unsigned a = cov_round_rect(x + col + 0.5f, y + row + 0.5f, (float)x, (float)y, 24.0f, 14.0f, 3.0f);
			if (a)
				blend_px(x + col, y + row, th.badge, a);
		}
	}
	draw_text(x + 5, y, "DS", th.badgeInk);
}

static void draw_header(const Theme &th, const char *section, const char *cluster, bool favOn, int stars)
{
	draw_wordmark(16, 12, th.ink);
	if (section && section[0])
		draw_text(16 + kWordmarkW + 12, 11, section, th.dim, FONT_HD);
	int rx = SCR_WIDTH - 16;
	rx -= 24;
	draw_ds_badge(rx, 12, th);
	rx -= 10;
	if (stars >= 0) {
		char starText[12];
		snprintf(starText, sizeof(starText), "%d", stars);
		rx -= text_width(starText);
		draw_text(rx, 13, starText, favOn ? th.ink : th.dim);
		rx -= 12;
		draw_star(rx, 15, favOn ? th.accent : th.dim);
		rx -= 8;
		int selW = pill_width("SELECT");
		rx -= selW;
		draw_pill(rx, 12, "SELECT", th, favOn);
		rx -= 10;
	}
	if (cluster && cluster[0]) {
		rx -= text_width(cluster);
		draw_text(rx, 13, cluster, th.dim);
	}
}

static void fade_footer(const Theme &th)
{
	for (int y = 228; y < SCR_HEIGHT; y++) {
		unsigned t = (unsigned)((y - 228) * 230 / 44);
		if (t > 230)
			t = 230;
		for (int x = 0; x < SCR_WIDTH; x++) {
			uint16_t p = s_canvas[y * BUF_WIDTH + x];
			s_canvas[y * BUF_WIDTH + x] = mix565(p, th.bg, t);
		}
	}
	hline(16, 242, SCR_WIDTH - 32, th.line);
}

static void draw_footer(const Theme &th, const char *text)
{
	fade_footer(th);
	if (text && text[0])
		draw_text(16, 250, text, th.dim);
}

static void draw_footer_prompts(const Theme &th, const Prompt *items, int count)
{
	fade_footer(th);
	int total = 0;
	for (int i = 0; i < count; i++)
		total += prompt_width(items[i], th) + (i ? 16 : 0);
	int x = 16;
	if (total < SCR_WIDTH - 32)
		x = 16;
	for (int i = 0; i < count; i++) {
		int y = 249;
		if (items[i].btn != PB_NONE) {
			x += draw_prompt_btn(x, y, items[i].btn, th);
			if (items[i].label && items[i].label[0])
				x += 5;
		}
		if (items[i].label && items[i].label[0]) {
			draw_text(x, y + 1, items[i].label, th.dim);
			x += text_width(items[i].label);
		}
		x += 16;
	}
}

static void draw_band(int y, int w, const Theme &th)
{
	for (int row = y - 4; row < y + 16; row++) {
		if (row < 0 || row >= SCR_HEIGHT)
			continue;
		for (int x = 0; x < w && x < SCR_WIDTH; x++) {
			uint16_t p = s_canvas[row * BUF_WIDTH + x];
			s_canvas[row * BUF_WIDTH + x] = mix565(p, th.sel, th.light ? 170 : 150);
		}
	}
	fill_rect(0, y - 4, 3, 20, th.accent);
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
	cfg->renderer3d = PSPNDS_3D_GE;
	cfg->renderer2d = 1;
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
	// Files saved before these options existed meant the software renderers.
	cfg->renderer3d = PSPNDS_3D_SOFTWARE;
	cfg->renderer2d = 0;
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
		else if (!strcmp(key, "2d")) cfg->renderer2d = n == 1;
		else if (!strcmp(key, "3d")) cfg->renderer3d = (n >= 0 && n <= 2) ? n : 1;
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
	fprintf(f, "theme=%d\nshell=%d\nlayout=%d\nframeskip=%d\nadaptive=%d\nhud=%d\nmute=%d\n3d=%d\n2d=%d\n",
		cfg->theme, cfg->shell, cfg->layout, cfg->frameskip, cfg->adaptive, cfg->hud, cfg->mute, cfg->renderer3d, cfg->renderer2d);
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
}

static uint16_t icon_px(const RomEntry &rom, int x, int y, const Theme &th)
{
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x > 31) x = 31;
	if (y > 31) y = 31;
	uint16_t p = rom.icon[y * 32 + x];
	return p ? p : th.bg;
}

static void rebuild_ambient(const RomEntry *rom, const Theme &th)
{
	paper_bg(th);
	if (!rom || !rom->hasIcon) {
		memcpy(s_ambient, s_canvas, sizeof(s_ambient));
		return;
	}
	for (int y = 0; y < SCR_HEIGHT; y++) {
		int fy = y * 31 * 256 / (SCR_HEIGHT - 1);
		int y0 = fy >> 8;
		int y1 = y0 < 31 ? y0 + 1 : 31;
		unsigned wy = (unsigned)(fy & 255);
		for (int x = 0; x < SCR_WIDTH; x++) {
			int fx = x * 31 * 256 / (SCR_WIDTH - 1);
			int x0 = fx >> 8;
			int x1 = x0 < 31 ? x0 + 1 : 31;
			unsigned wx = (unsigned)(fx & 255);
			uint16_t p00 = icon_px(*rom, x0, y0, th);
			uint16_t p10 = icon_px(*rom, x1, y0, th);
			uint16_t p01 = icon_px(*rom, x0, y1, th);
			uint16_t p11 = icon_px(*rom, x1, y1, th);
			uint16_t top = mix565(p00, p10, wx);
			uint16_t bot = mix565(p01, p11, wx);
			uint16_t p = mix565(top, bot, wy);
			s_canvas[y * BUF_WIDTH + x] = mix565(th.bg, p, th.light ? 96 : 132);
		}
	}
	memcpy(s_ambient, s_canvas, sizeof(s_ambient));
}

static void draw_ambient(const RomEntry *rom, int romIndex, const Theme &th)
{
	int key = rom ? romIndex : -1;
	if (s_ambientKey != key || s_ambientLight != th.light) {
		rebuild_ambient(rom, th);
		s_ambientKey = key;
		s_ambientLight = th.light;
	} else {
		memcpy(s_canvas, s_ambient, sizeof(s_ambient));
	}
}

static void fade_left(const Theme &th, int width)
{
	for (int x = 0; x < width && x < SCR_WIDTH; x++) {
		unsigned t = (unsigned)(180 - (x * 120 / width));
		for (int y = 0; y < SCR_HEIGHT; y++) {
			uint16_t p = s_canvas[y * BUF_WIDTH + x];
			s_canvas[y * BUF_WIDTH + x] = mix565(p, th.bg, t);
		}
	}
}

static void snapshot_backdrop()
{
	memcpy(s_backdrop, s_canvas, sizeof(s_backdrop));
}

static void restore_backdrop()
{
	memcpy(s_canvas, s_backdrop, sizeof(s_backdrop));
}

static int favourite_count(RomEntry *roms, int romCount)
{
	int stars = 0;
	for (int i = 0; i < romCount; i++) {
		if (roms[i].favourite)
			stars++;
	}
	return stars;
}

static void cluster_text(char *out, size_t outSize, int selected, int visN)
{
	if (visN <= 0)
		snprintf(out, outSize, "0 games");
	else
		snprintf(out, outSize, "%d / %d", selected + 1, visN);
}

static void draw_list_rows(RomEntry *roms, int romCount, int selected, bool favOnly, int visN,
	int first, int rows, int y0, int pitch, int clipW, const Theme &th, bool showSave)
{
	for (int i = 0; i < rows && first + i < visN; i++) {
		int row = visible_index(roms, romCount, favOnly, first + i);
		int y = y0 + i * pitch;
		bool sel = (first + i == selected);
		if (sel)
			draw_band(y, clipW, th);
		int titleW = clipW - 36;
		if (showSave)
			titleW -= 40;
		draw_text_clip(18, y, titleW, roms[row].title, sel ? th.ink : th.dim);
		if (showSave && roms[row].hasSave)
			draw_text(clipW - (roms[row].favourite ? 62 : 48), y, "SAVE", th.dim);
		if (roms[row].favourite)
			draw_star(clipW - 18, y + 3, th.accent);
	}
}

static void draw_marquee(RomEntry *roms, int romCount, int selected, bool favOnly, const Theme &th)
{
	int visN = visible_count(roms, romCount, favOnly);
	int idx = visN > 0 ? visible_index(roms, romCount, favOnly, selected) : -1;
	draw_ambient(idx >= 0 ? &roms[idx] : 0, idx, th);
	fade_left(th, 300);
	char cluster[32];
	cluster_text(cluster, sizeof(cluster), selected, visN);
	draw_header(th, favOnly ? "FAVOURITES" : 0, cluster, favOnly, favourite_count(roms, romCount));
	if (visN <= 0) {
		draw_text(20, 96, romCount ? "No favourites yet." : "No .nds files in ROMS/", th.ink);
		if (romCount) {
			Prompt empty[] = { { PB_SQUARE, "Star a game" }, { PB_SELECT, "All games" } };
			draw_footer_prompts(th, empty, 2);
		} else {
			Prompt empty[] = { { PB_CIRCLE, "Quit" }, { PB_START, "Settings" } };
			draw_footer_prompts(th, empty, 2);
		}
		return;
	}
	RomEntry &rom = roms[idx];
	draw_text_clip(20, 50, 292, rom.title, th.ink, FONT_TITLE);
	char sizeText[24];
	format_size(rom.size, sizeText, sizeof(sizeText));
	draw_text(20, 76, sizeText, th.dim);
	draw_text(20 + text_width(sizeText) + 12, 76, rom.hasSave ? "Save present" : "No save",
		rom.hasSave ? th.good : th.dim);

	int first = selected > 2 ? selected - 2 : 0;
	if (first + 6 > visN)
		first = visN > 6 ? visN - 6 : 0;
	draw_list_rows(roms, romCount, selected, favOnly, visN, first, 6, 108, 21, 300, th, false);

	draw_icon(rom, 328, 70, 4, th);
	Prompt hints[] = {
		{ PB_CROSS, "Play" },
		{ PB_TRIANGLE, "Shelf" },
		{ PB_SQUARE, rom.favourite ? "Unstar" : "Star" },
		{ PB_START, "Settings" }
	};
	draw_footer_prompts(th, hints, 4);
}

static void draw_shelf(RomEntry *roms, int romCount, int selected, bool favOnly, const Theme &th)
{
	paper_bg(th);
	int visN = visible_count(roms, romCount, favOnly);
	char cluster[32];
	cluster_text(cluster, sizeof(cluster), selected, visN);
	draw_header(th, favOnly ? "FAVOURITES" : 0, cluster, favOnly, favourite_count(roms, romCount));
	if (visN <= 0) {
		draw_text(20, 96, romCount ? "No favourites yet." : "No .nds files in ROMS/", th.ink);
		if (romCount) {
			Prompt empty[] = { { PB_SQUARE, "Star a game" }, { PB_SELECT, "All games" } };
			draw_footer_prompts(th, empty, 2);
		} else {
			Prompt empty[] = { { PB_CIRCLE, "Quit" }, { PB_START, "Settings" } };
			draw_footer_prompts(th, empty, 2);
		}
		return;
	}
	int first = selected > 3 ? selected - 3 : 0;
	if (first + 8 > visN)
		first = visN > 8 ? visN - 8 : 0;
	draw_list_rows(roms, romCount, selected, favOnly, visN, first, 8, 48, 22, 300, th, true);

	int idx = visible_index(roms, romCount, favOnly, selected);
	RomEntry &rom = roms[idx];
	draw_icon(rom, 332, 46, 4, th);
	draw_text_clip(332, 182, 128, rom.title, th.ink);
	char sizeText[24];
	format_size(rom.size, sizeText, sizeof(sizeText));
	draw_text(332, 200, sizeText, th.dim);
	draw_text(332, 216, rom.hasSave ? "Save present" : "No save", rom.hasSave ? th.good : th.dim);
	Prompt hints[] = {
		{ PB_CROSS, "Play" },
		{ PB_LR, "Page" },
		{ PB_TRIANGLE, "Marquee" },
		{ PB_START, "Settings" }
	};
	draw_footer_prompts(th, hints, 4);
}

enum {
	SET_LAYOUT = 0,
	SET_3D,
	SET_2D,
	SET_FRAMESKIP,
	SET_ADAPTIVE,
	SET_HUD,
	SET_THEME,
	SET_BROWSER,
	SET_ABOUT,
	SET_COUNT
};

static void draw_settings(const Theme &th, const UiConfig &cfg, int sel, bool about, const char *overTitle)
{
	restore_backdrop();
	scrim(th.light ? 48 : 10);
	fill_rect(0, 0, SCR_WIDTH, 36, th.bg);
	fill_rect(0, 236, SCR_WIDTH, 36, th.bg);
	draw_header(th, "SETTINGS", overTitle, false, -1);
	if (about) {
		draw_text(20, 56, "Accuracy-first Nintendo DS on PSP", th.ink, FONT_HD);
		draw_text(20, 86, "Interpreter is the oracle. Dynarec blocks stay size 1.", th.dim);
		draw_text(20, 104, "Advanced timing stays on. ROMs stream from the pager.", th.dim);
		draw_text(20, 122, "PPSSPP is the daily test bed.", th.dim);
		Prompt back[] = { { PB_CROSS, "Back" }, { PB_CIRCLE, "Back" } };
		draw_footer_prompts(th, back, 2);
		return;
	}

	draw_text(20, 44, "DISPLAY", th.accent);
	hline(78, 50, 382, th.line);
	draw_text(20, 168, "INTERFACE", th.accent);
	hline(92, 174, 368, th.line);

	const char *labels[] = {
		"Layout", "3D renderer", "2D renderer", "Frameskip", "Adaptive skip", "HUD",
		"Theme", "Browser", "About"
	};
	const int ys[] = { 62, 80, 98, 116, 134, 152, 182, 200, 218 };
	const char *layouts[] = { "Stacked", "Swapped", "Top", "Bottom" };
	for (int i = 0; i < SET_COUNT; i++) {
		if (i == sel)
			draw_band(ys[i], 460, th);
		draw_text(20, ys[i], labels[i], i == sel ? th.ink : th.dim);
		char value[24] = "";
		if (i == SET_LAYOUT) snprintf(value, sizeof(value), "%s", layouts[cfg.layout]);
		else if (i == SET_3D) snprintf(value, sizeof(value), "%s", k3dNames[cfg.renderer3d]);
		else if (i == SET_2D) snprintf(value, sizeof(value), "%s", k2dNames[cfg.renderer2d]);
		else if (i == SET_FRAMESKIP) snprintf(value, sizeof(value), "%d", cfg.frameskip);
		else if (i == SET_ADAPTIVE) snprintf(value, sizeof(value), "%s", cfg.adaptive ? "On" : "Off");
		else if (i == SET_HUD) snprintf(value, sizeof(value), "%s", cfg.hud ? "On" : "Off");
		else if (i == SET_THEME) snprintf(value, sizeof(value), "%s", cfg.theme ? "Light" : "Dark");
		else if (i == SET_BROWSER) snprintf(value, sizeof(value), "%s", cfg.shell ? "Shelf" : "Marquee");
		if (value[0])
			draw_text(460 - text_width(value), ys[i], value, th.dim);
	}
	Prompt hints[] = { { PB_DPAD, "Move" }, { PB_CROSS, "Select" }, { PB_CIRCLE, "Back" } };
	draw_footer_prompts(th, hints, 3);
}

static int run_settings(UiConfig *cfg, const char *overTitle)
{
	int sel = 0;
	bool about = false;
	SceCtrlData pad, prev = {};
	sceCtrlReadBufferPositive(&prev, 1);
	while (1) {
		sceCtrlReadBufferPositive(&pad, 1);
		unsigned pressed = pad.Buttons & ~prev.Buttons;
		prev = pad;
		Theme th = theme_of(cfg->theme);
		if (about) {
			if (pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS))
				about = false;
			draw_settings(th, *cfg, sel, true, overTitle);
			ui_present();
			continue;
		}
		if (pressed & PSP_CTRL_UP) sel = (sel + SET_COUNT - 1) % SET_COUNT;
		if (pressed & PSP_CTRL_DOWN) sel = (sel + 1) % SET_COUNT;
		if (pressed & PSP_CTRL_CIRCLE)
			return 0;
		if (pressed & (PSP_CTRL_CROSS | PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) {
			int dir = (pressed & PSP_CTRL_LEFT) ? -1 : 1;
			if (sel == SET_LAYOUT) cfg->layout = (cfg->layout + dir + 4) % 4;
			else if (sel == SET_3D) cfg->renderer3d = (cfg->renderer3d + dir + 3) % 3;
			else if (sel == SET_2D) cfg->renderer2d = !cfg->renderer2d;
			else if (sel == SET_FRAMESKIP) cfg->frameskip = (cfg->frameskip + dir + 4) % 4;
			else if (sel == SET_ADAPTIVE) cfg->adaptive = !cfg->adaptive;
			else if (sel == SET_HUD) cfg->hud = !cfg->hud;
			else if (sel == SET_THEME) cfg->theme = !cfg->theme;
			else if (sel == SET_BROWSER) cfg->shell = !cfg->shell;
			else if (sel == SET_ABOUT) about = true;
		}
		draw_settings(th, *cfg, sel, false, overTitle);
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
			if (pressed & PSP_CTRL_RIGHT) selected = (selected + 1) % visN;
			if (pressed & PSP_CTRL_LEFT) selected = (selected + visN - 1) % visN;
			if (pressed & PSP_CTRL_RTRIGGER) selected = selected + 8 < visN ? selected + 8 : visN - 1;
			if (pressed & PSP_CTRL_LTRIGGER) selected = selected >= 8 ? selected - 8 : 0;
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
		if (pressed & PSP_CTRL_CIRCLE)
			return -1;

		Theme th = theme_of(cfg->theme);
		if (cfg->shell)
			draw_shelf(roms, romCount, selected, favOnly, th);
		else
			draw_marquee(roms, romCount, selected, favOnly, th);

		if (pressed & PSP_CTRL_START) {
			snapshot_backdrop();
			run_settings(cfg, 0);
			ui_config_save(cfg);
			s_ambientKey = -1;
		}
		ui_present();
	}
}

void ui_draw_loading(const RomEntry *rom, const char *stage)
{
	UiConfig cfg;
	ui_config_load(&cfg);
	Theme th = theme_of(cfg.theme);
	draw_ambient(rom, rom ? 1 : -1, th);
	scrim(th.light ? 140 : 96);
	draw_header(th, 0, 0, false, -1);
	const char *title = (rom && rom->title[0]) ? rom->title : "Nintendo DS";
	draw_text_clip(20, 78, 440, title, th.ink, FONT_TITLE);
	draw_text(20, 108, stage ? stage : "Starting", th.dim);
	char sizeText[32];
	unsigned kib = rom ? (rom->size + 1023) / 1024 : 0;
	if (kib)
		snprintf(sizeText, sizeof(sizeText), "%u KiB", kib);
	else
		sizeText[0] = 0;
	if (sizeText[0])
		draw_text(460 - text_width(sizeText), 108, sizeText, th.dim);
	fill_rect(20, 132, 440, 3, th.line);
	int fill = 160;
	if (stage && strstr(stage, "Starting"))
		fill = 320;
	fill_rect(20, 132, fill, 3, th.accent);
	draw_footer(th, 0);
	ui_present();
}

void ui_draw_message(const char *title, const char *detail)
{
	UiConfig cfg;
	ui_config_load(&cfg);
	Theme th = theme_of(cfg.theme);
	paper_bg(th);
	draw_header(th, 0, 0, false, -1);
	draw_text(20, 80, title ? title : "Error", th.accent, FONT_HD);
	draw_text_clip(20, 108, 430, detail ? detail : "", th.ink);
	Prompt home[] = { { PB_HOME, "Exit" } };
	draw_footer_prompts(th, home, 1);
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
		draw_text(4, 256, overlay, rgb565(220, 220, 220));
	int x = play.cursorX;
	int y = play.cursorY;
	for (int i = -3; i <= 3; i++) {
		put_px(x + i, y, 0xFFFF);
		put_px(x, y + i, 0xFFFF);
	}
}

static void draw_pause_menu(const Theme &th, const char *gameTitle, int sel, const UiConfig &cfg, int page)
{
	scrim(th.light ? 72 : 36);
	fill_rect(0, 0, SCR_WIDTH, 36, th.bg);
	fill_rect(0, 236, SCR_WIDTH, 36, th.bg);
	draw_header(th, page ? "DISPLAY" : "PAUSED", 0, false, -1);
	draw_text_clip(20, 44, 440, gameTitle ? gameTitle : "", th.dim);

	if (page == 0) {
		const char *rows[] = { "Resume", "Display", "Mute", "Quit to library", "Exit" };
		for (int i = 0; i < 5; i++) {
			int y = 78 + i * 24;
			if (i == sel)
				draw_band(y, 300, th);
			draw_text(28, y, rows[i], i == sel ? th.ink : th.dim);
			if (i == 2)
				draw_text(220, y, cfg.mute ? "On" : "Off", th.dim);
		}
	} else {
		const char *rows[] = { "Layout", "3D renderer", "2D renderer", "Frameskip", "HUD", "Back" };
		const char *layouts[] = { "Stacked", "Swapped", "Top", "Bottom" };
		for (int i = 0; i < 6; i++) {
			int y = 78 + i * 24;
			if (i == sel)
				draw_band(y, 320, th);
			draw_text(28, y, rows[i], i == sel ? th.ink : th.dim);
			char value[24] = "";
			if (i == 0) snprintf(value, sizeof(value), "%s", layouts[cfg.layout]);
			if (i == 1) snprintf(value, sizeof(value), "%s", k3dNames[cfg.renderer3d]);
			if (i == 2) snprintf(value, sizeof(value), "%s", k2dNames[cfg.renderer2d]);
			if (i == 3) snprintf(value, sizeof(value), "%d", cfg.frameskip);
			if (i == 4) snprintf(value, sizeof(value), "%s", cfg.hud ? "On" : "Off");
			if (value[0])
				draw_text(300 - text_width(value), y, value, th.dim);
		}
	}
	Prompt hints[] = { { PB_DPAD, "Move" }, { PB_CROSS, "Select" }, { PB_CIRCLE, page ? "Back" : "Resume" } };
	draw_footer_prompts(th, hints, 3);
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
		int count = page ? 6 : 5;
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
				else if (sel == 1) cfg->renderer3d = (cfg->renderer3d + dir + 3) % 3;
				else if (sel == 2) cfg->renderer2d = !cfg->renderer2d;
				else if (sel == 3) {
					cfg->frameskip = (cfg->frameskip + dir + 4) % 4;
					cfg->adaptive = 0;
				} else if (sel == 4) cfg->hud = !cfg->hud;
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
