#pragma once

#include "emu.h"
#include "rom_browser.h"
#include "ui_config.h"

#define PSPNDS_VERSION "0.2.0"

enum UiPauseResult {
	UI_PAUSE_RESUME = 1,
	UI_PAUSE_QUIT_LIST,
	UI_PAUSE_RESET,
	UI_PAUSE_EXIT
};

// Index of the chosen game, or -1 to close the program.
int ui_run_browser(RomEntry *roms, int romCount, UiConfig *cfg);
void ui_draw_loading(const UiConfig &cfg, const RomEntry *rom, const char *stage);
// Shows an error until a button is pressed.
void ui_run_message(const UiConfig &cfg, const char *title, const char *detail);
int ui_run_pause(const PspNdsFrame &frame, UiConfig *cfg, const char *gameTitle);

// frame is the paused game, or null in the game list.
void ui_run_settings(UiConfig *cfg, const PspNdsFrame *frame);
bool ui_confirm(const UiConfig &cfg, const char *title, const char *detail, const char *yes);
const char *ui_screens_name(int screens);
void ui_step_screens(UiConfig *cfg, int dir);
// The paused game in its layout, darkened for a menu.
void ui_draw_paused_game(const UiConfig &cfg, const PspNdsFrame &frame);
