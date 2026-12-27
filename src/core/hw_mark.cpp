#include "hw_mark.h"

#include <stdio.h>

#ifdef PSP
extern "C" int sceIoSync(const char *device, unsigned int unk);
#endif

void pspnds_hw_mark(const char *step)
{
#ifdef PSP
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
