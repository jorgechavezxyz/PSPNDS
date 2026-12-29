#include "pad_map.h"

#include <math.h>
#include <string.h>

static const unsigned kPadButtons = PSP_CTRL_UP | PSP_CTRL_DOWN | PSP_CTRL_LEFT | PSP_CTRL_RIGHT;
static const unsigned kMenu = PSP_CTRL_START | PSP_CTRL_SELECT;

void pad_reset(PadState *s)
{
	memset(s, 0, sizeof(*s));
	s->x = 128.0f;
	s->y = 96.0f;
	s->blocked = ~0u;
	s->idleUs = ~0u;
}

static float limit(float v, float hi)
{
	return v < 0.0f ? 0.0f : (v > hi ? hi : v);
}

void pad_map(const UiConfig &cfg, const SceCtrlData &pad, unsigned nowUs, PadState *s, PadResult *out)
{
	memset(out, 0, sizeof(*out));
	// The stylus moves with real time, so it is as quick when the game runs slowly.
	unsigned us = s->lastUs ? nowUs - s->lastUs : 16667;
	s->lastUs = nowUs;
	if (us > 150000)
		us = 150000;
	const float frames = us / 16667.0f;

	s->blocked &= pad.Buttons;
	unsigned held = pad.Buttons & ~s->blocked;

	if ((held & kMenu) == kMenu) {
		s->menuUs += us;
		s->used = true;
		out->menu = s->menuUs >= 250000;
		held &= ~kMenu;
		if (out->menu)
			s->blocked |= kMenu;
	} else if (s->menuUs) {
		// Let go early: the other button must not reach the game.
		s->menuUs = 0;
		s->blocked |= pad.Buttons & kMenu;
		held &= ~kMenu;
	}

	const unsigned fresh = held & ~s->before;
	s->before = held;

	float dx = ((int)pad.Lx - 128) / 127.0f, dy = ((int)pad.Ly - 128) / 127.0f;
	const float dead = cfg.deadZone / 100.0f;
	const float size = sqrtf(dx * dx + dy * dy);
	if (size <= dead) {
		dx = dy = 0.0f;
	} else {
		// Slow near the center for precise taps.
		float push = (size - dead) / (1.0f - dead);
		if (push > 1.0f)
			push = 1.0f;
		dx = dx / size * push * push;
		dy = dy / size * push * push;
	}

	unsigned eaten = 0;
	const bool holding = (held & cfg.bind[BIND_STYLUS]) != 0;
	bool moves = holding || cfg.stick == UI_STICK_STYLUS;
	bool touch = false;
	if (holding) {
		if (!s->holding)
			s->used = false;
		eaten |= cfg.bind[BIND_STYLUS] | cfg.bind[BIND_TOUCH] | kPadButtons;
		if (held & kPadButtons) {
			dx += ((held & PSP_CTRL_RIGHT) ? 0.6f : 0.0f) - ((held & PSP_CTRL_LEFT) ? 0.6f : 0.0f);
			dy += ((held & PSP_CTRL_DOWN) ? 0.6f : 0.0f) - ((held & PSP_CTRL_UP) ? 0.6f : 0.0f);
		}
		touch = (held & cfg.bind[BIND_TOUCH]) != 0;
		if (dx != 0.0f || dy != 0.0f || (held & ~cfg.bind[BIND_STYLUS]))
			s->used = true;
	} else if (s->holding && !s->used && (~pad.Buttons & cfg.bind[BIND_STYLUS])) {
		s->tap = 4;
	}
	s->holding = holding;
	if (held & cfg.bind[BIND_TAP]) {
		eaten |= cfg.bind[BIND_TAP];
		touch = true;
	}
	if (moves) {
		const float speed = cfg.stylusSpeed * 1.2f * frames;
		s->x = limit(s->x + dx * speed, 255.0f);
		s->y = limit(s->y + dy * speed, 191.0f);
	}
	out->stylus = holding || touch || (moves && (dx != 0.0f || dy != 0.0f));

	if (cfg.bind[BIND_SWAP]) {
		out->swap = (fresh & cfg.bind[BIND_SWAP]) != 0;
		eaten |= cfg.bind[BIND_SWAP];
	}
	if (cfg.bind[BIND_FAST]) {
		out->fast = (held & cfg.bind[BIND_FAST]) != 0;
		eaten |= cfg.bind[BIND_FAST];
	}
	if (out->stylus)
		s->idleUs = 0;
	else if (s->idleUs < 0x7FFFFFFF)
		s->idleUs += us;

	bool ds[BIND_DS_COUNT];
	for (int i = 0; i < BIND_DS_COUNT; i++)
		ds[i] = (held & ~eaten & cfg.bind[i]) != 0 || (s->tap > 0 && cfg.bind[i] && cfg.bind[i] == cfg.bind[BIND_STYLUS]);
	if (s->tap > 0)
		s->tap--;
	PspNdsPad &nds = out->nds;
	const bool stick = cfg.stick == UI_STICK_DPAD && !holding;
	nds.a = ds[BIND_A];
	nds.b = ds[BIND_B];
	nds.x = ds[BIND_X];
	nds.y = ds[BIND_Y];
	nds.l = ds[BIND_L];
	nds.r = ds[BIND_R];
	nds.start = ds[BIND_START];
	nds.select = ds[BIND_SELECT];
	nds.up = ds[BIND_UP] || (stick && dy < -0.12f);
	nds.down = ds[BIND_DOWN] || (stick && dy > 0.12f);
	nds.left = ds[BIND_LEFT] || (stick && dx < -0.12f);
	nds.right = ds[BIND_RIGHT] || (stick && dx > 0.12f);
	nds.touch = touch;
	nds.touchX = (uint16_t)s->x;
	nds.touchY = (uint16_t)s->y;
}
