#include "psp_offload.h"

#include "armcpu.h"
#include "NDSSystem.h"
#include "common.h"

#ifdef PSP
#include "../frontend/psp/me_worker.h"
#endif

static int s_arm7Parallel = 0;
static int s_offloadEnabled = 1;
static volatile int32_t s_arm7Progress __attribute__((aligned(64))) = 0;

bool psp_offload_ready(void)
{
#ifdef PSP
	return s_offloadEnabled && me_worker_ready();
#else
	return false;
#endif
}

bool psp_offload_enabled(void)
{
	return s_offloadEnabled != 0;
}

void psp_offload_set_enabled(int enable)
{
	s_offloadEnabled = enable ? 1 : 0;
}

bool psp_offload_using_me(void)
{
#ifdef PSP
	return me_worker_using_me();
#else
	return false;
#endif
}

bool psp_offload_arm7_parallel(void)
{
#ifdef PSP
	return s_arm7Parallel && psp_offload_ready();
#else
	return false;
#endif
}

void psp_offload_set_arm7_parallel(int enable)
{
	s_arm7Parallel = enable ? 1 : 0;
}

void psp_arm7_publish_progress(int32_t arm7)
{
#ifdef PSP
	// The two CPUs do not share caches, so never mix in a cached write here.
	if (me_worker_using_me()) {
		*(volatile int32_t *)(((uintptr_t)&s_arm7Progress) | 0x40000000u) = arm7;
		return;
	}
#endif
	s_arm7Progress = arm7;
}

int32_t psp_offload_arm7_progress(void)
{
#ifdef PSP
	if (me_worker_using_me())
		return *(volatile int32_t *)(((uintptr_t)&s_arm7Progress) | 0x40000000u);
#endif
	return s_arm7Progress;
}

void psp_offload_arm7_start(int32_t arm7, int32_t target)
{
#ifdef PSP
	if (!s_offloadEnabled) {
		s_arm7Progress = psp_arm7_run_slice(arm7, target);
		return;
	}
	me_worker_arm7_start(arm7, target);
#else
	(void)arm7;
	(void)target;
#endif
}

int32_t psp_offload_arm7_finish(void)
{
#ifdef PSP
	if (!s_offloadEnabled)
		return s_arm7Progress;
	return me_worker_arm7_finish();
#else
	return 0;
#endif
}

int32_t psp_arm7_run_slice(int32_t arm7, int32_t target)
{
	psp_arm7_publish_progress(arm7);
	while (arm7 < target && execute
		&& !(NDS_ARM7.freeze & (CPU_FREEZE_WAIT_IRQ | CPU_FREEZE_OVERCLOCK_HACK))
		&& !nds.freezeBus)
	{
#ifdef HAVE_JIT
		if (CommonSettings.use_jit)
			arm7 += (armcpu_exec<ARMCPU_ARM7, true>() << 1);
		else
#endif
			arm7 += (armcpu_exec<ARMCPU_ARM7>() << 1);
		psp_arm7_publish_progress(arm7);
	}
	return arm7;
}

void psp_offload_call_start(void *(*fn)(void *), void *param)
{
#ifdef PSP
	if (!s_offloadEnabled) {
		if (fn)
			fn(param);
		return;
	}
	me_worker_call_start(fn, param);
#else
	if (fn)
		fn(param);
#endif
}

void psp_offload_call_finish(void)
{
#ifdef PSP
	if (s_offloadEnabled)
		me_worker_call_finish();
#endif
}
