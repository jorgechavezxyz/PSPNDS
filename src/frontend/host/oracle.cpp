#include "emu.h"
#include "rom_pager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
	const char *rom = NULL;
	const char *outDir = "build/oracle-out";
	int frames = 30;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--frames") && i + 1 < argc)
			frames = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--out") && i + 1 < argc)
			outDir = argv[++i];
		else
			rom = argv[i];
	}

	if (!rom) {
		fprintf(stderr, "usage: pspnds-oracle <rom.nds> [--frames N] [--out dir]\n");
		return 2;
	}

	char cmd[1024];
	snprintf(cmd, sizeof(cmd), "mkdir -p '%s'", outDir);
	if (system(cmd) != 0)
		return 1;

	pspnds_set_fixed_rtc(true);
	if (!pspnds_init(rom, outDir)) {
		fprintf(stderr, "init failed: %s\n", pspnds_last_error());
		return 1;
	}

	PspNdsPad pad = {};
	for (int i = 0; i < frames; i++) {
		if (!pspnds_run_frame(pad)) {
			fprintf(stderr, "frame %d failed\n", i);
			pspnds_shutdown();
			return 1;
		}
	}

	char top[1024], bot[1024];
	snprintf(top, sizeof(top), "%s/frame_top.ppm", outDir);
	snprintf(bot, sizeof(bot), "%s/frame_bot.ppm", outDir);
	if (!pspnds_dump_frames(top, bot)) {
		fprintf(stderr, "dump failed\n");
		pspnds_shutdown();
		return 1;
	}

	printf("oracle frames=%d arm9=%08x arm7=%08x state=%08x hits=%u misses=%u cache=%u\n", frames, pspnds_arm9_pc(), pspnds_arm7_pc(), pspnds_state_hash(), rom_pager_hits(), rom_pager_misses(), (unsigned)rom_pager_cached_bytes());
	pspnds_shutdown();
	return 0;
}
