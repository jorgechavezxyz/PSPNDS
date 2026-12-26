#include "mips_jit.h"
#include "jit_frontend.h"

#ifdef PSP
#include "arm_jit.h"
#include "NDSSystem.h"
#include <stdio.h>
#endif

configured_features my_config = { 16 };

static const char *s_status = "interpreter fallback";
static bool s_ready = false;

bool mips_jit_available()
{
	return s_ready;
}

bool mips_jit_init()
{
#ifdef PSP
	my_config.DynarecBlockSize = 1;
	CommonSettings.jit_max_block_size = 1;
	arm_jit_reset(true, true);
	s_ready = true;
	s_status = "Xiro MIPS dynarec";
	printf("PSPNDS: %s block=%d\n", s_status, my_config.DynarecBlockSize);
	return true;
#else
	s_ready = false;
	s_status = "interpreter fallback: dynarec is PSP-only";
	return false;
#endif
}

void mips_jit_shutdown()
{
#ifdef PSP
	if (s_ready)
		arm_jit_close();
#endif
	s_ready = false;
}

const char *mips_jit_status()
{
	return s_status;
}
