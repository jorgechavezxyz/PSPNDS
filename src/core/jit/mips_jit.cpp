#include "mips_jit.h"
#include "jit_frontend.h"

#ifdef PSP
#include "arm_jit.h"
#include "NDSSystem.h"
#include <stdio.h>
#endif

configured_features my_config = { 1 };

static const char *s_status = "interpreter fallback";
static bool s_ready = false;

bool mips_jit_available()
{
	return s_ready;
}

void mips_jit_set_block_size(int ops)
{
	if (ops < 1)
		ops = 1;
	if (ops > JIT_MAX_BLOCK_OPS)
		ops = JIT_MAX_BLOCK_OPS;
	my_config.DynarecBlockSize = ops;
#ifdef PSP
	CommonSettings.jit_max_block_size = ops;
#endif
}

bool mips_jit_init()
{
#ifdef PSP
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
