#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct MMU_struct;
struct MMU_struct_new;
struct MMU_struct_timing;

#ifdef PSP
extern struct MMU_struct MMU_storage;
extern struct MMU_struct_new MMU_new_storage;
extern struct MMU_struct_timing MMU_timing_storage;
// Every MMU access goes through these helpers, so the alias is only selectable
// in builds that put ARM7 on the Media Engine.
#ifdef PSPNDS_ARM7_ON_ME
extern volatile int pspnds_mmu_uncached_flag;
#else
enum { pspnds_mmu_uncached_flag = 0 };
#endif

static inline struct MMU_struct *pspnds_mmu(void)
{
	uintptr_t p = (uintptr_t)&MMU_storage;
	if (pspnds_mmu_uncached_flag)
		p |= 0x40000000u;
	return (struct MMU_struct *)p;
}

static inline struct MMU_struct_new *pspnds_mmu_new(void)
{
	uintptr_t p = (uintptr_t)&MMU_new_storage;
	if (pspnds_mmu_uncached_flag)
		p |= 0x40000000u;
	return (struct MMU_struct_new *)p;
}

static inline struct MMU_struct_timing *pspnds_mmu_timing(void)
{
	uintptr_t p = (uintptr_t)&MMU_timing_storage;
	if (pspnds_mmu_uncached_flag)
		p |= 0x40000000u;
	return (struct MMU_struct_timing *)p;
}

void pspnds_mmu_set_uncached(int enable);
int pspnds_mmu_uncached(void);
void *pspnds_adjust_ptr(void *p);
void pspnds_mmu_rebind(void);
#else
static inline void pspnds_mmu_set_uncached(int enable) { (void)enable; }
static inline int pspnds_mmu_uncached(void) { return 0; }
static inline void *pspnds_adjust_ptr(void *p) { return p; }
static inline void pspnds_mmu_rebind(void) {}
#endif

#ifdef __cplusplus
}
#endif
