#include "ui.h"
#include "ui_draw.h"
#include "vfpu_ops.h"

#include <pspctrl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// The blurred icon behind the marquee.
static uint16_t s_ambient[UI_STRIDE * UI_H] __attribute__((aligned(16)));

static void format_size(uint32_t size, char *out, size_t outSize)
{
	if (size >= 1024 * 1024)
		snprintf(out, outSize, "%u MB", (unsigned)((size + 512 * 1024) / (1024 * 1024)));
	else
		snprintf(out, outSize, "%u KB", (unsigned)((size + 1023) / 1024));
}

// ---- Favourites ----

static void load_favourites(RomEntry *roms, int romCount)
{
	for (int i = 0; i < romCount; i++)
		roms[i].favourite = false;
	FILE *f = fopen("pspnds-favourites.txt", "r");
	if (!f)
		f = fopen("ms0:/PSP/GAME/PSPNDS/pspnds-favourites.txt", "r");
	if (!f)
		return;
	char line[160];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		for (int i = 0; i < romCount; i++) {
			if (!strcasecmp(roms[i].name, line))
				roms[i].favourite = true;
		}
	}
	fclose(f);
}

static void save_favourites(const RomEntry *roms, int romCount)
{
	FILE *f = fopen("pspnds-favourites.txt", "w");
	if (!f)
		f = fopen("ms0:/PSP/GAME/PSPNDS/pspnds-favourites.txt", "w");
	if (!f)
		return;
	for (int i = 0; i < romCount; i++) {
		if (roms[i].favourite)
			fprintf(f, "%s\n", roms[i].name);
	}
	fclose(f);
}

// ---- Game list ----

struct GameList {
	RomEntry *roms;
	int romCount;
	bool favOnly;
	int selected;                // place in shown
	int count;                   // games shown
	int stars;
	short shown[PSPNDS_MAX_ROMS]; // indices into roms
};

static void refresh_list(GameList *list)
{
	list->count = 0;
	list->stars = 0;
	for (int i = 0; i < list->romCount; i++) {
		if (list->roms[i].favourite)
			list->stars++;
		if (!list->favOnly || list->roms[i].favourite)
			list->shown[list->count++] = (short)i;
	}
	if (list->selected >= list->count)
		list->selected = list->count ? list->count - 1 : 0;
}

static uint16_t icon_px(const RomEntry &rom, int x, int y, const Theme &th)
{
	const uint16_t p = rom.icon[y * 32 + x];
	return p ? p : th.bg;
}

// Fills the screen with the game's icon, blurred. Worked out for every other pixel.
static void draw_ambient(const RomEntry *rom, const Theme &th)
{
	if (!rom || !rom->hasIcon) {
		paper_bg(th);
		return;
	}
	for (int y = 0; y < UI_H; y += 2) {
		const int fy = y * 31 * 256 / (UI_H - 1);
		const int y0 = fy >> 8, y1 = y0 < 31 ? y0 + 1 : 31;
		uint16_t *row = g_canvas + y * UI_STRIDE;
		for (int x = 0; x < UI_W; x += 2) {
			const int fx = x * 31 * 256 / (UI_W - 1);
			const int x0 = fx >> 8, x1 = x0 < 31 ? x0 + 1 : 31;
			const uint16_t top = mix565(icon_px(*rom, x0, y0, th), icon_px(*rom, x1, y0, th), fx & 255);
			const uint16_t bottom = mix565(icon_px(*rom, x0, y1, th), icon_px(*rom, x1, y1, th), fx & 255);
			row[x] = row[x + 1] = mix565(th.bg, mix565(top, bottom, fy & 255), th.light ? 96 : 132);
		}
		memcpy(row + UI_STRIDE, row, UI_W * sizeof(uint16_t));
	}
	// Darker on the left, where the text is.
	for (int x = 0; x < 400; x += 8)
		tint_rect(x, 0, 8, UI_H, th.bg, 200 - x / 2);
}

static void draw_rows(const GameList &list, int first, int rows, int y0, int pitch, int width, const Theme &th, bool showSave)
{
	for (int i = first; i < first + rows && i < list.count; i++) {
		const RomEntry &rom = list.roms[list.shown[i]];
		const int y = y0 + (i - first) * pitch;
		const bool on = i == list.selected;
		if (on)
			draw_band(y, width, th);
		int right = width - 12;
		if (rom.favourite) {
			draw_star(right - 10, y + 3, th.accent);
			right -= 18;
		}
		if (showSave && rom.hasSave) {
			draw_text_right(right, y, "SAVE", th.dim);
			right -= 44;
		}
		draw_text_clip(20, y, right - 26, rom.title, on ? th.ink : th.dim);
	}
	if (first > 0)
		draw_arrow(width + 6, y0 + 2, 0, th.dim);
	if (first + rows < list.count)
		draw_arrow(width + 6, y0 + (rows - 1) * pitch + 8, 1, th.dim);
}

static int first_row(const GameList &list, int rows)
{
	int first = list.selected - rows / 2;
	if (first > list.count - rows)
		first = list.count - rows;
	return first < 0 ? 0 : first;
}

static void draw_empty(const GameList &list, const Theme &th)
{
	if (list.romCount) {
		draw_text(20, 90, "No favourites yet", th.ink, FONT_TITLE);
		draw_text(20, 122, "Press Square on a game to add it here.", th.dim);
		const Prompt hints[] = { { PB_SELECT, "All games" }, { PB_START, "Settings" }, { PB_CIRCLE, "Exit" } };
		draw_footer(th, hints, 3);
	} else {
		draw_text(20, 90, "No games found", th.ink, FONT_TITLE);
		draw_text(20, 122, "Put your .nds files in PSP/GAME/PSPNDS/ROMS on the memory stick,", th.dim);
		draw_text(20, 140, "then start PSPNDS again.", th.dim);
		const Prompt hints[] = { { PB_START, "Settings" }, { PB_CIRCLE, "Exit" } };
		draw_footer(th, hints, 2);
	}
}

// Returns where the text ends.
static int draw_details(const RomEntry &rom, int x, int y, const Theme &th)
{
	char text[24];
	format_size(rom.size, text, sizeof(text));
	draw_text(x, y, text, th.dim);
	const char *save = rom.hasSave ? "Save present" : "No save";
	x += text_width(text) + 12;
	draw_text(x, y, save, rom.hasSave ? th.good : th.dim);
	return x + text_width(save);
}

static void draw_list(const GameList &list, const UiConfig &cfg)
{
	const Theme th = theme_of(cfg.theme);
	const RomEntry *rom = list.count ? &list.roms[list.shown[list.selected]] : 0;
	const bool marquee = !cfg.shell;
	if (marquee && rom)
		memcpy(g_canvas, s_ambient, sizeof(g_canvas));
	else
		paper_bg(th);
	char cluster[32];
	if (list.count)
		snprintf(cluster, sizeof(cluster), "%d / %d", list.selected + 1, list.count);
	else
		cluster[0] = 0;
	draw_header(th, list.favOnly ? "Favourites" : 0, cluster, list.favOnly, list.stars);
	if (!rom) {
		draw_empty(list, th);
		return;
	}
	if (marquee) {
		draw_text_clip(20, 42, 292, rom->title, th.ink, FONT_TITLE);
		const int x = draw_details(*rom, 20, 68, th) + 12;
		draw_text_clip(x, 68, 312 - x, rom->publisher, th.dim);
		draw_rows(list, first_row(list, 7), 7, 94, 21, 300, th, false);
		draw_icon(*rom, 328, 70, 4, th);
	} else {
		draw_rows(list, first_row(list, 9), 9, 46, 22, 300, th, true);
		draw_icon(*rom, 332, 46, 4, th);
		draw_text_clip(332, 182, 140, rom->title, th.ink);
		draw_text_clip(332, 200, 140, rom->publisher, th.dim);
		draw_details(*rom, 332, 218, th);
	}
	const Prompt hints[] = {
		{ PB_CROSS, "Play" },
		{ PB_SQUARE, rom->favourite ? "Unstar" : "Star" },
		{ PB_LR, "Page" },
		{ PB_TRIANGLE, marquee ? "Shelf" : "Marquee" },
		{ PB_START, "Settings" }
	};
	draw_footer(th, hints, 5);
}

int ui_run_browser(RomEntry *roms, int romCount, UiConfig *cfg)
{
	static GameList list;
	list.roms = roms;
	list.romCount = romCount;
	list.selected = 0;
	load_favourites(roms, romCount);
	refresh_list(&list);
	for (int i = 0; i < list.count; i++) {
		if (!strcmp(roms[list.shown[i]].name, cfg->lastGame))
			list.selected = i;
	}
	if (!list.count && list.favOnly) {
		list.favOnly = false;
		refresh_list(&list);
	}

	bool draw = true;
	int ambientFor = -2, ambientTheme = -1;
	int still = 100; // polls since the selection moved
	while (1) {
		// The background follows once the selection rests, so scrolling stays quick.
		const int current = list.count ? list.shown[list.selected] : -1;
		if (!cfg->shell && still >= 6 && (ambientFor != current || ambientTheme != cfg->theme)) {
			draw_ambient(current >= 0 ? &roms[current] : 0, theme_of(cfg->theme));
			memcpy(s_ambient, g_canvas, sizeof(s_ambient));
			ambientFor = current;
			ambientTheme = cfg->theme;
			draw = true;
		}
		if (draw) {
			draw_list(list, *cfg);
			ui_present();
		}
		UiInput in;
		ui_poll(&in);
		draw = in.pressed || in.tick;
		still++;
		if (in.quit)
			return -1;
		if (list.count) {
			const int before = list.selected;
			if (in.pressed & (PSP_CTRL_DOWN | PSP_CTRL_RIGHT)) list.selected = (list.selected + 1) % list.count;
			if (in.pressed & (PSP_CTRL_UP | PSP_CTRL_LEFT)) list.selected = (list.selected + list.count - 1) % list.count;
			if (in.pressed & PSP_CTRL_RTRIGGER) list.selected = list.selected + 7 < list.count ? list.selected + 7 : list.count - 1;
			if (in.pressed & PSP_CTRL_LTRIGGER) list.selected = list.selected >= 7 ? list.selected - 7 : 0;
			if (list.selected != before)
				still = 0;
			if (in.fresh & PSP_CTRL_SQUARE) {
				RomEntry &rom = roms[list.shown[list.selected]];
				rom.favourite = !rom.favourite;
				save_favourites(roms, romCount);
				refresh_list(&list);
			}
			if ((in.fresh & PSP_CTRL_CROSS) && list.count) {
				const int chosen = list.shown[list.selected];
				snprintf(cfg->lastGame, sizeof(cfg->lastGame), "%s", roms[chosen].name);
				ui_config_save(cfg);
				return chosen;
			}
		}
		if (in.fresh & PSP_CTRL_TRIANGLE) {
			cfg->shell = !cfg->shell;
			ui_config_save(cfg);
		}
		if (in.fresh & PSP_CTRL_SELECT) {
			const int keep = list.count ? list.shown[list.selected] : -1;
			list.favOnly = !list.favOnly;
			list.selected = 0;
			refresh_list(&list);
			for (int i = 0; i < list.count; i++) {
				if (list.shown[i] == keep)
					list.selected = i;
			}
			still = 100;
		}
		if (in.fresh & PSP_CTRL_START) {
			ui_run_settings(cfg, 0);
			draw = true;
		}
		if (in.fresh & PSP_CTRL_CIRCLE) {
			if (ui_confirm(*cfg, "Exit PSPNDS?", "Back to the PSP's menu.", "Exit"))
				return -1;
			draw = true;
		}
	}
}

void ui_draw_loading(const UiConfig &cfg, const RomEntry *rom, const char *stage)
{
	const Theme th = theme_of(cfg.theme);
	draw_ambient(rom, th);
	tint_rect(0, 0, UI_W, UI_H, th.bg, 130);
	draw_header(th, 0, 0, false, -1);
	if (rom) {
		draw_icon(*rom, (UI_W - 64) / 2, 72, 2, th);
		int w = text_width(rom->title, FONT_TITLE);
		if (w > 440)
			w = 440;
		draw_text_clip((UI_W - w) / 2, 152, 440, rom->title, th.ink, FONT_TITLE);
	}
	draw_text((UI_W - text_width(stage)) / 2, 182, stage, th.dim);
	ui_present();
}

void ui_run_message(const UiConfig &cfg, const char *title, const char *detail)
{
	const Theme th = theme_of(cfg.theme);
	paper_bg(th);
	draw_header(th, 0, 0, false, -1);
	draw_text(20, 90, title, th.ink, FONT_TITLE);
	draw_text_clip(20, 122, 440, detail ? detail : "", th.dim);
	const Prompt hints[] = { { PB_CROSS, "Continue" } };
	draw_footer(th, hints, 1);
	ui_present();
	while (1) {
		UiInput in;
		ui_poll(&in);
		if (in.quit || (in.fresh & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE)))
			return;
	}
}

// ---- Pause menu ----

void ui_draw_paused_game(const UiConfig &cfg, const PspNdsFrame &frame)
{
	vfpu_clear16(g_canvas, 0, UI_STRIDE * UI_H);
	UiRect at[2];
	ui_place_screens(cfg, false, at);
	blit_screen(at[0], frame.top);
	blit_screen(at[1], frame.bottom);
	// Enough for the text to be readable over a white picture.
	tint_rect(0, 0, UI_W, UI_H, theme_of(cfg.theme).bg, 208);
}

enum { PAUSE_RESUME = 0, PAUSE_SCREENS, PAUSE_SWAP, PAUSE_SETTINGS, PAUSE_RESET, PAUSE_QUIT, PAUSE_EXIT, PAUSE_ROWS };

int ui_run_pause(const PspNdsFrame &frame, UiConfig *cfg, const char *gameTitle)
{
	static const char *const labels[PAUSE_ROWS] = {
		"Resume", "Layout", "Main screen", "Settings", "Reset game", "Quit to game list", "Exit PSPNDS"
	};
	static const char *const help[PAUSE_ROWS] = {
		"Back to the game.",
		"Where the two DS screens go.",
		"The one on the left, or the large one.",
		"Display, sound, speed, controls and more.",
		"Starts the game again. Speed settings apply from here.",
		"Pick another game.",
		"Back to the PSP's menu."
	};
	static const char *const lost = "Anything since your last save in the game will be lost.";
	int sel = 0;
	bool draw = true;
	while (1) {
		if (draw) {
			const Theme th = theme_of(cfg->theme);
			ui_draw_paused_game(*cfg, frame);
			draw_header(th, "Paused", 0, false, -1);
			draw_text_clip(20, 38, 440, gameTitle, th.dim);
			for (int i = 0; i < PAUSE_ROWS; i++) {
				const int y = 66 + i * 22;
				const bool on = i == sel;
				const char *value = i == PAUSE_SCREENS ? ui_screens_name(cfg->screens) :
					(i == PAUSE_SWAP ? (cfg->mainScreen ? "Touch" : "Top") : 0);
				if (on)
					draw_band(y, 300, th);
				draw_text(28, y, labels[i], on ? th.ink : th.dim);
				if (value) {
					draw_text_right(274, y, value, on ? th.ink : th.dim);
					if (on) {
						draw_arrow(262 - text_width(value), y + 5, 2, th.accent);
						draw_arrow(281, y + 5, 3, th.accent);
					}
				}
			}
			draw_help(th, help[sel]);
			const bool changes = sel == PAUSE_SCREENS || sel == PAUSE_SWAP;
			const Prompt hints[] = {
				{ PB_UPDOWN, "Move" },
				{ changes ? PB_LEFTRIGHT : PB_CROSS, changes ? "Change" : "Select" },
				{ PB_CIRCLE, "Resume" }
			};
			draw_footer(th, hints, 3);
			ui_present();
		}
		UiInput in;
		ui_poll(&in);
		draw = in.pressed || in.tick;
		if (in.quit)
			return UI_PAUSE_EXIT;
		if (in.pressed & PSP_CTRL_UP) sel = (sel + PAUSE_ROWS - 1) % PAUSE_ROWS;
		if (in.pressed & PSP_CTRL_DOWN) sel = (sel + 1) % PAUSE_ROWS;
		if (in.fresh & PSP_CTRL_CIRCLE)
			return UI_PAUSE_RESUME;
		if (in.pressed & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) {
			if (sel == PAUSE_SCREENS)
				ui_step_screens(cfg, (in.pressed & PSP_CTRL_LEFT) ? -1 : 1);
			else if (sel == PAUSE_SWAP)
				cfg->mainScreen ^= 1;
		}
		if (!(in.fresh & PSP_CTRL_CROSS))
			continue;
		switch (sel) {
		case PAUSE_RESUME: return UI_PAUSE_RESUME;
		case PAUSE_SCREENS: ui_step_screens(cfg, 1); break;
		case PAUSE_SWAP: cfg->mainScreen ^= 1; break;
		case PAUSE_SETTINGS: ui_run_settings(cfg, &frame); break;
		case PAUSE_RESET:
			if (ui_confirm(*cfg, "Reset the game?", lost, "Reset"))
				return UI_PAUSE_RESET;
			break;
		case PAUSE_QUIT:
			if (ui_confirm(*cfg, "Quit to the game list?", lost, "Quit"))
				return UI_PAUSE_QUIT_LIST;
			break;
		case PAUSE_EXIT:
			if (ui_confirm(*cfg, "Exit PSPNDS?", lost, "Exit"))
				return UI_PAUSE_EXIT;
			break;
		}
	}
}
