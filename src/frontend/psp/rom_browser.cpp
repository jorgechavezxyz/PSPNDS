#include "rom_browser.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

static uint16_t bgr555_to_565(uint16_t p)
{
	unsigned r = p & 31;
	unsigned g = (p >> 5) & 31;
	unsigned b = (p >> 10) & 31;
	// PPSSPP's 565 framebuffer treats the high bits as blue.
	return (uint16_t)((b << 11) | (g << 6) | r);
}

static void strip_ext_title(const char *name, char *out, size_t outSize)
{
	snprintf(out, outSize, "%s", name);
	size_t n = strlen(out);
	if (n > 4 && !strcasecmp(out + n - 4, ".nds"))
		out[n - 4] = 0;
}

static void utf16_title(const uint16_t *src, char *out, size_t outSize)
{
	size_t o = 0;
	for (int i = 0; i < 128 && o + 1 < outSize; i++) {
		uint16_t ch = src[i];
		if (ch == 0)
			break;
		if (ch == '\n' || ch == '\r') {
			if (o > 0 && out[o - 1] != ' ')
				out[o++] = ' ';
			continue;
		}
		if (ch < 32 || ch > 126)
			ch = '?';
		out[o++] = (char)ch;
	}
	while (o > 0 && out[o - 1] == ' ')
		o--;
	out[o] = 0;
}

static void decode_icon(const uint8_t *bitmap, const uint16_t *palette, uint16_t *dst)
{
	for (int tileY = 0; tileY < 4; tileY++) {
		for (int tileX = 0; tileX < 4; tileX++) {
			const uint8_t *tile = bitmap + (tileY * 4 + tileX) * 32;
			for (int row = 0; row < 8; row++) {
				for (int col = 0; col < 8; col += 2) {
					uint8_t packed = tile[row * 4 + col / 2];
					uint8_t idx[2] = { (uint8_t)(packed & 0x0F), (uint8_t)(packed >> 4) };
					for (int p = 0; p < 2; p++) {
						int x = tileX * 8 + col + p;
						int y = tileY * 8 + row;
						uint16_t color = 0;
						if (idx[p] != 0)
							color = bgr555_to_565(palette[idx[p]]);
						dst[y * 32 + x] = color;
					}
				}
			}
		}
	}
}

static bool save_exists(const char *romPath)
{
	char savePath[512];
	snprintf(savePath, sizeof(savePath), "%s", romPath);
	size_t n = strlen(savePath);
	if (n > 4)
		snprintf(savePath + n - 4, sizeof(savePath) - (n - 4), ".dsv");
	FILE *f = fopen(savePath, "rb");
	if (!f)
		return false;
	fclose(f);
	return true;
}

void rom_browser_refresh_save(RomEntry *rom)
{
	if (rom)
		rom->hasSave = save_exists(rom->path);
}

void rom_browser_load_meta(RomEntry *rom)
{
	if (!rom)
		return;
	strip_ext_title(rom->name, rom->title, sizeof(rom->title));
	rom->gameCode[0] = 0;
	rom->hasIcon = false;
	rom->size = 0;
	memset(rom->icon, 0, sizeof(rom->icon));
	rom_browser_refresh_save(rom);

	FILE *f = fopen(rom->path, "rb");
	if (!f)
		return;
	if (fseek(f, 0, SEEK_END) == 0) {
		long sz = ftell(f);
		if (sz > 0)
			rom->size = (uint32_t)sz;
	}

	uint8_t header[0x70];
	if (fseek(f, 0, SEEK_SET) != 0 || fread(header, 1, sizeof(header), f) != sizeof(header)) {
		fclose(f);
		return;
	}

	memcpy(rom->gameCode, header + 0x0C, 4);
	rom->gameCode[4] = 0;
	if (rom->title[0] == 0) {
		memcpy(rom->title, header, 12);
		rom->title[12] = 0;
	}

	uint32_t bannerOff = (uint32_t)header[0x68] | ((uint32_t)header[0x69] << 8) |
		((uint32_t)header[0x6A] << 16) | ((uint32_t)header[0x6B] << 24);
	if (bannerOff >= 0x200 && rom->size > bannerOff + 0x840) {
		uint8_t banner[0x840];
		if (fseek(f, (long)bannerOff, SEEK_SET) == 0 && fread(banner, 1, sizeof(banner), f) == sizeof(banner)) {
			uint16_t palette[16];
			for (int i = 0; i < 16; i++)
				palette[i] = (uint16_t)(banner[0x220 + i * 2] | (banner[0x221 + i * 2] << 8));
			decode_icon(banner + 0x20, palette, rom->icon);
			rom->hasIcon = true;
			char bannerTitle[96];
			uint16_t english[128];
			for (int i = 0; i < 128; i++)
				english[i] = (uint16_t)(banner[0x340 + i * 2] | (banner[0x341 + i * 2] << 8));
			utf16_title(english, bannerTitle, sizeof(bannerTitle));
			if (bannerTitle[0])
				snprintf(rom->title, sizeof(rom->title), "%s", bannerTitle);
		}
	}
	fclose(f);
}

static int add_rom(RomEntry *roms, int count, int maxRoms, const char *dir, const char *name)
{
	if (count >= maxRoms)
		return count;
	size_t n = strlen(name);
	if (name[0] == '.' || n <= 4 || strcasecmp(name + n - 4, ".nds"))
		return count;
	RomEntry *rom = &roms[count];
	memset(rom, 0, sizeof(*rom));
	snprintf(rom->path, sizeof(rom->path), "%s/%s", dir, name);
	snprintf(rom->name, sizeof(rom->name), "%s", name);
	rom_browser_load_meta(rom);
	return count + 1;
}

static int scan_dir(RomEntry *roms, int count, int maxRoms, const char *dir, int depth)
{
	DIR *d = opendir(dir);
	if (!d)
		return count;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL && count < maxRoms) {
		if (ent->d_name[0] == '.')
			continue;
		char child[512];
		snprintf(child, sizeof(child), "%s/%s", dir, ent->d_name);
		size_t n = strlen(ent->d_name);
		if (n > 4 && !strcasecmp(ent->d_name + n - 4, ".nds")) {
			count = add_rom(roms, count, maxRoms, dir, ent->d_name);
			continue;
		}
		if (depth > 0) {
			DIR *sub = opendir(child);
			if (sub) {
				closedir(sub);
				count = scan_dir(roms, count, maxRoms, child, depth - 1);
			}
		}
	}
	closedir(d);
	return count;
}

int rom_browser_scan(RomEntry *roms, int maxRoms)
{
	const char *dirs[] = {
		"ROMS",
		"ms0:/PSP/GAME/PSPNDS-BENCH/ROMS",
		"ms0:/PSP/GAME/PSPNDS/ROMS",
		"ef0:/PSP/GAME/PSPNDS-BENCH/ROMS",
		"ef0:/PSP/GAME/PSPNDS/ROMS",
		"host0:/ROMS",
		NULL
	};
	int count = 0;
	for (int d = 0; dirs[d] && count == 0; d++)
		count = scan_dir(roms, 0, maxRoms, dirs[d], 1);

	for (int i = 0; i < count; i++) {
		for (int j = i + 1; j < count; j++) {
			if (strcasecmp(roms[j].title, roms[i].title) < 0) {
				RomEntry tmp = roms[i];
				roms[i] = roms[j];
				roms[j] = tmp;
			}
		}
	}
	return count;
}
