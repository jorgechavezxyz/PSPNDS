#pragma once

#include <stddef.h>
#include <stdint.h>

// Where the two DS screens go.
enum UiScreens {
	SCREENS_SIDE = 0,   // side by side, same size
	SCREENS_FOCUS,      // one large, one small
	SCREENS_SHARP,      // main screen at its real size, the other a little smaller
	SCREENS_STACK,      // top above bottom, like the DS
	SCREENS_CORNERS,    // both at real size, overlapping in the middle
	SCREENS_SINGLE,     // one screen, full height
	SCREENS_SINGLE_1X,  // one screen, real size
	SCREENS_STRETCH,    // one screen, whole display
	SCREENS_CUSTOM,
	SCREENS_COUNT
};

enum { UI_STICK_DPAD = 0, UI_STICK_STYLUS, UI_STICK_OFF, UI_STICK_COUNT };
enum { UI_POINTER_USED = 0, UI_POINTER_ALWAYS, UI_POINTER_OFF, UI_POINTER_COUNT };
enum { UI_STATUS_OFF = 0, UI_STATUS_SPEED, UI_STATUS_FULL, UI_STATUS_COUNT };

enum UiBind {
	BIND_A = 0, BIND_B, BIND_X, BIND_Y, BIND_L, BIND_R, BIND_START, BIND_SELECT,
	BIND_UP, BIND_DOWN, BIND_LEFT, BIND_RIGHT,
	BIND_DS_COUNT,
	BIND_STYLUS = BIND_DS_COUNT, // hold to move the stylus
	BIND_TOUCH,                  // touch while the stylus button is held
	BIND_TAP,                    // touch at any time
	BIND_SWAP,                   // swap the screens
	BIND_FAST,                   // hold to run without the speed limit
	BIND_COUNT
};

struct UiRect {
	int x, y, w, h; // w is 0 for a hidden screen
};

struct UiConfig {
	int theme;
	int shell;
	int screens;    // UiScreens
	int mainScreen; // 0: top, 1: touch
	int smooth;
	UiRect custom[2];
	int pointer;
	int status;
	int frameskip;  // most frames skipped in a row, 0 to 3
	int adaptive;   // skip only when running late
	int mute;
	int volume;     // percent
	int renderer3d; // PSPNDS_3D_*
	int renderer2d; // 1: composite on the PSP GPU
	unsigned options; // PSPNDS_OPT_*
	int stick;
	int stylusSpeed; // 1 to 10
	int deadZone;    // percent
	uint16_t bind[BIND_COUNT]; // PSP_CTRL_* bit, 0 for none
	char lastGame[128];
};

void ui_config_defaults(UiConfig *cfg);
void ui_config_default_binds(UiConfig *cfg);
void ui_config_default_custom(UiConfig *cfg);
void ui_config_load(UiConfig *cfg);
// Only writes when something changed since the last load or save.
void ui_config_save(const UiConfig *cfg);

// Places both screens: out[0] is the top one, out[1] the touch screen. needTouch
// brings the touch screen up in layouts that only show the other one.
void ui_place_screens(const UiConfig &cfg, bool needTouch, UiRect out[2]);
