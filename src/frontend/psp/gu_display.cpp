#include "gu_display.h"

#include <pspgu.h>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <stdint.h>
#include <string.h>

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272

#define VRAM_UNCACHED 0x44000000u
#define FB_BYTES (BUF_WIDTH * SCR_HEIGHT * 2)

// A frame is one clear and a handful of sprites, well under 16 KB.
static unsigned int __attribute__((aligned(16))) s_list[4096];
// Offset of the buffer being drawn. The other one is on screen.
static unsigned int s_backOffset = FB_BYTES;
static unsigned int s_flipVcount = 0;
static bool s_ready = false;
static bool s_inFrame = false;

struct GuVertex {
	uint16_t u, v;
	int16_t x, y, z;
};

void gu_display_init()
{
	sceGuInit();
	sceGuStart(GU_DIRECT, s_list);
	sceGuDrawBuffer(GU_PSM_5650, (void *)0, BUF_WIDTH);
	sceGuDispBuffer(SCR_WIDTH, SCR_HEIGHT, (void *)0, BUF_WIDTH);
	sceGuOffset(2048 - (SCR_WIDTH / 2), 2048 - (SCR_HEIGHT / 2));
	sceGuViewport(2048, 2048, SCR_WIDTH, SCR_HEIGHT);
	sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT);
	sceGuEnable(GU_SCISSOR_TEST);
	sceGuDisable(GU_DEPTH_TEST);
	sceGuDisable(GU_BLEND);
	sceGuDisable(GU_CULL_FACE);
	sceGuTexMode(GU_PSM_5551, 0, 0, 0);
	sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
	sceGuTexFilter(GU_NEAREST, GU_NEAREST);
	sceGuTexWrap(GU_CLAMP, GU_CLAMP);
	sceGuEnable(GU_TEXTURE_2D);
	sceGuFinish();
	sceGuSync(0, 0);
	sceDisplayWaitVblankStart();
	sceGuDisplay(GU_TRUE);
	s_ready = true;
}

void gu_display_shutdown()
{
	if (!s_ready)
		return;
	sceGuDisplay(GU_FALSE);
	sceGuTerm();
	s_ready = false;
}

uint16_t *gu_display_framebuffer()
{
	return (uint16_t *)VRAM_UNCACHED;
}

bool gu_display_ready()
{
	return s_ready;
}

void gu_display_begin_frame()
{
	if (!s_ready)
		return;
	// The menus present buffer 0 themselves, so ask which buffer is on screen.
	void *shown = 0;
	int stride = 0, format = 0;
	sceDisplayGetFrameBuf(&shown, &stride, &format, PSP_DISPLAY_SETBUF_NEXTFRAME);
	s_backOffset = (((uintptr_t)shown & 0x001FFFFFu) == 0) ? FB_BYTES : 0;
	// The last flip lands at the next vblank. Only wait if it has not passed.
	if (sceDisplayGetVcount() == s_flipVcount)
		sceDisplayWaitVblankStart();
	sceGuStart(GU_DIRECT, s_list);
	sceGuDrawBufferList(GU_PSM_5650, (void *)(uintptr_t)s_backOffset, BUF_WIDTH);
	sceGuClearColor(0);
	sceGuClear(GU_COLOR_BUFFER_BIT);
	sceGuEnable(GU_TEXTURE_2D);
	s_inFrame = true;
}

static void draw_bound_screen(int dx, int dy)
{
	GuVertex *v = (GuVertex *)sceGuGetMemory(2 * sizeof(GuVertex));
	v[0].u = 0;
	v[0].v = 0;
	v[0].x = (int16_t)dx;
	v[0].y = (int16_t)dy;
	v[0].z = 0;
	v[1].u = 256;
	v[1].v = 192;
	v[1].x = (int16_t)(dx + 256);
	v[1].y = (int16_t)(dy + 192);
	v[1].z = 0;
	sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
	sceGuDisable(GU_ALPHA_TEST);
	sceGuDrawArray(GU_SPRITES,
		GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
		2, 0, v);
}

void gu_display_draw_screen(const uint16_t *src, int dx, int dy)
{
	if (!s_ready || !s_inFrame || !src)
		return;

	sceKernelDcacheWritebackRange((void *)src, 256 * 192 * sizeof(uint16_t));
	sceGuTexMode(GU_PSM_5551, 0, 0, 0);
	sceGuTexImage(0, 256, 256, 256, src);
	draw_bound_screen(dx, dy);
}

void gu_display_draw_vram(unsigned offset, int dx, int dy)
{
	if (!s_ready || !s_inFrame)
		return;

	sceGuTexMode(GU_PSM_8888, 0, 0, 0);
	sceGuTexImage(0, 256, 256, 256, (const void *)(uintptr_t)(0x04000000u + offset));
	sceGuTexFlush();
	draw_bound_screen(dx, dy);
}

void gu_display_restore_state()
{
	sceGuPixelMask(0);
	sceGuDisable(GU_STENCIL_TEST);
	sceGuDisable(GU_ALPHA_TEST);
	sceGuDisable(GU_DEPTH_TEST);
	sceGuDisable(GU_BLEND);
	sceGuDepthMask(GU_FALSE);
	sceGuDepthOffset(0);
	sceGuEnable(GU_TEXTURE_2D);
	sceGuTexMapMode(GU_TEXTURE_COORDS, 0, 0);
	sceGuTexScale(1.0f, 1.0f);
	sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
	sceGuTexWrap(GU_CLAMP, GU_CLAMP);
	sceGuOffset(2048 - (SCR_WIDTH / 2), 2048 - (SCR_HEIGHT / 2));
	sceGuViewport(2048, 2048, SCR_WIDTH, SCR_HEIGHT);
	sceGuScissor(0, 0, SCR_WIDTH, SCR_HEIGHT);
}

void gu_display_draw_sprite5551(const uint16_t *src, int texW, int texH, int dx, int dy, int w, int h)
{
	if (!s_ready || !s_inFrame || !src || texW <= 0 || texH <= 0 || w <= 0 || h <= 0)
		return;

	sceKernelDcacheWritebackRange((void *)src, texW * texH * sizeof(uint16_t));
	sceGuTexMode(GU_PSM_5551, 0, 0, 0);
	sceGuTexImage(0, texW, texH, texW, src);
	sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
	sceGuEnable(GU_ALPHA_TEST);
	sceGuAlphaFunc(GU_GREATER, 0, 0xFF);

	GuVertex *v = (GuVertex *)sceGuGetMemory(2 * sizeof(GuVertex));
	v[0].u = 0;
	v[0].v = 0;
	v[0].x = (int16_t)dx;
	v[0].y = (int16_t)dy;
	v[0].z = 0;
	v[1].u = (uint16_t)w;
	v[1].v = (uint16_t)h;
	v[1].x = (int16_t)(dx + w);
	v[1].y = (int16_t)(dy + h);
	v[1].z = 0;
	sceGuDrawArray(GU_SPRITES,
		GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
		2, 0, v);

	sceGuDisable(GU_ALPHA_TEST);
	sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGB);
}

unsigned gu_wait_us = 0;

void gu_display_wait()
{
	const unsigned start = sceKernelGetSystemTimeLow();
	sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
	gu_wait_us += sceKernelGetSystemTimeLow() - start;
}

void gu_display_end_frame()
{
	if (!s_ready || !s_inFrame)
		return;
	sceGuFinish();
	gu_display_wait();
	sceDisplaySetFrameBuf((void *)(uintptr_t)(VRAM_UNCACHED + s_backOffset), BUF_WIDTH,
		PSP_DISPLAY_PIXEL_FORMAT_565, PSP_DISPLAY_SETBUF_NEXTFRAME);
	s_flipVcount = sceDisplayGetVcount();
	s_inFrame = false;
}
