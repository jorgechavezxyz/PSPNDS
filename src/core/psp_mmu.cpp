#include "psp_mmu.h"

#ifdef PSP

#include "MMU.h"
#include "MMU_timing.h"
#include "GPU.h"
#include "gfx3d.h"
#include "encrypt.h"

#include <stdint.h>

extern MMU_struct MMU_storage;
extern MMU_struct_new MMU_new_storage;
extern MMU_struct_timing MMU_timing_storage;
extern _KEY1 enc;

#ifdef PSPNDS_ARM7_ON_ME
volatile int pspnds_mmu_uncached_flag = 0;
#endif

static int in_range(uintptr_t raw, void *storage, unsigned size)
{
	uintptr_t base = (uintptr_t)storage;
	return raw >= base && raw < base + size;
}

extern "C" void *pspnds_adjust_ptr(void *p)
{
	if (!p)
		return p;
	uintptr_t raw = (uintptr_t)p & ~(uintptr_t)0x40000000u;
	uintptr_t out = raw;
	if (in_range(raw, &MMU_storage, sizeof(MMU_storage))
		|| in_range(raw, &MMU_new_storage, sizeof(MMU_new_storage))
		|| in_range(raw, &MMU_timing_storage, sizeof(MMU_timing_storage)))
	{
		if (pspnds_mmu_uncached_flag)
			out |= 0x40000000u;
	}
	return (void *)out;
}

static void adjust_slot(void **slot)
{
	if (slot && *slot)
		*slot = pspnds_adjust_ptr(*slot);
}

extern "C" int pspnds_mmu_uncached(void)
{
	return pspnds_mmu_uncached_flag;
}

extern "C" void pspnds_mmu_rebind(void)
{
	for (int proc = 0; proc < 2; proc++)
	{
		for (int page = 0; page < 256; page++)
			adjust_slot((void **)&MMU_struct::MMU_MEM[proc][page]);
	}

	MMU.blank_memory = (u8 *)pspnds_adjust_ptr(MMU.blank_memory);
	for (int eng = 0; eng < 2; eng++)
	{
		for (int slot = 0; slot < 4; slot++)
			MMU.ExtPal[eng][slot] = (u8 *)pspnds_adjust_ptr(MMU.ExtPal[eng][slot]);
		for (int slot = 0; slot < 2; slot++)
			MMU.ObjExtPal[eng][slot] = (u8 *)pspnds_adjust_ptr(MMU.ObjExtPal[eng][slot]);
	}

	enc.keyBufPtr = (const u8 *)pspnds_adjust_ptr((void *)enc.keyBufPtr);
	gfx3d_rebind_mmu();
	if (GPU)
		GPU->RebindMMU();
}

extern "C" void pspnds_mmu_set_uncached(int enable)
{
#ifdef PSPNDS_ARM7_ON_ME
	enable = enable ? 1 : 0;
	if (pspnds_mmu_uncached_flag == enable)
		return;
	pspnds_mmu_uncached_flag = enable;
	pspnds_mmu_rebind();
#else
	(void)enable;
#endif
}

#endif
