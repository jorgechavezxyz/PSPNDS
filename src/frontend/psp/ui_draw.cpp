#include "ui_draw.h"
#include "gu_display.h"
#include "ui_font.h"
#include "vfpu_ops.h"

#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <psppower.h>
#include <psprtc.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

uint16_t g_canvas[UI_STRIDE * UI_H] __attribute__((aligned(16)));

uint16_t rgb565(unsigned r, unsigned g, unsigned b)
{
	// The PSP keeps red in the low bits.
	return (uint16_t)(((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3));
}

// Spreads the colors out so that one multiply mixes all three.
static inline uint32_t spread(uint16_t c)
{
	return (c | ((uint32_t)c << 16)) & 0x07E0F81F;
}

uint16_t mix565(uint16_t a, uint16_t b, unsigned t)
{
	const uint32_t from = spread(a), to = spread(b);
	const uint32_t part = (t + 4) >> 3; // 0 to 32
	const uint32_t c = ((from * (32 - part) + to * part) >> 5) & 0x07E0F81F;
	return (uint16_t)(c | (c >> 16));
}

Theme theme_of(int light)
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
		t.warn = rgb565(176, 96, 24);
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
		t.warn = rgb565(232, 172, 84);
	}
	return t;
}

void put_px(int x, int y, uint16_t color)
{
	if (x >= 0 && x < UI_W && y >= 0 && y < UI_H)
		g_canvas[y * UI_STRIDE + x] = color;
}

static void blend_px(int x, int y, uint16_t color, unsigned a)
{
	if (a == 0 || x < 0 || x >= UI_W || y < 0 || y >= UI_H)
		return;
	uint16_t *dst = &g_canvas[y * UI_STRIDE + x];
	*dst = a >= 252 ? color : mix565(*dst, color, a);
}

static bool clip_rect(int &x, int &y, int &w, int &h)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > UI_W) w = UI_W - x;
	if (y + h > UI_H) h = UI_H - y;
	return w > 0 && h > 0;
}

void fill_rect(int x, int y, int w, int h, uint16_t color)
{
	if (!clip_rect(x, y, w, h))
		return;
	for (int row = 0; row < h; row++) {
		uint16_t *dst = g_canvas + (y + row) * UI_STRIDE + x;
		for (int col = 0; col < w; col++)
			dst[col] = color;
	}
}

void tint_rect(int x, int y, int w, int h, uint16_t color, unsigned t)
{
	if (!clip_rect(x, y, w, h))
		return;
	const uint32_t part = (t + 4) >> 3;
	const uint32_t add = spread(color) * part;
	for (int row = 0; row < h; row++) {
		uint16_t *dst = g_canvas + (y + row) * UI_STRIDE + x;
		for (int col = 0; col < w; col++) {
			const uint32_t c = ((spread(dst[col]) * (32 - part) + add) >> 5) & 0x07E0F81F;
			dst[col] = (uint16_t)(c | (c >> 16));
		}
	}
}

void hline(int x, int y, int w, uint16_t color)
{
	fill_rect(x, y, w, 1, color);
}

void stroke_rect(int x, int y, int w, int h, uint16_t color)
{
	hline(x, y, w, color);
	hline(x, y + h - 1, w, color);
	fill_rect(x, y, 1, h, color);
	fill_rect(x + w - 1, y, 1, h, color);
}

void paper_bg(const Theme &th)
{
	vfpu_clear16(g_canvas, th.bg, UI_STRIDE * UI_H);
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

void draw_text(int x, int y, const char *text, uint16_t color, FontId font)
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

int text_width(const char *text, FontId font)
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

void draw_text_clip(int x, int y, int maxW, const char *text, uint16_t color, FontId font)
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

void draw_text_right(int right, int y, const char *text, uint16_t color)
{
	draw_text(right - text_width(text), y, text, color);
}

void draw_arrow(int x, int y, int dir, uint16_t color)
{
	for (int i = 0; i < 4; i++) {
		if (dir == 0)
			hline(x + 3 - i, y + i, 2 * i + 1, color);
		else if (dir == 1)
			hline(x + i, y + i, 7 - 2 * i, color);
		else if (dir == 2)
			fill_rect(x + i, y + 3 - i, 1, 2 * i + 1, color);
		else
			fill_rect(x + i, y + i, 1, 7 - 2 * i, color);
	}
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

int pill_width(const char *text)
{
	return text_width(text) + 12;
}

int draw_pill(int x, int y, const char *text, const Theme &th, bool on)
{
	int w = pill_width(text);
	int h = 15;
	uint16_t body = on ? th.accent : rgb565(34, 34, 40);
	uint16_t rim = on ? th.accent : rgb565(86, 86, 94);
	uint16_t ink = on ? th.bg : rgb565(230, 230, 232);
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

int draw_prompt_btn(int x, int y, PromptBtn btn, const Theme &th)
{
	switch (btn) {
	case PB_CROSS:
	case PB_CIRCLE:
	case PB_SQUARE:
	case PB_TRIANGLE:
		return draw_face_btn(x, y, btn);
	case PB_START:
		return draw_pill(x, y, "START", th, false);
	case PB_SELECT:
		return draw_pill(x, y, "SELECT", th, false);
	case PB_L:
		return draw_shoulder(x, y, "L");
	case PB_R:
		return draw_shoulder(x, y, "R");
	case PB_LR:
		draw_shoulder(x, y, "L");
		draw_shoulder(x + 18, y, "R");
		return 34;
	case PB_DPAD:
		return draw_dpad(x, y);
	case PB_UPDOWN:
		draw_arrow(x, y + 5, 0, th.ink);
		draw_arrow(x + 9, y + 6, 1, th.ink);
		return 16;
	case PB_LEFTRIGHT:
		draw_arrow(x, y + 4, 2, th.ink);
		draw_arrow(x + 7, y + 4, 3, th.ink);
		return 11;
	default:
		return 0;
	}
}

int prompt_btn_width(PromptBtn btn)
{
	switch (btn) {
	case PB_NONE: return 0;
	case PB_START: return pill_width("START");
	case PB_SELECT: return pill_width("SELECT");
	case PB_L:
	case PB_R: return 16;
	case PB_LR: return 34;
	case PB_UPDOWN: return 16;
	case PB_LEFTRIGHT: return 11;
	default: return 15;
	}
}

const char *button_name(unsigned button)
{
	switch (button) {
	case PSP_CTRL_CROSS: return "Cross";
	case PSP_CTRL_CIRCLE: return "Circle";
	case PSP_CTRL_SQUARE: return "Square";
	case PSP_CTRL_TRIANGLE: return "Triangle";
	case PSP_CTRL_LTRIGGER: return "L";
	case PSP_CTRL_RTRIGGER: return "R";
	case PSP_CTRL_START: return "START";
	case PSP_CTRL_SELECT: return "SELECT";
	case PSP_CTRL_UP: return "Up";
	case PSP_CTRL_DOWN: return "Down";
	case PSP_CTRL_LEFT: return "Left";
	case PSP_CTRL_RIGHT: return "Right";
	default: return "-";
	}
}

void draw_star(int x, int y, uint16_t color)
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

void draw_icon(const RomEntry &rom, int x, int y, int scale, const Theme &th)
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

static int battery_percent()
{
	return scePowerIsBatteryExist() ? scePowerGetBatteryLifePercent() : -1;
}

static int draw_battery(int right, int y, const Theme &th)
{
	const int percent = battery_percent();
	if (percent < 0)
		return right;
	char text[8];
	snprintf(text, sizeof(text), "%d%%", percent);
	draw_text_right(right, y, text, th.dim);
	const int x = right - text_width(text) - 22;
	const uint16_t color = percent > 20 ? th.good : th.warn;
	stroke_rect(x, y + 4, 16, 9, th.dim);
	fill_rect(x + 16, y + 6, 2, 5, th.dim);
	fill_rect(x + 2, y + 6, (12 * percent + 99) / 100, 5, color);
	return x - 12;
}

void draw_header(const Theme &th, const char *section, const char *cluster, bool favOn, int stars)
{
	draw_wordmark(16, 12, th.ink);
	fill_rect(16, 29, kWordmarkW / 2 + 8, 1, th.accent);
	fill_rect(16 + kWordmarkW / 2 + 8, 29, kWordmarkW / 2 - 8, 1, th.good);
	if (section && section[0])
		draw_text(16 + kWordmarkW + 12, 7, section, th.ink, FONT_TITLE);
	int rx = draw_battery(UI_W - 16, 11, th);
	ScePspDateTime now;
	if (sceRtcGetCurrentClockLocalTime(&now) >= 0) {
		char text[8];
		snprintf(text, sizeof(text), "%d:%02d", now.hour, now.minute);
		draw_text_right(rx, 11, text, th.dim);
		rx -= text_width(text) + 14;
	}
	if (stars >= 0) {
		char text[12];
		snprintf(text, sizeof(text), "%d", stars);
		draw_text_right(rx, 11, text, favOn ? th.ink : th.dim);
		rx -= text_width(text) + 13;
		draw_star(rx, 14, favOn ? th.accent : th.dim);
		rx -= pill_width("SELECT") + 6;
		draw_pill(rx, 11, "SELECT", th, favOn);
		rx -= 14;
	}
	if (cluster && cluster[0])
		draw_text_right(rx, 11, cluster, th.dim);
}

void draw_footer(const Theme &th, const Prompt *items, int count)
{
	tint_rect(0, 246, UI_W, UI_H - 246, th.bg, 200);
	hline(0, 246, UI_W, th.line);
	int total = 0;
	for (int i = 0; i < count; i++)
		total += prompt_btn_width(items[i].btn) + 5 + text_width(items[i].label) + (i ? 16 : 0);
	int x = (UI_W - total) / 2;
	for (int i = 0; i < count; i++) {
		x += draw_prompt_btn(x, 251, items[i].btn, th) + 5;
		draw_text(x, 251, items[i].label, th.dim);
		x += text_width(items[i].label) + 16;
	}
}

void draw_help(const Theme &th, const char *text)
{
	draw_text_clip(20, 228, UI_W - 40, text, th.dim);
}

void draw_band(int y, int w, const Theme &th)
{
	tint_rect(0, y - 2, w - 2, 20, th.sel, th.light ? 170 : 200);
	tint_rect(w - 2, y - 1, 1, 18, th.sel, th.light ? 170 : 200);
	tint_rect(w - 1, y, 1, 16, th.sel, th.light ? 170 : 200);
	fill_rect(0, y - 2, 3, 20, th.ink);
}

void blit_screen(const UiRect &r, const uint16_t *src)
{
	if (!src || r.w <= 0 || r.h <= 0)
		return;
	const unsigned stepX = (256u << 16) / r.w, stepY = (192u << 16) / r.h;
	for (int y = 0; y < r.h; y++) {
		if (r.y + y < 0 || r.y + y >= UI_H)
			continue;
		uint16_t *row = g_canvas + (r.y + y) * UI_STRIDE + r.x;
		const uint16_t *line = src + ((y * stepY + stepY / 2) >> 16) * 256;
		unsigned u = stepX / 2;
		for (int x = 0; x < r.w && r.x + x < UI_W; x++, u += stepX) {
			const uint16_t p = line[u >> 16];
			row[x] = (uint16_t)(((p & 0x7FE0) << 1) | (p & 31));
		}
	}
}

void ui_present()
{
	uint16_t *fb = gu_display_back_buffer();
	for (int y = 0; y < UI_H; y++)
		memcpy(fb + y * UI_STRIDE, g_canvas + y * UI_STRIDE, UI_W * sizeof(uint16_t));
	gu_display_flip();
	sceDisplayWaitVblankStart();
}

extern volatile int pspnds_running;

void ui_poll(UiInput *in)
{
	// Kept between screens, so a button that closed one never acts on the next.
	static unsigned before = ~0u;
	static int repeat = 0;
	static int minute = -1, battery = -1;
	static unsigned lastCheck = 0;
	SceCtrlData pad;
	sceCtrlReadBufferPositive(&pad, 1);
	unsigned held = pad.Buttons & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE | PSP_CTRL_SQUARE | PSP_CTRL_TRIANGLE |
		PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER | PSP_CTRL_START | PSP_CTRL_SELECT |
		PSP_CTRL_UP | PSP_CTRL_DOWN | PSP_CTRL_LEFT | PSP_CTRL_RIGHT);
	const int sx = (int)pad.Lx - 128, sy = (int)pad.Ly - 128;
	if (sy < -80 || sy > 80)
		held |= sy < 0 ? PSP_CTRL_UP : PSP_CTRL_DOWN;
	else if (sx < -80 || sx > 80)
		held |= sx < 0 ? PSP_CTRL_LEFT : PSP_CTRL_RIGHT;

	in->held = held;
	in->fresh = held & ~before;
	in->pressed = in->fresh;
	const unsigned repeats = PSP_CTRL_UP | PSP_CTRL_DOWN | PSP_CTRL_LEFT | PSP_CTRL_RIGHT | PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER;
	if (held && held == before) {
		if (++repeat >= 22) {
			in->pressed |= held & repeats;
			repeat = 18;
		}
	} else {
		repeat = 0;
	}
	before = held;

	in->tick = false;
	const unsigned now = sceKernelGetSystemTimeLow();
	if (minute < 0 || now - lastCheck > 1000000) {
		lastCheck = now;
		ScePspDateTime clock;
		const int m = sceRtcGetCurrentClockLocalTime(&clock) >= 0 ? clock.minute : 0;
		const int b = battery_percent();
		in->tick = m != minute || b != battery;
		minute = m;
		battery = b;
	}
	in->quit = !pspnds_running;
}
