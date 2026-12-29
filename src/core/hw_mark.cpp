#include "hw_mark.h"

#include <stdio.h>

#ifdef PSP
extern "C" int sceIoSync(const char *device, unsigned int unk);
#endif

static int s_enabled = 0;

void pspnds_hw_mark_enable(int enable)
{
	s_enabled = enable ? 1 : 0;
}

int pspnds_hw_mark_enabled(void)
{
	return s_enabled;
}

void pspnds_hw_mark(const char *step)
{
#ifdef PSP
	if (!s_enabled)
		return;
	FILE *f = fopen("pspnds-hwbench.txt", "a");
	if (!f)
		f = fopen("ms0:/PSP/GAME/PSPNDS-BENCH/pspnds-hwbench.txt", "a");
	if (!f)
		return;
	fprintf(f, "mark=%s\n", step ? step : "?");
	fflush(f);
	fclose(f);
	sceIoSync("ms0:", 0);
#else
	(void)step;
#endif
}
