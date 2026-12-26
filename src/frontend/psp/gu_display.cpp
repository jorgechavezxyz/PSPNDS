#include "gu_display.h"

#include <pspgu.h>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <string.h>

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272

static unsigned int __attribute__((aligned(16))) s_list[32768];
static uint16_t *s_draw = (uint16_t *)0x44000000;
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
	return s_draw;
}

bool gu_display_ready()
{
	return s_ready;
}

void gu_display_begin_frame()
{
	if (!s_ready)
		return;
	sceGuStart(GU_DIRECT, s_list);
	sceGuDrawBuffer(GU_PSM_5650, (void *)0, BUF_WIDTH);
	sceGuClearColor(0);
	sceGuClear(GU_COLOR_BUFFER_BIT);
	sceGuEnable(GU_TEXTURE_2D);
	s_inFrame = true;
}

void gu_display_draw_screen(const uint16_t *src, int dx, int dy)
{
	if (!s_ready || !s_inFrame || !src)
		return;

	sceKernelDcacheWritebackRange((void *)src, 256 * 192 * sizeof(uint16_t));
	sceGuTexMode(GU_PSM_5551, 0, 0, 0);
	sceGuTexImage(0, 256, 256, 256, src);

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

void gu_display_end_frame()
{
	if (!s_ready || !s_inFrame)
		return;
	sceGuFinish();
	sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
	s_inFrame = false;
}
