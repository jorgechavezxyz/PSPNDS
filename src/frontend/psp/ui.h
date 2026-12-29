#pragma once

#include "emu.h"
#include "rom_browser.h"

#include <stddef.h>
#include <stdint.h>

enum UiLayout {
	UI_LAYOUT_STACKED = 0,
	UI_LAYOUT_SWAPPED,
	UI_LAYOUT_TOP,
	UI_LAYOUT_BOTTOM
};

enum UiPauseResult {
	UI_PAUSE_RESUME = 1,
	UI_PAUSE_QUIT_LIST = 2,
	UI_PAUSE_EXIT = 3
};

struct UiConfig {
	int theme;
	int shell;
	int layout;
	int frameskip;
	int adaptive;
	int hud;
	int mute;
	int renderer3d; // PSPNDS_3D_*
	int renderer2d; // 1: composite on the PSP GPU
};

struct UiPlayState {
	int layout;
	int cursorX;
	int cursorY;
	int frames;
	int fps;
	size_t freeRam;
	int frameskip;
	int adaptive;
	int hud;
};

void ui_config_defaults(UiConfig *cfg);
void ui_config_load(UiConfig *cfg);
void ui_config_save(const UiConfig *cfg);

void ui_set_framebuffer(uint16_t *fb);
void ui_present();

int ui_run_browser(RomEntry *roms, int romCount, UiConfig *cfg);
void ui_draw_loading(const RomEntry *rom, const char *stage);
void ui_draw_message(const char *title, const char *detail);

int ui_run_pause(const PspNdsFrame &frame, UiPlayState *play, UiConfig *cfg, const char *gameTitle);
void ui_draw_play_overlay(const UiPlayState &play, const char *overlay);
