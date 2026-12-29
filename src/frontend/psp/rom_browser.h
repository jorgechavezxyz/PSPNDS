#pragma once

#include <stdint.h>

#define PSPNDS_MAX_ROMS 128

struct RomEntry {
	char path[512];
	char name[128];
	char title[96];
	char publisher[48];
	char gameCode[8];
	uint32_t size;
	bool hasSave;
	bool favourite;
	bool hasIcon;
	uint16_t icon[32 * 32];
};

// False when the file cannot be a DS game: cut short, or something else.
bool rom_browser_valid(const char *path);
int rom_browser_scan(RomEntry *roms, int maxRoms);
void rom_browser_load_meta(RomEntry *rom);
void rom_browser_refresh_save(RomEntry *rom);
