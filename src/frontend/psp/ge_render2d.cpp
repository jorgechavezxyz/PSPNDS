// See ge_render2d.h.
//
// Target pixels are 8888. The alpha byte is the GE's stencil, and holds one flag:
// the pixel on top is a DS "second target", so a layer over it may blend.

#include "ge_render2d.h"
#include "gu_display.h"
#include "../../core/gpu2d_dirty.h"

#include <pspgu.h>
#include <pspkernel.h>
#include <malloc.h>
#include <string.h>

namespace {

const unsigned kScreenOffset[2] = { VRAM_2D_MAIN, VRAM_2D_TOUCH };
const unsigned kVramTexture = 0x04000000;
const int kFlag = 0xFF;
const int kPalettes = 32;
const int kMapRows = 256;
const int kListWords = 16 * 1024;
// The most one band can need, in words.
const int kListReserve = 8 * 1024;

struct Plane {
	uint8_t *row8;
	uint16_t *row16;
	uint8_t *scroll8; // kMapRows rows
	int first8, last8, first16, last16, firstScroll, lastScroll;
};

// The GE ignores the low address bits of a palette, so every pool is aligned.
struct __attribute__((aligned(64))) PalettePool {
	uint16_t raw[kPalettes][256];
	uint16_t clut[kPalettes][256];
	int current;
	int used; // this frame
	bool valid;
};

struct Band {
	int first, last; // lines
	Ge2dState state;
};

struct Engine {
	Plane plane[GE2D_PLANES];
	Band band[GE2D_HEIGHT];
	int bands;
};

struct Segment {
	int x0, x1;
	uint8_t mask; // bits 0-4 layers, 5 effects
};

struct Vertex {
	uint16_t u, v;
	int16_t x, y, z;
};
const int kVertexFormat = GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D;

struct FillVertex {
	uint32_t color;
	int16_t x, y, z, pad;
};
const int kFillFormat = GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D;

unsigned int __attribute__((aligned(64))) s_list[kListWords];
PalettePool s_palettes[2][2];
Engine s_engine[2];
uint16_t *s_native[2];
bool s_enabled = false;
bool s_screenReady = false;
bool s_displayHasCpuLines[2];

inline uint32_t Color555(uint32_t c)
{
	const uint32_t r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
	return ((r << 3) | (r >> 2)) | (((g << 3) | (g >> 2)) << 8) | (((b << 3) | (b >> 2)) << 16);
}

// A DS weight out of 16, as a gray GE factor.
inline uint32_t Weight(int n)
{
	const uint32_t w = (n >= 16) ? 255 : n * 16;
	return w | (w << 8) | (w << 16);
}

void OpenList()
{
	sceGuStart(GU_DIRECT, s_list);
	sceGuDisable(GU_DEPTH_TEST);
	sceGuDisable(GU_DITHER);
	sceGuDepthMask(GU_TRUE);
	sceGuPixelMask(0);
	sceGuTexFilter(GU_NEAREST, GU_NEAREST);
	sceGuTexWrap(GU_CLAMP, GU_CLAMP);
	sceGuTexEnvColor(0xFFFFFF);
	sceGuAlphaFunc(GU_GREATER, 0, 0xFF);
	sceGuScissor(0, 0, GE2D_WIDTH, GE2D_HEIGHT);
}

void CloseList()
{
	gu_display_restore_state();
	sceGuFinish();
	gu_display_wait();
}

void SetTarget(int display)
{
	sceGuDrawBufferList(GU_PSM_8888, (void *)(uintptr_t)kScreenOffset[display], GE2D_WIDTH);
}

void Fill(int y0, int y1, uint32_t color)
{
	FillVertex *v = (FillVertex *)sceGuGetMemory(2 * sizeof(FillVertex));
	memset(v, 0, 2 * sizeof(FillVertex));
	v[0].color = v[1].color = color;
	v[0].y = y0;
	v[1].x = GE2D_WIDTH;
	v[1].y = y1;
	sceGuDrawArray(GU_SPRITES, kFillFormat, 2, 0, v);
}

// Splits a line at the window edges and joins neighbours with the same mask.
int FindSegments(const Ge2dState &st, Segment *out)
{
	if (!st.windows) {
		out[0].x0 = 0;
		out[0].x1 = GE2D_WIDTH;
		out[0].mask = 0x3F;
		return 1;
	}
	int cut[6];
	int cuts = 0;
	cut[cuts++] = 0;
	for (int w = 0; w < 2; w++) {
		if (!(st.windows & (2 << w)))
			continue;
		// Past the edge, a wrapped window still shows its right column.
		const int left = st.winLeft[w], right = st.winRight[w];
		cut[cuts++] = left;
		cut[cuts++] = (left > right) ? right + 1 : right;
	}
	for (int i = 1; i < cuts; i++) {
		for (int j = i; j > 0 && cut[j] < cut[j - 1]; j--) {
			const int t = cut[j];
			cut[j] = cut[j - 1];
			cut[j - 1] = t;
		}
	}
	cut[cuts] = GE2D_WIDTH;
	int n = 0;
	for (int i = 0; i < cuts; i++) {
		const int x = cut[i];
		if (x >= cut[i + 1])
			continue;
		uint8_t mask = st.winMask[2];
		for (int w = 1; w >= 0; w--) {
			if (!(st.windows & (2 << w)))
				continue;
			const int left = st.winLeft[w], right = st.winRight[w];
			const bool inside = (left > right) ? (x >= left || x <= right) : (x >= left && x < right);
			if (inside)
				mask = st.winMask[w];
		}
		if (n && out[n - 1].mask == mask) {
			out[n - 1].x1 = cut[i + 1];
			continue;
		}
		out[n].x0 = x;
		out[n].x1 = cut[i + 1];
		out[n].mask = mask;
		n++;
	}
	return n;
}

struct Quads {
	Vertex *v;
	int count;
	void Draw() const { sceGuDrawArray(GU_SPRITES, kVertexFormat, count, 0, v); }
};

// Columns of 64 pixels, which suit the GE's small texture cache. up: the row that
// screen line 0 shows. Rows wrap at 256, so a band can need two pieces.
Quads MakeQuads(const Segment *seg, int segs, uint8_t want, uint8_t mask, int y0, int y1, int shift, int width, int up = 0)
{
	Quads q;
	const int start = (y0 + up) & (kMapRows - 1);
	const int wrap = y0 + kMapRows - start; // the first line past the wrap
	const int pieces = (wrap < y1) ? 2 : 1;
	q.v = (Vertex *)sceGuGetMemory(pieces * segs * 5 * 2 * sizeof(Vertex));
	q.count = 0;
	for (int i = 0; i < pieces * segs; i++) {
		const bool second = i >= segs;
		const int top = second ? wrap : y0;
		const int bottom = (pieces == 2 && !second) ? wrap : y1;
		const int row = second ? 0 : start;
		const Segment &s = seg[second ? i - segs : i];
		if ((s.mask & mask) != want)
			continue;
		int x0 = s.x0, x1 = s.x1;
		if (x0 + shift < 0)
			x0 = -shift;
		if (x1 + shift > width)
			x1 = width - shift;
		for (int x = x0; x < x1; ) {
			int end = (x & ~63) + 64;
			if (end > x1)
				end = x1;
			Vertex *v = q.v + q.count;
			v[0].u = x + shift;
			v[0].v = row;
			v[0].x = x;
			v[0].y = top;
			v[0].z = 0;
			v[1].u = end + shift;
			v[1].v = row + bottom - top;
			v[1].x = end;
			v[1].y = bottom;
			v[1].z = 0;
			q.count += 2;
			x = end;
		}
	}
	return q;
}

// How a pixel looks where it does not blend.
void SetPlain(const Ge2dState &st, bool brightness)
{
	sceGuDisable(GU_BLEND);
	if (!brightness) {
		sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
	} else if (st.effect == 2) {
		// c + (1 - c) * evy / 16
		sceGuTexFunc(GU_TFX_BLEND, GU_TCC_RGBA);
		sceGuColor(0xFF000000 | Weight(st.evy));
	} else {
		sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
		sceGuColor(0xFF000000 | Weight(16 - st.evy));
	}
}

// Draw only where the pixel below is (or is not) a second target, and leave the
// flag set to `flag`. The reference value is also what the GE writes.
void SetStencil(bool overTarget, bool flag)
{
	if (overTarget) {
		sceGuStencilFunc(GU_EQUAL, kFlag, 0xFF);
		sceGuStencilOp(GU_KEEP, GU_KEEP, flag ? GU_KEEP : GU_ZERO);
	} else {
		sceGuStencilFunc(GU_NOTEQUAL, kFlag, 0xFF);
		sceGuStencilOp(GU_KEEP, GU_KEEP, flag ? GU_REPLACE : GU_KEEP);
	}
}

void DrawBlended(const Ge2dState &st, const Ge2dLayer &layer, const Quads &q)
{
	sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
	if (layer.kind != Ge2dLayer::LAYER_3D) {
		sceGuEnable(GU_BLEND);
		sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, Weight(st.eva), Weight(st.evb));
		q.Draw();
		return;
	}
	// 3D blends by its own alpha. Opaque pixels are copied, so they stay exact.
	sceGuDisable(GU_BLEND);
	sceGuAlphaFunc(GU_GEQUAL, 0xF8, 0xFF);
	q.Draw();
	if (layer.blend) {
		sceGuEnable(GU_BLEND);
		sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
		// Skip 0 and opaque. The stencil flag cannot tell them apart when this
		// layer is a second target itself.
		sceGuAlphaFunc(GU_GREATER, 0, 0xFF);
		if (st.target2 & (1 << layer.id)) {
			for (int bit = 3; bit < 8; bit++) {
				// Alpha below 31 has a clear bit among 3-7: take the lowest one.
				const int low = ((1 << bit) - 1) & 0xF8;
				sceGuAlphaFunc(GU_EQUAL, low | 1, low | (1 << bit) | 1);
				q.Draw();
			}
		} else {
			q.Draw();
		}
	}
	sceGuAlphaFunc(GU_GREATER, 0, 0xFF);
}

void BindLayer(int engine, const Ge2dLayer &layer)
{
	const Plane &plane = s_engine[engine].plane[layer.plane];
	if (layer.kind == Ge2dLayer::LAYER_3D) {
		sceGuTexMode(GU_PSM_8888, 0, 0, 0);
		sceGuTexImage(0, 256, 256, 256, (void *)(kVramTexture + VRAM_3D_COLOR));
	} else if (layer.kind == Ge2dLayer::DIRECT) {
		sceGuTexMode(GU_PSM_5551, 0, 0, 0);
		sceGuTexImage(0, 512, 256, GE2D_STRIDE, plane.row16);
	} else {
		sceGuClutMode(GU_PSM_5551, 0, 0xFF, 0);
		sceGuClutLoad(256 / 16, s_palettes[engine][layer.plane >= GE2D_PLANE_OBJ].clut[layer.palette]);
		sceGuTexMode(GU_PSM_T8, 0, 0, 0);
		sceGuTexImage(0, 512, 256, GE2D_STRIDE, layer.scroll ? plane.scroll8 : plane.row8);
	}
	sceGuTexFlush();
}

void DrawLayer(int engine, const Band &band, const Ge2dLayer &layer, const Segment *seg, int segs)
{
	const Ge2dState &st = band.state;
	const uint8_t visible = 1 << layer.id;
	const bool flag = (st.target2 & visible) != 0;
	const bool anyTarget = st.target2 != 0;
	const int width = (layer.kind == Ge2dLayer::LAYER_3D) ? 256 : GE2D_STRIDE;
	BindLayer(engine, layer);

	for (int effects = 0; effects < 2; effects++) {
		const Quads q = MakeQuads(seg, segs, visible | (effects ? 0x20 : 0), visible | 0x20, band.first, band.last + 1, layer.shift, width, layer.up);
		if (!q.count)
			continue;
		const bool target1 = effects && (st.target1 & visible);
		const bool brightness = target1 && st.effect >= 2 && st.evy;
		const bool is3d = layer.kind == Ge2dLayer::LAYER_3D;
		// 3D and see-through sprites blend over any second target.
		bool blends = anyTarget && (is3d || layer.blend || (target1 && st.effect == 1));
		if (is3d && !layer.blend && !brightness)
			blends = false;

		if (!anyTarget) {
			sceGuDisable(GU_STENCIL_TEST);
			SetPlain(st, brightness);
			q.Draw();
			continue;
		}
		sceGuEnable(GU_STENCIL_TEST);
		if (!blends) {
			sceGuStencilFunc(GU_ALWAYS, flag ? kFlag : 0, 0xFF);
			sceGuStencilOp(GU_KEEP, GU_KEEP, GU_REPLACE);
			SetPlain(st, brightness);
			q.Draw();
			continue;
		}
		// Each pass must leave its pixels where the other one does not look.
		for (int pass = 0; pass < 2; pass++) {
			const bool over = (pass == 0) == flag;
			SetStencil(over, flag);
			if (over) {
				DrawBlended(st, layer, q);
			} else {
				SetPlain(st, brightness);
				q.Draw();
			}
		}
	}
}

void DrawBand(int engine, const Band &band)
{
	const Ge2dState &st = band.state;
	const int y0 = band.first, y1 = band.last + 1;
	SetTarget(st.display);

	if (st.cpu) {
		sceGuDisable(GU_BLEND);
		sceGuDisable(GU_ALPHA_TEST);
		sceGuDisable(GU_STENCIL_TEST);
		sceGuEnable(GU_TEXTURE_2D);
		sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
		sceGuTexMode(GU_PSM_5551, 0, 0, 0);
		sceGuTexImage(0, 256, 256, 256, s_native[st.display]);
		sceGuTexFlush();
		Segment all = { 0, GE2D_WIDTH, 0 };
		MakeQuads(&all, 1, 0, 0, y0, y1, 0, 256).Draw();
		return;
	}

	// Clear mode writes color and stencil with no tests.
	sceGuDisable(GU_TEXTURE_2D);
	sceGuSendCommandi(211, ((GU_COLOR_BUFFER_BIT | GU_STENCIL_BUFFER_BIT) << 8) | 1);
	Fill(y0, y1, Color555(st.backdrop) | ((st.target2 & (1 << GE2D_ID_BACKDROP)) ? (uint32_t)kFlag << 24 : 0));
	sceGuSendCommandi(211, 0);

	Segment seg[6];
	const int segs = FindSegments(st, seg);
	sceGuEnable(GU_TEXTURE_2D);
	sceGuEnable(GU_ALPHA_TEST);
	for (int i = 0; i < st.layerCount; i++)
		DrawLayer(engine, band, st.layer[i], seg, segs);

	if (st.masterMode) {
		sceGuDisable(GU_TEXTURE_2D);
		sceGuDisable(GU_ALPHA_TEST);
		sceGuDisable(GU_STENCIL_TEST);
		sceGuEnable(GU_BLEND);
		sceGuBlendFunc(GU_ADD, GU_FIX, GU_FIX, Weight(st.master), Weight(16 - st.master));
		Fill(y0, y1, (st.masterMode == 1) ? 0xFFFFFFFF : 0xFF000000);
	}
}

void WriteBack(Plane &p)
{
	if (p.last8 >= p.first8)
		sceKernelDcacheWritebackRange(p.row8 + p.first8 * GE2D_STRIDE, (p.last8 - p.first8 + 1) * GE2D_STRIDE);
	if (p.last16 >= p.first16)
		sceKernelDcacheWritebackRange(p.row16 + p.first16 * GE2D_STRIDE, (p.last16 - p.first16 + 1) * GE2D_STRIDE * 2);
	if (p.lastScroll >= p.firstScroll)
		sceKernelDcacheWritebackRange(p.scroll8 + p.firstScroll * GE2D_STRIDE, (p.lastScroll - p.firstScroll + 1) * GE2D_STRIDE);
}

void FreePlanes()
{
	for (int e = 0; e < 2; e++) {
		for (int i = 0; i < GE2D_PLANES; i++) {
			free(s_engine[e].plane[i].row8);
			free(s_engine[e].plane[i].row16);
			free(s_engine[e].plane[i].scroll8);
			s_engine[e].plane[i].scroll8 = NULL;
			s_engine[e].plane[i].row8 = NULL;
			s_engine[e].plane[i].row16 = NULL;
		}
	}
}

} // namespace

Ge2dDirty g_ge2dDirty = { 1, 1 };

void ge2d_note_all()
{
	Ge2dDirty &d = g_ge2dDirty;
	d.clock++;
	d.regs = d.vram = d.oam[0] = d.oam[1] = d.clock;
	for (int i = 0; i < 4; i++)
		d.palette[i] = d.clock;
	for (int i = 0; i < GE2D_VRAM_PAGES; i++)
		d.page[i] = d.clock;
	d.remapped = true;
}

void ge2d_set_enabled(bool enable)
{
	if (enable == s_enabled)
		return;
	s_enabled = enable;
	s_screenReady = false;
	memset(s_palettes, 0, sizeof(s_palettes));
	ge2d_note_all();
	if (!enable)
		FreePlanes();
}

bool ge2d_enabled()
{
	return s_enabled && gu_display_ready();
}

void ge2d_reset()
{
	s_screenReady = false;
	s_native[0] = s_native[1] = NULL;
}

void ge2d_begin_frame()
{
	g_ge2dDirty.frame++;
	for (int e = 0; e < 2; e++) {
		s_engine[e].bands = 0;
		for (int i = 0; i < GE2D_PLANES; i++) {
			Plane &p = s_engine[e].plane[i];
			p.first8 = p.first16 = GE2D_HEIGHT;
			p.last8 = p.last16 = p.lastScroll = -1;
			p.firstScroll = kMapRows;
		}
		s_palettes[e][0].used = s_palettes[e][1].used = 0;
		s_displayHasCpuLines[e] = false;
	}
}

uint8_t *ge2d_row8(int engine, int plane, int line)
{
	Plane &p = s_engine[engine].plane[plane];
	if (!p.row8)
		p.row8 = (uint8_t *)memalign(64, GE2D_STRIDE * GE2D_HEIGHT);
	if (!p.row8)
		return NULL;
	if (line < p.first8)
		p.first8 = line;
	if (line > p.last8)
		p.last8 = line;
	return p.row8 + line * GE2D_STRIDE;
}

uint16_t *ge2d_row16(int engine, int plane, int line)
{
	Plane &p = s_engine[engine].plane[plane];
	if (!p.row16)
		p.row16 = (uint16_t *)memalign(64, GE2D_STRIDE * GE2D_HEIGHT * 2);
	if (!p.row16)
		return NULL;
	if (line < p.first16)
		p.first16 = line;
	if (line > p.last16)
		p.last16 = line;
	return p.row16 + line * GE2D_STRIDE;
}

uint8_t *ge2d_scroll_row(int engine, int plane, int row)
{
	Plane &p = s_engine[engine].plane[plane];
	if (!p.scroll8)
		p.scroll8 = (uint8_t *)memalign(64, GE2D_STRIDE * kMapRows);
	if (!p.scroll8)
		return NULL;
	if (row < p.firstScroll)
		p.firstScroll = row;
	if (row > p.lastScroll)
		p.lastScroll = row;
	return p.scroll8 + row * GE2D_STRIDE;
}

int ge2d_palette(int engine, bool sprites, const uint16_t *colors)
{
	PalettePool &pool = s_palettes[engine][sprites];
	const uint32_t *now = (const uint32_t *)colors;
	if (pool.valid) {
		const uint32_t *old = (const uint32_t *)pool.raw[pool.current];
		// Color 0 is never drawn, and games change it for backdrop effects.
		uint32_t diff = (now[0] ^ old[0]) & 0xFFFF0000;
		for (int i = 1; i < 125; i += 4)
			diff |= (now[i] ^ old[i]) | (now[i + 1] ^ old[i + 1]) | (now[i + 2] ^ old[i + 2]) | (now[i + 3] ^ old[i + 3]);
		diff |= (now[125] ^ old[125]) | (now[126] ^ old[126]) | (now[127] ^ old[127]);
		if (!diff) {
			if (!pool.used)
				pool.used = 1;
			return pool.current;
		}
	}
	if (pool.used >= kPalettes)
		return -1;
	pool.used++;
	pool.valid = true;
	pool.current = (pool.current + 1) % kPalettes;
	uint32_t *raw = (uint32_t *)pool.raw[pool.current];
	uint32_t *clut = (uint32_t *)pool.clut[pool.current];
	for (int i = 0; i < 128; i++) {
		raw[i] = now[i];
		clut[i] = now[i] | 0x80008000;
	}
	clut[0] &= 0xFFFF0000;
	sceKernelDcacheWritebackRange(clut, 512);
	return pool.current;
}

void ge2d_line(int engine, int line, const Ge2dState &state)
{
	Engine &e = s_engine[engine];
	if (state.cpu)
		s_displayHasCpuLines[state.display] = true;
	if (e.bands) {
		Band &last = e.band[e.bands - 1];
		if (last.last == line - 1 && !memcmp(&last.state, &state, sizeof(state))) {
			last.last = line;
			return;
		}
	}
	if (e.bands == GE2D_HEIGHT)
		return;
	Band &b = e.band[e.bands++];
	b.first = b.last = line;
	b.state = state;
}

void ge2d_repeat_line(int engine, int line)
{
	Engine &e = s_engine[engine];
	e.band[e.bands - 1].last = line;
}

bool ge2d_display_complete(int display)
{
	return !s_displayHasCpuLines[display];
}

void ge2d_end_frame(uint16_t *const native[2])
{
	for (int d = 0; d < 2; d++) {
		s_native[d] = native[d];
		if (s_displayHasCpuLines[d])
			sceKernelDcacheWritebackRange(native[d], GE2D_WIDTH * GE2D_HEIGHT * 2);
	}
	for (int e = 0; e < 2; e++) {
		for (int i = 0; i < GE2D_PLANES; i++)
			WriteBack(s_engine[e].plane[i]);
	}
	OpenList();
	for (int e = 0; e < 2; e++) {
		for (int i = 0; i < s_engine[e].bands; i++) {
			DrawBand(e, s_engine[e].band[i]);
			if (sceGuCheckList() > (int)((kListWords - kListReserve) * sizeof(unsigned))) {
				CloseList();
				OpenList();
			}
		}
	}
	CloseList();
	s_screenReady = true;
}

unsigned ge2d_screen(int display)
{
	return (s_enabled && s_screenReady) ? kScreenOffset[display] : 0;
}

void ge2d_read_back()
{
	if (!s_enabled || !s_screenReady)
		return;
	// The GE makes the copy: some emulators only see its pictures that way.
	const size_t bytes = GE2D_WIDTH * GE2D_HEIGHT * 4;
	uint32_t *copy = (uint32_t *)memalign(64, bytes);
	if (!copy)
		return;
	for (int d = 0; d < 2; d++) {
		uint16_t *dst = s_native[d];
		if (!dst)
			continue;
		sceKernelDcacheWritebackInvalidateRange(copy, bytes);
		sceGuStart(GU_DIRECT, s_list);
		sceGuCopyImage(GU_PSM_8888, 0, 0, GE2D_WIDTH, GE2D_HEIGHT, GE2D_WIDTH, (void *)(uintptr_t)(kVramTexture + kScreenOffset[d]), 0, 0, GE2D_WIDTH, copy);
		sceGuTexSync();
		sceGuFinish();
		sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
		sceKernelDcacheInvalidateRange(copy, bytes);
		for (int i = 0; i < GE2D_WIDTH * GE2D_HEIGHT; i++) {
			const uint32_t c = copy[i];
			dst[i] = 0x8000 | ((c >> 3) & 31) | (((c >> 11) & 31) << 5) | (((c >> 19) & 31) << 10);
		}
	}
	free(copy);
}
