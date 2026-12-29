#include "ui.h"
#include "ui_draw.h"

#include <pspctrl.h>
#include <stdio.h>
#include <string.h>

enum Page { PAGE_MAIN = 0, PAGE_DISPLAY, PAGE_SOUND, PAGE_SPEED, PAGE_CONTROLS, PAGE_INTERFACE, PAGE_ABOUT, PAGE_BUTTONS, PAGE_CUSTOM };

enum RowId {
	ROW_DISPLAY = 0, ROW_SOUND, ROW_SPEED, ROW_CONTROLS, ROW_INTERFACE, ROW_ABOUT,
	ROW_SCREENS, ROW_MAIN_SCREEN, ROW_CUSTOM, ROW_SMOOTH, ROW_POINTER, ROW_STATUS,
	ROW_MUTE, ROW_VOLUME,
	ROW_ALL_OPTIONS, ROW_3D, ROW_2D, ROW_FRAMESKIP,
	ROW_OPT_JIT, ROW_OPT_UNITS, ROW_OPT_IDLE, ROW_OPT_STOPS, ROW_OPT_MEMORY, ROW_OPT_BIOS, ROW_OPT_LINES, ROW_OPT_WORKER,
	ROW_BUTTONS, ROW_STICK, ROW_STYLUS_SPEED, ROW_DEAD_ZONE, ROW_RESET_CONTROLS,
	ROW_THEME, ROW_BROWSER, ROW_RESET_ALL
};

struct Row {
	RowId id;
	const char *label;
	const char *help;
	int page; // opened by Cross, or 0
};

static const Row kMain[] = {
	{ ROW_DISPLAY, "Display", "Screen layouts, picture and what is shown over the game.", PAGE_DISPLAY },
	{ ROW_SOUND, "Sound", "Volume.", PAGE_SOUND },
	{ ROW_SPEED, "Speed", "Optimizations, renderers and frameskip.", PAGE_SPEED },
	{ ROW_CONTROLS, "Controls", "Button mapping, stick and stylus.", PAGE_CONTROLS },
	{ ROW_INTERFACE, "Interface", "How the menus look.", PAGE_INTERFACE },
	{ ROW_ABOUT, "About", "Version and credits.", PAGE_ABOUT },
};

static const Row kDisplay[] = {
	{ ROW_SCREENS, "Layout", "Where the two DS screens go.", 0 },
	{ ROW_MAIN_SCREEN, "Main screen", "The one on the left, or the large one.", 0 },
	{ ROW_CUSTOM, "Custom layout", "Move and size each screen yourself.", PAGE_CUSTOM },
	{ ROW_SMOOTH, "Scaling", "Smooth blends pixels. Screens at real size are always sharp.", 0 },
	{ ROW_POINTER, "Stylus pointer", "When the pointer is drawn.", 0 },
	{ ROW_STATUS, "Status line", "Speed, or speed with shown frames, battery and memory.", 0 },
};

static const Row kSound[] = {
	{ ROW_MUTE, "Sound", "", 0 },
	{ ROW_VOLUME, "Volume", "On top of the PSP's own volume buttons.", 0 },
};

static const Row kSpeed[] = {
	{ ROW_ALL_OPTIONS, "All optimizations", "Cross turns everything on. None of them changes how a game behaves.", 0 },
	{ ROW_FRAMESKIP, "Frameskip", "Auto only skips frames while the game runs late.", 0 },
	{ ROW_3D, "3D renderer", "PSP GPU is much faster. Software is closest to a real DS.", 0 },
	{ ROW_2D, "2D renderer", "PSP GPU is faster. Colors can be a step off.", 0 },
	{ ROW_OPT_JIT, "Compile game code", "Runs DS code as PSP code. Off is very slow. Applies when a game starts.", 0 },
	{ ROW_OPT_UNITS, "Link compiled code", "Runs whole stretches of code in one go. Applies when a game starts.", 0 },
	{ ROW_OPT_IDLE, "Skip waiting loops", "Jumps over loops that only wait. Applies when a game starts.", 0 },
	{ ROW_OPT_STOPS, "Fewer CPU switches", "Passes stops where nothing happens. Applies when a game starts.", 0 },
	{ ROW_OPT_MEMORY, "Fast memory", "Short paths for memory and copies. Applies when a game starts.", 0 },
	{ ROW_OPT_BIOS, "Compile BIOS code", "Speeds up interrupts. Applies when a game starts.", 0 },
	{ ROW_OPT_LINES, "Reuse still pictures", "Keeps 2D lines that did not change. Applies when a game starts.", 0 },
	{ ROW_OPT_WORKER, "Helper thread", "Uses the second processor where it can. Applies when a game starts.", 0 },
};

static const Row kControls[] = {
	{ ROW_BUTTONS, "Button mapping", "Choose the PSP button for each DS button and shortcut.", PAGE_BUTTONS },
	{ ROW_STICK, "Analog stick", "Holding the stylus button always lets the stick move the stylus.", 0 },
	{ ROW_STYLUS_SPEED, "Stylus speed", "", 0 },
	{ ROW_DEAD_ZONE, "Stick dead zone", "Raise this if the stick drifts.", 0 },
	{ ROW_RESET_CONTROLS, "Reset controls", "Back to the standard buttons and stick settings.", 0 },
};

static const Row kInterface[] = {
	{ ROW_THEME, "Theme", "", 0 },
	{ ROW_BROWSER, "Game list", "Triangle also switches this in the game list.", 0 },
	{ ROW_RESET_ALL, "Reset all settings", "Everything back to how PSPNDS came. Games and saves stay.", 0 },
};

struct PageInfo {
	const char *title;
	const Row *rows;
	int count;
};

static const PageInfo kPages[] = {
	{ "Settings", kMain, sizeof(kMain) / sizeof(Row) },
	{ "Display", kDisplay, sizeof(kDisplay) / sizeof(Row) },
	{ "Sound", kSound, sizeof(kSound) / sizeof(Row) },
	{ "Speed", kSpeed, sizeof(kSpeed) / sizeof(Row) },
	{ "Controls", kControls, sizeof(kControls) / sizeof(Row) },
	{ "Interface", kInterface, sizeof(kInterface) / sizeof(Row) },
};

static const char *const kScreens[SCREENS_COUNT] = {
	"Side by side", "Large and small", "Real size and small", "Stacked", "Corners, overlapping",
	"One screen", "One screen, real size", "One screen, stretched", "Custom"
};
static const char *const kStick[] = { "D-pad", "Stylus", "Off" };
static const char *const kPointer[] = { "While in use", "Always", "Never" };
static const char *const kStatus[] = { "Off", "Speed", "Details" };
static const char *const k3d[] = { "Off", "Software", "PSP GPU" };

const char *ui_screens_name(int screens)
{
	return kScreens[screens];
}

void ui_step_screens(UiConfig *cfg, int dir)
{
	cfg->screens = (cfg->screens + dir + SCREENS_COUNT) % SCREENS_COUNT;
}

static unsigned option_of(int id)
{
	switch (id) {
	case ROW_OPT_JIT: return PSPNDS_OPT_JIT;
	case ROW_OPT_UNITS: return PSPNDS_OPT_UNITS;
	case ROW_OPT_IDLE: return PSPNDS_OPT_IDLE;
	case ROW_OPT_STOPS: return PSPNDS_OPT_STOPS;
	case ROW_OPT_MEMORY: return PSPNDS_OPT_MEMORY;
	case ROW_OPT_BIOS: return PSPNDS_OPT_BIOS;
	case ROW_OPT_LINES: return PSPNDS_OPT_LINES;
	case ROW_OPT_WORKER: return PSPNDS_OPT_WORKER;
	default: return 0;
	}
}

// How many speed settings are not at their fastest. Frameskip is a matter of taste.
static int slow_settings(const UiConfig &cfg)
{
	int n = (cfg.renderer3d == PSPNDS_3D_SOFTWARE) + !cfg.renderer2d;
	for (unsigned off = PSPNDS_OPT_ALL & ~cfg.options; off; off &= off - 1)
		n++;
	return n;
}

static bool default_binds(const UiConfig &cfg)
{
	UiConfig standard;
	ui_config_default_binds(&standard);
	return !memcmp(standard.bind, cfg.bind, sizeof(cfg.bind));
}

static void frameskip_text(const UiConfig &cfg, char *out, size_t size)
{
	if (!cfg.frameskip)
		snprintf(out, size, "Off");
	else
		snprintf(out, size, cfg.adaptive ? "Auto, up to %d" : "Always %d", cfg.frameskip);
}

static void row_value(const UiConfig &cfg, int id, char *out, size_t size)
{
	out[0] = 0;
	char skip[24];
	if (option_of(id)) {
		snprintf(out, size, "%s", (cfg.options & option_of(id)) ? "On" : "Off");
		return;
	}
	switch (id) {
	case ROW_DISPLAY:
		snprintf(out, size, "%s, %s", kScreens[cfg.screens], cfg.smooth ? "smooth" : "sharp");
		break;
	case ROW_SOUND:
		if (cfg.mute)
			snprintf(out, size, "Off");
		else
			snprintf(out, size, "Volume %d", cfg.volume);
		break;
	case ROW_SPEED:
		frameskip_text(cfg, skip, sizeof(skip));
		if (slow_settings(cfg))
			snprintf(out, size, "%d optimizations off, skip %s", slow_settings(cfg), skip);
		else
			snprintf(out, size, "All optimizations, skip %s", skip);
		break;
	case ROW_CONTROLS:
		snprintf(out, size, "%s buttons, stick: %s", default_binds(cfg) ? "Standard" : "Own", kStick[cfg.stick]);
		break;
	case ROW_INTERFACE:
		snprintf(out, size, "%s, %s", cfg.theme ? "Light" : "Dark", cfg.shell ? "Shelf" : "Marquee");
		break;
	case ROW_ABOUT: snprintf(out, size, "Version " PSPNDS_VERSION); break;
	case ROW_SCREENS: snprintf(out, size, "%s", kScreens[cfg.screens]); break;
	case ROW_MAIN_SCREEN: snprintf(out, size, "%s", cfg.mainScreen ? "Touch" : "Top"); break;
	case ROW_SMOOTH: snprintf(out, size, "%s", cfg.smooth ? "Smooth" : "Sharp"); break;
	case ROW_POINTER: snprintf(out, size, "%s", kPointer[cfg.pointer]); break;
	case ROW_STATUS: snprintf(out, size, "%s", kStatus[cfg.status]); break;
	case ROW_MUTE: snprintf(out, size, "%s", cfg.mute ? "Off" : "On"); break;
	case ROW_VOLUME: snprintf(out, size, "%d%%", cfg.volume); break;
	case ROW_ALL_OPTIONS:
		if (slow_settings(cfg))
			snprintf(out, size, "%d off", slow_settings(cfg));
		else
			snprintf(out, size, "On");
		break;
	case ROW_3D: snprintf(out, size, "%s", k3d[cfg.renderer3d]); break;
	case ROW_2D: snprintf(out, size, "%s", cfg.renderer2d ? "PSP GPU" : "Software"); break;
	case ROW_FRAMESKIP: frameskip_text(cfg, out, size); break;
	case ROW_BUTTONS: snprintf(out, size, "%s", default_binds(cfg) ? "Standard" : "Own"); break;
	case ROW_STICK: snprintf(out, size, "%s", kStick[cfg.stick]); break;
	case ROW_STYLUS_SPEED: snprintf(out, size, "%d", cfg.stylusSpeed); break;
	case ROW_DEAD_ZONE: snprintf(out, size, "%d%%", cfg.deadZone); break;
	case ROW_THEME: snprintf(out, size, "%s", cfg.theme ? "Light" : "Dark"); break;
	case ROW_BROWSER: snprintf(out, size, "%s", cfg.shell ? "Shelf" : "Marquee"); break;
	default: break;
	}
}

static int step(int v, int dir, int by, int lo, int hi)
{
	v += dir * by;
	return v < lo ? lo : (v > hi ? hi : v);
}

// Off, auto 1 to 3, always 1 to 3.
static void step_frameskip(UiConfig *cfg, int dir)
{
	int n = cfg->frameskip ? cfg->frameskip + (cfg->adaptive ? 0 : 3) : 0;
	n = (n + dir + 7) % 7;
	cfg->adaptive = n <= 3;
	cfg->frameskip = n > 3 ? n - 3 : n;
}

static bool is_action(int id)
{
	return id == ROW_ALL_OPTIONS || id == ROW_RESET_CONTROLS || id == ROW_RESET_ALL;
}

static void change_row(UiConfig *cfg, int id, int dir)
{
	if (option_of(id)) {
		cfg->options ^= option_of(id);
		return;
	}
	switch (id) {
	case ROW_SCREENS: ui_step_screens(cfg, dir); break;
	case ROW_MAIN_SCREEN: cfg->mainScreen ^= 1; break;
	case ROW_SMOOTH: cfg->smooth ^= 1; break;
	case ROW_POINTER: cfg->pointer = (cfg->pointer + dir + UI_POINTER_COUNT) % UI_POINTER_COUNT; break;
	case ROW_STATUS: cfg->status = (cfg->status + dir + UI_STATUS_COUNT) % UI_STATUS_COUNT; break;
	case ROW_MUTE: cfg->mute ^= 1; break;
	case ROW_VOLUME: cfg->volume = step(cfg->volume, dir, 5, 0, 100); break;
	case ROW_3D: cfg->renderer3d = (cfg->renderer3d + dir + 3) % 3; break;
	case ROW_2D: cfg->renderer2d ^= 1; break;
	case ROW_FRAMESKIP: step_frameskip(cfg, dir); break;
	case ROW_STICK: cfg->stick = (cfg->stick + dir + UI_STICK_COUNT) % UI_STICK_COUNT; break;
	case ROW_STYLUS_SPEED: cfg->stylusSpeed = step(cfg->stylusSpeed, dir, 1, 1, 10); break;
	case ROW_DEAD_ZONE: cfg->deadZone = step(cfg->deadZone, dir, 5, 5, 70); break;
	case ROW_THEME: cfg->theme ^= 1; break;
	case ROW_BROWSER: cfg->shell ^= 1; break;
	default: break;
	}
}

static void run_action(UiConfig *cfg, int id)
{
	if (id == ROW_ALL_OPTIONS) {
		cfg->options = PSPNDS_OPT_ALL;
		cfg->renderer3d = PSPNDS_3D_GE;
		cfg->renderer2d = 1;
	} else if (id == ROW_RESET_CONTROLS) {
		if (ui_confirm(*cfg, "Reset controls?", "Your own button mapping will be lost.", "Reset")) {
			UiConfig standard;
			ui_config_defaults(&standard);
			memcpy(cfg->bind, standard.bind, sizeof(cfg->bind));
			cfg->stick = standard.stick;
			cfg->stylusSpeed = standard.stylusSpeed;
			cfg->deadZone = standard.deadZone;
		}
	} else if (id == ROW_RESET_ALL) {
		if (ui_confirm(*cfg, "Reset all settings?", "Games, saves and favourites stay.", "Reset")) {
			UiConfig standard;
			ui_config_defaults(&standard);
			memcpy(standard.lastGame, cfg->lastGame, sizeof(standard.lastGame));
			*cfg = standard;
		}
	}
}

// A small PSP display with both screens where the layout puts them.
static void draw_layout_preview(const UiConfig &cfg, const PspNdsFrame *frame, const Theme &th, int x, int y)
{
	const int scale = 4;
	fill_rect(x - 1, y - 1, UI_W / scale + 2, UI_H / scale + 2, th.line);
	fill_rect(x, y, UI_W / scale, UI_H / scale, rgb565(0, 0, 0));
	UiRect at[2];
	ui_place_screens(cfg, false, at);
	for (int i = 0; i < 2; i++) {
		UiRect r = at[i];
		if (!r.w)
			continue;
		r.x = x + r.x / scale;
		r.y = y + r.y / scale;
		r.w /= scale;
		r.h /= scale;
		if (frame) {
			blit_screen(r, i ? frame->bottom : frame->top);
			continue;
		}
		fill_rect(r.x, r.y, r.w, r.h, i ? th.accent : th.dim);
		stroke_rect(r.x, r.y, r.w, r.h, rgb565(0, 0, 0));
		const char *name = i ? "Touch" : "Top";
		if (r.w >= text_width(name) && r.h >= 14)
			draw_text(r.x + (r.w - text_width(name)) / 2, r.y + (r.h - 16) / 2, name, rgb565(8, 8, 10));
	}
}

static void draw_behind(const UiConfig &cfg, const PspNdsFrame *frame)
{
	const Theme th = theme_of(cfg.theme);
	if (frame) {
		ui_draw_paused_game(cfg, *frame);
		tint_rect(0, 0, UI_W, UI_H, th.bg, 60);
	} else {
		paper_bg(th);
	}
}

static const int kRowsShown = 8;

static void draw_page(const UiConfig &cfg, const PspNdsFrame *frame, int page, int sel)
{
	const Theme th = theme_of(cfg.theme);
	const PageInfo &info = kPages[page];
	draw_behind(cfg, frame);
	draw_header(th, info.title, 0, false, -1);
	const bool preview = page == PAGE_DISPLAY;
	const int width = preview ? 336 : 462;
	const int right = width - 20;
	int first = sel - kRowsShown / 2;
	if (first > info.count - kRowsShown)
		first = info.count - kRowsShown;
	if (first < 0)
		first = 0;
	const int y0 = 54;
	for (int i = first; i < info.count && i < first + kRowsShown; i++) {
		const Row &row = info.rows[i];
		const int y = y0 + (i - first) * 21;
		const bool on = i == sel;
		if (on)
			draw_band(y, width, th);
		draw_text(28, y, row.label, on ? th.ink : th.dim);
		char value[64];
		row_value(cfg, row.id, value, sizeof(value));
		const bool off = option_of(row.id) && !(cfg.options & option_of(row.id));
		const uint16_t color = off ? th.warn : (on ? th.ink : th.dim);
		draw_text_right(right - 12, y, value, color);
		if (row.page)
			draw_arrow(right - 5, y + 5, 3, color);
		else if (on && !is_action(row.id)) {
			draw_arrow(right - 24 - text_width(value), y + 5, 2, th.accent);
			draw_arrow(right - 4, y + 5, 3, th.accent);
		}
	}
	if (first > 0)
		draw_arrow(467, y0 - 2, 0, th.dim);
	if (first + kRowsShown < info.count)
		draw_arrow(467, y0 + kRowsShown * 21 - 12, 1, th.dim);
	if (preview)
		draw_layout_preview(cfg, frame, th, 346, 56);
	draw_help(th, info.rows[sel].help);

	const Row &row = info.rows[sel];
	Prompt hints[4];
	int n = 0;
	hints[n].btn = PB_UPDOWN; hints[n++].label = "Move";
	if (row.page || is_action(row.id)) {
		hints[n].btn = PB_CROSS; hints[n++].label = row.page ? "Open" : "Select";
	} else {
		hints[n].btn = PB_LEFTRIGHT; hints[n++].label = "Change";
	}
	hints[n].btn = PB_CIRCLE; hints[n++].label = "Back";
	draw_footer(th, hints, n);
}

static void draw_about(const UiConfig &cfg, const PspNdsFrame *frame)
{
	const Theme th = theme_of(cfg.theme);
	draw_behind(cfg, frame);
	draw_header(th, "About", 0, false, -1);
	draw_text(20, 54, "PSPNDS " PSPNDS_VERSION, th.ink, FONT_HD);
	draw_text(20, 82, "Nintendo DS emulator for PSP, built on DeSmuME.", th.dim);
	draw_text(20, 102, "Compiler based on Xiro's DeSmuME for PSP.", th.dim);
	draw_text(20, 122, "Menus inspired by GBAdhoc.", th.dim);
	draw_text(20, 150, "github.com/jorgechavezxyz/PSPNDS", th.accent);
	const Prompt back[] = { { PB_CIRCLE, "Back" } };
	draw_footer(th, back, 1);
}

static void run_about(const UiConfig &cfg, const PspNdsFrame *frame)
{
	bool draw = true;
	while (1) {
		if (draw) {
			draw_about(cfg, frame);
			ui_present();
		}
		UiInput in;
		ui_poll(&in);
		draw = in.tick;
		if (in.quit || (in.fresh & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS)))
			return;
	}
}

// ---- Button mapping ----

struct BindRow {
	const char *label;
	const char *help;
};

static const BindRow kBinds[BIND_COUNT] = {
	{ "A", "" }, { "B", "" }, { "X", "" }, { "Y", "" }, { "L", "" }, { "R", "" }, { "Start", "" },
	{ "Select", "On the stylus button too: tap it for Select, hold it for the stylus." },
	{ "Up", "" }, { "Down", "" }, { "Left", "" }, { "Right", "" },
	{ "Stylus", "Hold it, then move the stylus with the stick or D-pad." },
	{ "Touch", "Touches the screen while the stylus button is held." },
	{ "Quick touch", "Touches at any time. Good with the stick set to Stylus." },
	{ "Swap screens", "Makes the other screen the main one." },
	{ "Fast-forward", "Hold it to run without the speed limit, with no sound." },
};

enum { BIND_ROWS = BIND_COUNT + 1 }; // and the reset row

static void draw_buttons(const UiConfig &cfg, const PspNdsFrame *frame, int sel, bool waiting)
{
	const Theme th = theme_of(cfg.theme);
	draw_behind(cfg, frame);
	draw_header(th, "Buttons", 0, false, -1);
	draw_text(20, 36, "DS BUTTONS", th.accent);
	draw_text(250, 36, "SHORTCUTS", th.accent);
	for (int i = 0; i < BIND_ROWS; i++) {
		const bool left = i < BIND_DS_COUNT;
		const int x = left ? 20 : 250;
		const int w = left ? 200 : 210;
		const int y = 52 + (left ? i * 14 : (i - BIND_DS_COUNT) * 20);
		const bool on = i == sel;
		if (on) {
			tint_rect(x - 6, y, w + 6, 16, th.sel, th.light ? 170 : 220);
			fill_rect(x - 9, y, 3, 16, th.ink);
		}
		const uint16_t color = on ? th.ink : th.dim;
		if (i == BIND_COUNT) {
			draw_text(x, y, "Reset to standard", color);
			continue;
		}
		draw_text(x, y, kBinds[i].label, color);
		const char *name = (on && waiting) ? "press a button" : button_name(cfg.bind[i]);
		draw_text_right(x + w - 6, y, name, (on && waiting) ? th.accent : (cfg.bind[i] ? th.ink : th.dim));
	}
	if (waiting) {
		const Prompt hints[] = { { PB_NONE, "Press the PSP button to use" } };
		draw_footer(th, hints, 1);
		return;
	}
	draw_help(th, sel < BIND_COUNT ? kBinds[sel].help : "Buttons only. The stick settings stay.");
	const Prompt hints[] = { { PB_CROSS, "Change" }, { PB_SQUARE, "None" }, { PB_TRIANGLE, "Standard" }, { PB_CIRCLE, "Back" } };
	draw_footer(th, hints, 4);
}

// Gives a DS button its PSP button. Another DS button that had it gets the old one.
static void set_bind(UiConfig *cfg, int which, unsigned button)
{
	if (button && which < BIND_DS_COUNT) {
		for (int i = 0; i < BIND_DS_COUNT; i++) {
			if (i != which && cfg->bind[i] == button)
				cfg->bind[i] = cfg->bind[which];
		}
	}
	cfg->bind[which] = (uint16_t)button;
}

static void run_buttons(UiConfig *cfg, const PspNdsFrame *frame)
{
	int sel = 0;
	bool waiting = false, draw = true;
	while (1) {
		if (draw) {
			draw_buttons(*cfg, frame, sel, waiting);
			ui_present();
		}
		UiInput in;
		ui_poll(&in);
		draw = in.pressed || in.tick;
		if (in.quit)
			return;
		if (waiting) {
			if (in.fresh) {
				set_bind(cfg, sel, in.fresh & (0u - in.fresh));
				waiting = false;
			}
			continue;
		}
		const int start = sel < BIND_DS_COUNT ? 0 : BIND_DS_COUNT;
		const int count = sel < BIND_DS_COUNT ? BIND_DS_COUNT : BIND_ROWS - BIND_DS_COUNT;
		if (in.pressed & PSP_CTRL_UP)
			sel = start + (sel - start + count - 1) % count;
		if (in.pressed & PSP_CTRL_DOWN)
			sel = start + (sel - start + 1) % count;
		if (in.fresh & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) {
			if (start)
				sel = (sel - BIND_DS_COUNT) * 20 / 14;
			else
				sel = BIND_DS_COUNT + (sel * 14 / 20 < BIND_ROWS - BIND_DS_COUNT ? sel * 14 / 20 : BIND_ROWS - BIND_DS_COUNT - 1);
		}
		if (in.fresh & PSP_CTRL_CIRCLE)
			return;
		if (sel == BIND_COUNT) {
			if (in.fresh & PSP_CTRL_CROSS)
				ui_config_default_binds(cfg);
			continue;
		}
		if (in.fresh & PSP_CTRL_CROSS) {
			waiting = true;
		} else if (in.fresh & PSP_CTRL_SQUARE) {
			cfg->bind[sel] = 0;
		} else if (in.fresh & PSP_CTRL_TRIANGLE) {
			UiConfig standard;
			ui_config_default_binds(&standard);
			set_bind(cfg, sel, standard.bind[sel]);
		}
	}
}

// ---- Custom layout ----

static void draw_custom(const UiConfig &cfg, const PspNdsFrame *frame, int which)
{
	const Theme th = theme_of(0);
	fill_rect(0, 0, UI_W, UI_H, rgb565(0, 0, 0));
	for (int i = 0; i < 2; i++) {
		const UiRect &r = cfg.custom[i];
		if (frame) {
			blit_screen(r, i ? frame->bottom : frame->top);
		} else {
			fill_rect(r.x, r.y, r.w, r.h, i ? rgb565(36, 66, 96) : rgb565(60, 60, 68));
			draw_text(r.x + 8, r.y + 6, i ? "Touch screen" : "Top screen", th.ink);
		}
	}
	const UiRect &r = cfg.custom[which];
	stroke_rect(r.x, r.y, r.w, r.h, th.accent);
	stroke_rect(r.x + 1, r.y + 1, r.w - 2, r.h - 2, th.accent);
	char text[64];
	snprintf(text, sizeof(text), "%s  %d x %d%s", which ? "Touch" : "Top", r.w, r.h, r.w == 256 ? "  real size" : "");
	const int w = text_width(text) + 16;
	const int y = r.y + r.h / 2 - 10;
	const int x = r.x + (r.w - w) / 2;
	tint_rect(x, y, w, 20, th.bg, 220);
	draw_text(x + 8, y + 2, text, th.ink);
	const Prompt hints[] = {
		{ PB_DPAD, "Move" }, { PB_LR, "Size" }, { PB_SQUARE, "Other screen" },
		{ PB_TRIANGLE, "Reset" }, { PB_CROSS, "Done" }, { PB_CIRCLE, "Cancel" }
	};
	draw_footer(th, hints, 6);
}

static void run_custom(UiConfig *cfg, const PspNdsFrame *frame)
{
	const UiConfig old = *cfg;
	int which = 0;
	bool draw = true;
	while (1) {
		if (draw) {
			draw_custom(*cfg, frame, which);
			ui_present();
		}
		UiInput in;
		ui_poll(&in);
		draw = in.pressed != 0;
		if (in.quit)
			return;
		UiRect &r = cfg->custom[which];
		const int by = in.fresh ? 1 : 4;
		if (in.pressed & PSP_CTRL_LTRIGGER) r.w = step(r.w, -1, 8, 64, 360);
		if (in.pressed & PSP_CTRL_RTRIGGER) r.w = step(r.w, 1, 8, 64, 360);
		r.h = r.w * 3 / 4;
		if (in.pressed & PSP_CTRL_LEFT) r.x -= by;
		if (in.pressed & PSP_CTRL_RIGHT) r.x += by;
		if (in.pressed & PSP_CTRL_UP) r.y -= by;
		if (in.pressed & PSP_CTRL_DOWN) r.y += by;
		r.x = step(r.x, 0, 0, 0, UI_W - r.w);
		r.y = step(r.y, 0, 0, 0, UI_H - r.h);
		if (in.fresh & PSP_CTRL_SQUARE)
			which ^= 1;
		if (in.fresh & PSP_CTRL_TRIANGLE)
			ui_config_default_custom(cfg);
		if (in.fresh & PSP_CTRL_CROSS) {
			cfg->screens = SCREENS_CUSTOM;
			return;
		}
		if (in.fresh & PSP_CTRL_CIRCLE) {
			*cfg = old;
			return;
		}
	}
}

static void run_page(UiConfig *cfg, const PspNdsFrame *frame, int page)
{
	const PageInfo &info = kPages[page];
	int sel = 0;
	bool draw = true;
	while (1) {
		if (draw) {
			draw_page(*cfg, frame, page, sel);
			ui_present();
		}
		UiInput in;
		ui_poll(&in);
		draw = in.pressed || in.tick;
		if (in.quit || (in.fresh & PSP_CTRL_CIRCLE) || (page == PAGE_MAIN && (in.fresh & PSP_CTRL_START)))
			return;
		if (in.pressed & PSP_CTRL_UP) sel = (sel + info.count - 1) % info.count;
		if (in.pressed & PSP_CTRL_DOWN) sel = (sel + 1) % info.count;
		const Row &row = info.rows[sel];
		if (row.page) {
			if (in.fresh & (PSP_CTRL_CROSS | PSP_CTRL_RIGHT)) {
				if (row.page == PAGE_ABOUT) run_about(*cfg, frame);
				else if (row.page == PAGE_BUTTONS) run_buttons(cfg, frame);
				else if (row.page == PAGE_CUSTOM) run_custom(cfg, frame);
				else run_page(cfg, frame, row.page);
				draw = true;
			}
		} else if (is_action(row.id)) {
			if (in.fresh & PSP_CTRL_CROSS)
				run_action(cfg, row.id);
		} else if (in.fresh & PSP_CTRL_CROSS) {
			change_row(cfg, row.id, 1);
		} else if (in.pressed & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) {
			change_row(cfg, row.id, (in.pressed & PSP_CTRL_LEFT) ? -1 : 1);
		}
	}
}

void ui_run_settings(UiConfig *cfg, const PspNdsFrame *frame)
{
	run_page(cfg, frame, PAGE_MAIN);
	ui_config_save(cfg);
}

bool ui_confirm(const UiConfig &cfg, const char *title, const char *detail, const char *yes)
{
	const Theme th = theme_of(cfg.theme);
	tint_rect(0, 0, UI_W, UI_H, th.bg, 120);
	fill_rect(0, 160, UI_W, UI_H - 160, th.paper);
	hline(0, 160, UI_W, th.line);
	draw_text(20, 172, title, th.ink, FONT_TITLE);
	draw_text(20, 204, detail, th.dim);
	const Prompt hints[] = { { PB_CROSS, yes }, { PB_CIRCLE, "Cancel" } };
	draw_footer(th, hints, 2);
	ui_present();
	while (1) {
		UiInput in;
		ui_poll(&in);
		if (in.quit || (in.fresh & PSP_CTRL_CIRCLE))
			return false;
		if (in.fresh & PSP_CTRL_CROSS)
			return true;
	}
}
