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

// The menu font has plain ASCII only.
static char plain_letter(uint16_t ch)
{
	static const char latin[] =
		"AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy"; // 0xC0 to 0xFF
	if (ch >= 32 && ch <= 126)
		return (char)ch;
	if (ch >= 0xC0 && ch <= 0xFF)
		return latin[ch - 0xC0];
	if (ch == 0x2018 || ch == 0x2019)
		return '\'';
	if (ch == 0x201C || ch == 0x201D)
		return '"';
	if (ch == 0x2013 || ch == 0x2014 || ch == 0x30FC)
		return '-';
	if (ch == 0xA0 || ch == 0x3000)
		return ' ';
	return 0;
}

// A banner title has one to three lines. The last of several is the publisher.
static bool banner_title(const uint16_t *src, char *title, size_t titleSize, char *publisher, size_t publisherSize)
{
	char text[129];
	int n = 0, lastLine = 0, lost = 0;
	for (int i = 0; i < 128 && src[i]; i++) {
		if (src[i] == '\n') {
			lastLine = n;
			text[n++] = '\n';
		} else if (src[i] >= 32) {
			const char c = plain_letter(src[i]);
			if (c)
				text[n++] = c;
			else if (src[i] != 0xA9 && src[i] != 0xAE && src[i] != 0x2122)
				lost++;
		}
	}
	text[n] = 0;
	if (n == 0 || lost * 2 > n)
		return false; // not in a script the font can show
	if (lastLine > 0) {
		snprintf(publisher, publisherSize, "%s", text + lastLine + 1);
		text[lastLine] = 0;
	}
	for (char *c = text; *c; c++) {
		if (*c == '\n')
			*c = ' ';
	}
	if (!text[0])
		return false;
	snprintf(title, titleSize, "%s", text);
	return true;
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
						{
							color = bgr555_to_565(palette[idx[p]]);
							if (!color)
								color = 0x0020; // 0 stands for see-through
						}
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
	rom->publisher[0] = 0;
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
			uint16_t english[128];
			for (int i = 0; i < 128; i++)
				english[i] = (uint16_t)(banner[0x340 + i * 2] | (banner[0x341 + i * 2] << 8));
			banner_title(english, rom->title, sizeof(rom->title), rom->publisher, sizeof(rom->publisher));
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

static uint32_t header_word(const uint8_t *header, int at)
{
	return header[at] | (header[at + 1] << 8) | (header[at + 2] << 16) | ((uint32_t)header[at + 3] << 24);
}

bool rom_browser_valid(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	uint8_t header[0x40];
	const bool read = fread(header, 1, sizeof(header), f) == sizeof(header) && fseek(f, 0, SEEK_END) == 0;
	const uint32_t size = read ? (uint32_t)ftell(f) : 0;
	fclose(f);
	if (!read)
		return false;
	// Both programs must be inside the file and load into the DS's memory.
	for (int at = 0x20; at <= 0x30; at += 0x10) {
		const uint32_t offset = header_word(header, at), load = header_word(header, at + 8), length = header_word(header, at + 12);
		if (offset < 0x40 || length == 0 || offset > size || length > size - offset)
			return false;
		if ((load >> 24) != 2 && (load >> 24) != 3)
			return false;
	}
	return true;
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
	// Two copies of a game are told apart by their file names.
	for (int i = 0; i + 1 < count; i++) {
		int same = i + 1;
		while (same < count && !strcasecmp(roms[same].title, roms[i].title))
			same++;
		if (same == i + 1)
			continue;
		for (int j = i; j < same; j++)
			strip_ext_title(roms[j].name, roms[j].title, sizeof(roms[j].title));
		i = same - 1;
	}
	return count;
}
