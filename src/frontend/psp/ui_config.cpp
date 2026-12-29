#include "ui_config.h"
#include "emu.h"

#include <pspctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const kPaths[] = {
	"pspnds.ini",
	"ms0:/PSP/GAME/PSPNDS/pspnds.ini",
	"ef0:/PSP/GAME/PSPNDS/pspnds.ini",
};

static const char *const kBindKeys[BIND_COUNT] = {
	"a", "b", "x", "y", "l", "r", "start", "select", "up", "down", "left", "right",
	"stylus", "touch", "tap", "swap", "fast"
};

static UiConfig s_saved;
static bool s_haveSaved = false;

static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

void ui_config_default_binds(UiConfig *cfg)
{
	static const uint16_t binds[BIND_COUNT] = {
		PSP_CTRL_CIRCLE, PSP_CTRL_CROSS, PSP_CTRL_TRIANGLE, PSP_CTRL_SQUARE,
		PSP_CTRL_LTRIGGER, PSP_CTRL_RTRIGGER, PSP_CTRL_START, PSP_CTRL_SELECT,
		PSP_CTRL_UP, PSP_CTRL_DOWN, PSP_CTRL_LEFT, PSP_CTRL_RIGHT,
		PSP_CTRL_SELECT, PSP_CTRL_CROSS, 0, 0, 0
	};
	memcpy(cfg->bind, binds, sizeof(binds));
}

void ui_config_default_custom(UiConfig *cfg)
{
	cfg->custom[0].x = 0;
	cfg->custom[0].y = 0;
	cfg->custom[0].w = 256;
	cfg->custom[0].h = 192;
	cfg->custom[1].x = 256;
	cfg->custom[1].y = 104;
	cfg->custom[1].w = 224;
	cfg->custom[1].h = 168;
}

void ui_config_defaults(UiConfig *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->screens = SCREENS_SIDE;
	cfg->smooth = 1;
	ui_config_default_custom(cfg);
	cfg->pointer = UI_POINTER_USED;
	cfg->status = UI_STATUS_SPEED;
	cfg->frameskip = 2;
	cfg->adaptive = 1;
	cfg->volume = 100;
	cfg->renderer3d = PSPNDS_3D_GE;
	cfg->renderer2d = 1;
	cfg->options = PSPNDS_OPT_ALL;
	cfg->stick = UI_STICK_DPAD;
	cfg->stylusSpeed = 5;
	cfg->deadZone = 25;
	ui_config_default_binds(cfg);
}

static void read_custom(UiRect *r, const char *val)
{
	int x, y, w;
	if (sscanf(val, "%d,%d,%d", &x, &y, &w) != 3)
		return;
	r->w = clampi(w & ~3, 64, 360);
	r->h = r->w * 3 / 4;
	r->x = clampi(x, 0, 480 - r->w);
	r->y = clampi(y, 0, 272 - r->h);
}

// Up to version 0.1: stacked (which overlapped), swapped, top, bottom.
static void read_old_layout(UiConfig *cfg, int n)
{
	if (n == 1) {
		cfg->screens = SCREENS_CORNERS;
		cfg->mainScreen = 1;
	} else if (n == 2 || n == 3) {
		cfg->screens = SCREENS_SINGLE_1X;
		cfg->mainScreen = n == 3;
	}
}

void ui_config_load(UiConfig *cfg)
{
	ui_config_defaults(cfg);
	FILE *f = 0;
	for (unsigned i = 0; i < sizeof(kPaths) / sizeof(kPaths[0]) && !f; i++)
		f = fopen(kPaths[i], "r");
	if (!f)
		return;
	char line[192];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		char *val = strchr(line, '=');
		if (!val)
			continue;
		*val++ = 0;
		const int n = atoi(val);
		const char *key = line;
		if (!strcmp(key, "theme")) cfg->theme = n != 0;
		else if (!strcmp(key, "shell")) cfg->shell = n != 0;
		else if (!strcmp(key, "layout")) read_old_layout(cfg, n);
		else if (!strcmp(key, "screens")) cfg->screens = (n >= 0 && n < SCREENS_COUNT) ? n : SCREENS_SIDE;
		else if (!strcmp(key, "main")) cfg->mainScreen = n != 0;
		else if (!strcmp(key, "smooth")) cfg->smooth = n != 0;
		else if (!strcmp(key, "custom_top")) read_custom(&cfg->custom[0], val);
		else if (!strcmp(key, "custom_touch")) read_custom(&cfg->custom[1], val);
		else if (!strcmp(key, "pointer")) cfg->pointer = clampi(n, 0, UI_POINTER_COUNT - 1);
		else if (!strcmp(key, "hud")) cfg->status = clampi(n, 0, UI_STATUS_COUNT - 1);
		else if (!strcmp(key, "frameskip")) cfg->frameskip = clampi(n, 0, 3);
		else if (!strcmp(key, "adaptive")) cfg->adaptive = n != 0;
		else if (!strcmp(key, "mute")) cfg->mute = n != 0;
		else if (!strcmp(key, "volume")) cfg->volume = clampi(n, 0, 100);
		else if (!strcmp(key, "2d")) cfg->renderer2d = n == 1;
		else if (!strcmp(key, "3d")) cfg->renderer3d = (n >= 0 && n <= 2) ? n : PSPNDS_3D_GE;
		// What is off is kept, so optimizations added later start out on.
		else if (!strcmp(key, "options_off")) cfg->options = PSPNDS_OPT_ALL & ~(unsigned)n;
		else if (!strcmp(key, "stick")) cfg->stick = clampi(n, 0, UI_STICK_COUNT - 1);
		else if (!strcmp(key, "stylus_speed")) cfg->stylusSpeed = clampi(n, 1, 10);
		else if (!strcmp(key, "dead_zone")) cfg->deadZone = clampi(n, 5, 70);
		else if (!strcmp(key, "last")) snprintf(cfg->lastGame, sizeof(cfg->lastGame), "%s", val);
		else if (!strncmp(key, "bind_", 5)) {
			for (int i = 0; i < BIND_COUNT; i++) {
				if (!strcmp(key + 5, kBindKeys[i]))
					cfg->bind[i] = (uint16_t)strtoul(val, NULL, 16);
			}
		}
	}
	fclose(f);
	s_saved = *cfg;
	s_haveSaved = true;
}

void ui_config_save(const UiConfig *cfg)
{
	if (s_haveSaved && !memcmp(&s_saved, cfg, sizeof(*cfg)))
		return;
	FILE *f = fopen("pspnds.ini", "w");
	if (!f)
		f = fopen("ms0:/PSP/GAME/PSPNDS/pspnds.ini", "w");
	if (!f)
		return;
	fprintf(f, "theme=%d\nshell=%d\nscreens=%d\nmain=%d\nsmooth=%d\n",
		cfg->theme, cfg->shell, cfg->screens, cfg->mainScreen, cfg->smooth);
	fprintf(f, "custom_top=%d,%d,%d\ncustom_touch=%d,%d,%d\n",
		cfg->custom[0].x, cfg->custom[0].y, cfg->custom[0].w,
		cfg->custom[1].x, cfg->custom[1].y, cfg->custom[1].w);
	fprintf(f, "pointer=%d\nhud=%d\nframeskip=%d\nadaptive=%d\nmute=%d\nvolume=%d\n3d=%d\n2d=%d\noptions_off=%u\n",
		cfg->pointer, cfg->status, cfg->frameskip, cfg->adaptive, cfg->mute, cfg->volume,
		cfg->renderer3d, cfg->renderer2d, PSPNDS_OPT_ALL & ~cfg->options);
	fprintf(f, "stick=%d\nstylus_speed=%d\ndead_zone=%d\n", cfg->stick, cfg->stylusSpeed, cfg->deadZone);
	for (int i = 0; i < BIND_COUNT; i++)
		fprintf(f, "bind_%s=%04x\n", kBindKeys[i], cfg->bind[i]);
	fprintf(f, "last=%s\n", cfg->lastGame);
	const bool good = !ferror(f);
	if (fclose(f) == 0 && good) {
		s_saved = *cfg;
		s_haveSaved = true;
	}
}

static void place(UiRect *r, int x, int y, int w, int h)
{
	r->x = x;
	r->y = y;
	r->w = w;
	r->h = h;
}

void ui_place_screens(const UiConfig &cfg, bool needTouch, UiRect out[2])
{
	memset(out, 0, 2 * sizeof(UiRect));
	int first = cfg.mainScreen ? 1 : 0;
	if (needTouch && (cfg.screens == SCREENS_SINGLE || cfg.screens == SCREENS_SINGLE_1X || cfg.screens == SCREENS_STRETCH))
		first = 1;
	UiRect *a = &out[first], *b = &out[first ^ 1];
	switch (cfg.screens) {
	case SCREENS_FOCUS:
		place(a, 0, 7, 344, 258);
		place(b, 344, 163, 136, 102);
		break;
	case SCREENS_SHARP:
		place(a, 0, 40, 256, 192);
		place(b, 256, 52, 224, 168);
		break;
	case SCREENS_STACK:
		place(&out[0], 150, 1, 180, 135);
		place(&out[1], 150, 136, 180, 135);
		break;
	case SCREENS_CORNERS:
		place(a, 0, 0, 256, 192);
		place(b, 224, 80, 256, 192);
		break;
	case SCREENS_SINGLE:
		place(a, 59, 0, 362, 272);
		break;
	case SCREENS_SINGLE_1X:
		place(a, 112, 40, 256, 192);
		break;
	case SCREENS_STRETCH:
		place(a, 0, 0, 480, 272);
		break;
	case SCREENS_CUSTOM:
		out[0] = cfg.custom[0];
		out[1] = cfg.custom[1];
		break;
	default:
		place(a, 0, 46, 240, 180);
		place(b, 240, 46, 240, 180);
		break;
	}
}
