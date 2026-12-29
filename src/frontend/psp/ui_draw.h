#pragma once

#include "ui_config.h"
#include "rom_browser.h"

#include <stddef.h>
#include <stdint.h>

// Drawing and input shared by the menu screens. Everything is drawn into a canvas
// in RAM, which ui_present() shows.

enum { UI_STRIDE = 512, UI_W = 480, UI_H = 272 };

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
	PB_UPDOWN,
	PB_LEFTRIGHT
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
	uint16_t warn;
	int light;
};

extern uint16_t g_canvas[UI_STRIDE * UI_H];

uint16_t rgb565(unsigned r, unsigned g, unsigned b);
// t goes from 0 (all a) to 255 (all b).
uint16_t mix565(uint16_t a, uint16_t b, unsigned t);
Theme theme_of(int light);

void put_px(int x, int y, uint16_t color);
void fill_rect(int x, int y, int w, int h, uint16_t color);
void tint_rect(int x, int y, int w, int h, uint16_t color, unsigned t);
void hline(int x, int y, int w, uint16_t color);
void stroke_rect(int x, int y, int w, int h, uint16_t color);
void paper_bg(const Theme &th);

void draw_text(int x, int y, const char *text, uint16_t color, FontId font = FONT_UI);
int text_width(const char *text, FontId font = FONT_UI);
void draw_text_clip(int x, int y, int maxW, const char *text, uint16_t color, FontId font = FONT_UI);
void draw_text_right(int right, int y, const char *text, uint16_t color);
// dir: 0 up, 1 down, 2 left, 3 right. 7 pixels at most.
void draw_arrow(int x, int y, int dir, uint16_t color);
void draw_star(int x, int y, uint16_t color);
int draw_pill(int x, int y, const char *text, const Theme &th, bool on);
int pill_width(const char *text);
void draw_icon(const RomEntry &rom, int x, int y, int scale, const Theme &th);

// stars: how many favourites there are, or -1 to leave them out.
void draw_header(const Theme &th, const char *section, const char *cluster, bool favOn, int stars);
void draw_footer(const Theme &th, const Prompt *items, int count);
// A line of help just above the footer.
void draw_help(const Theme &th, const char *text);
void draw_band(int y, int w, const Theme &th);
int draw_prompt_btn(int x, int y, PromptBtn btn, const Theme &th);
int prompt_btn_width(PromptBtn btn);
// Name of a PSP button, or "-" for none.
const char *button_name(unsigned button);

// Shrinks or stretches a DS screen (256x192, BGR555) into a rectangle.
void blit_screen(const UiRect &r, const uint16_t *src);

void ui_present();

struct UiInput {
	unsigned held;
	unsigned pressed; // new presses, with repeats for the D-pad and L/R
	unsigned fresh;   // new presses only
	bool tick;        // the clock or battery changed
	bool quit;        // Home > Exit was chosen
};

// Waits for the next pad sample. The stick counts as the D-pad.
void ui_poll(UiInput *in);
