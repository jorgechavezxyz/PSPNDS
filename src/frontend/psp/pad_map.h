#pragma once

#include "emu.h"
#include "ui_config.h"

#include <pspctrl.h>

// Turns PSP buttons into DS buttons, the stylus and shortcuts.
struct PadState {
	float x, y;          // stylus, in touch screen pixels
	unsigned blocked;    // ignored until let go, after a menu for example
	unsigned before;
	unsigned lastUs;
	unsigned menuUs;     // how long Start+Select has been held
	unsigned idleUs;     // since the stylus was last used
	bool holding, used;  // the stylus button
	int tap;             // frames left of a tap on the stylus button
};

struct PadResult {
	PspNdsPad nds;
	bool stylus; // the stylus button is held, or the stylus moves or touches
	bool menu;
	bool swap;
	bool fast;
};

void pad_reset(PadState *s);
void pad_map(const UiConfig &cfg, const SceCtrlData &pad, unsigned nowUs, PadState *s, PadResult *out);
