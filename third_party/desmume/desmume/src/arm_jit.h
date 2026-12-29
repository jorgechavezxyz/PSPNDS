/*	Copyright (C) 2006 yopyop
	Copyright (C) 2011 Loren Merritt
	Copyright (C) 2012-2013 DeSmuME team

	This file is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 3 of the License, or
	(at your option) any later version.

	This file is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with the this software.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef ARM_JIT
#define ARM_JIT

#include "types.h"
#ifndef _MSC_VER 
#include <stdint.h>
#endif

typedef u32 (DESMUME_FASTCALL* ArmOpCompiled)();

void arm_jit_reset(bool enable, bool suppress_msg = false);
void arm_jit_close();
void arm_jit_sync();
template<int PROCNUM> u32 arm_jit_compile();
#ifdef PSP
// Runs one compiled entry, emitted code or C++ helper. Emitted code uses the saved
// registers without keeping them, so they are listed here and the compiler only
// saves what the caller really has in them. $k1 = 1 tells longer blocks not to
// save them again.
// A group of instructions runs only if every one of them would start less than room
// cycles from now, and only for the address it was compiled at. With room 0 every
// entry runs exactly one instruction.
// $s0-$s4 hold DS registers in blocks longer than one instruction, and nothing else uses
// them. SHORT is for callers that only run at block size 1: they can keep values there.
template<bool SHORT>
static inline __attribute__((always_inline)) u32 arm_jit_invoke(ArmOpCompiled f, s32 room, u32 pc, u32 proc)
{
	register u32 fn asm("$4") = (u32)f;
	register u32 a1 asm("$5") = (u32)room;
	register u32 a2 asm("$6") = pc;
	register u32 a3 asm("$7") = proc;
	register u32 cycles asm("$2");
	u32 gp;
#define ARM_JIT_CALL(...) \
	asm volatile( \
		".set push\n\t.set noreorder\n\t.set noat\n\t" \
		"move %1, $gp\n\t" \
		"jalr %2\n\t" \
		"li $27, 1\n\t" \
		"move $gp, %1\n\t" \
		".set pop" \
		: "=r"(cycles), "=&r"(gp), "+r"(fn), "+r"(a1), "+r"(a2), "+r"(a3) \
		: \
		: __VA_ARGS__ "$1", "$3", "$8", "$9", "$10", "$11", "$12", "$13", "$14", "$15", \
		  "$24", "$25", "$26", "$27", "$30", "$31", "hi", "lo", \
		  "$f0", "$f1", "$f2", "$f3", "$f4", "$f5", "$f6", "$f7", "$f8", "$f9", "$f10", "$f11", \
		  "$f12", "$f13", "$f14", "$f15", "$f16", "$f17", "$f18", "$f19", "memory")
	if (SHORT)
		ARM_JIT_CALL();
	else
		ARM_JIT_CALL("$16", "$17", "$18", "$19", "$20",);
#undef ARM_JIT_CALL
	return cycles;
}
extern "C" s32 arm_jit_catchup(u32 proc, s32 self, s32 other, s32 s32next, const u64 *timer_base);
extern "C" void arm_jit_begin_exec(u32 proc, s32 arm9, s32 arm7, s32 limit, const u64 *timer_base);
extern "C" void arm_jit_end_exec();
// Slots before a written word that can still hold a block covering it.
// 0 while blocks are one instruction long.
extern u32 pspnds_jit_lookback;
extern "C" void pspnds_jit_invalidate_back(u32 proc, u32 adr);
// Groups: several instructions compiled as one entry. See compile_group().
void arm_jit_set_groups(bool enable);
extern bool pspnds_jit_groups;
// Units: whole lines of code that jump to each other. See compile_unit().
void arm_jit_set_units(bool enable);
extern bool pspnds_jit_units;
extern bool pspnds_jit_fastmem;
extern bool pspnds_jit_direct;
// Offsets are repeated in arm_jit_run.S.
struct ArmRunEnv {
	struct armcpu_t *cpu;
	u32 proc;
	uintptr_t **pages;       // JIT.JIT_MEM of this CPU
	u32 *last;               // address of the last code fetch
	u32 last_mask;           // ARM9 fetches whole words
	const u32 *line;         // ARM9: position of the code cache line looked up last
	u32 stop;                // freeze flags that end a run
	const bool *reschedule;
	const volatile bool *execute;
	const void *freeze_bus;
	ArmOpCompiled step[2];   // one instruction through the interpreter, ARM and Thumb
};
extern ArmRunEnv arm_jit_env[2];
extern "C" s32 arm_jit_run(ArmOpCompiled f, s32 self, s32 limit, u32 base, const ArmRunEnv *env);
extern "C" void pspnds_jit_break_groups(u32 proc, u32 adr);
#endif

//#define MAPPED_JIT_FUNCS: to define or not to define?
//* x86 windows seems faster with NON-DEFINED
//* x64 windows seems faster with DEFINED
//* x86 windows seems to have problems without DEFINED when desmume is built as a dll due to the 
//   ~300 MB .bss section created by the 256MB non-mapped compiled_funcs table
//   (when loaded as a dll into a busy process, that much contiguous address space is hard to find. No big deal when starting up a process)
//In principle, mapped compiled_funcs should be faster because it avoids some bit shifting logic to look it up from the memory map, right, 
//but I guess it doesn't always work out that way.
//
//So here's my proposed policy. NON-DEFINED is dangerous due to the huge .bss section, so it should be the default
//The build system should #define JIT_FUNCS_FLAT to make the flat array
#ifndef JIT_FUNCS_FLAT
#define MAPPED_JIT_FUNCS
#endif

#ifdef MAPPED_JIT_FUNCS
struct JIT_struct 
{
	// only include the memory types that code can execute from
#ifdef PSP
	// Main RAM slots are allocated 16 KB of guest code at a time, on the first
	// compile in that range. See arm_jit_set_func().
#else
	uintptr_t MAIN_MEM[16*1024*1024/2];
#endif
	uintptr_t SWIRAM[0x8000/2];
	uintptr_t ARM9_ITCM[0x8000/2];
	uintptr_t ARM9_LCDC[0xA4000/2];
	uintptr_t ARM9_BIOS[0x8000/2];
	uintptr_t ARM7_BIOS[0x4000/2];
	uintptr_t ARM7_ERAM[0x10000/2];
	uintptr_t ARM7_WIRAM[0x10000/2];
	uintptr_t ARM7_WRAM[0x40000/2];

	static uintptr_t *JIT_MEM[2][0x4000];
};
extern CACHE_ALIGN JIT_struct JIT;
#define JIT_COMPILED_FUNC(adr, PROCNUM) JIT.JIT_MEM[PROCNUM][((adr)&0x0FFFC000)>>14][((adr)&0x00003FFE)>>1]
#define JIT_COMPILED_FUNC_PREMASKED(adr, PROCNUM, ofs) JIT.JIT_MEM[PROCNUM][(adr)>>14][(((adr)&0x00003FFE)>>1)+ofs]
#define JIT_COMPILED_FUNC_KNOWNBANK(adr, bank, mask, ofs) JIT.bank[(((adr)&(mask))>>1)+ofs]
#define JIT_MAPPED(adr, PROCNUM) JIT.JIT_MEM[PROCNUM][(adr)>>14]
#else
// actually an array of function pointers, but they fit in 32bit address space, so might as well save memory
extern uintptr_t compiled_funcs[];
// there isn't anything mapped between 07000000 and 0EFFFFFF, so we can mask off bit 27 and get away with a smaller array
#define JIT_COMPILED_FUNC(adr, PROCNUM) compiled_funcs[((adr) & 0x07FFFFFE) >> 1]
#define JIT_COMPILED_FUNC_PREMASKED(adr, PROCNUM, ofs) JIT_COMPILED_FUNC(adr+(ofs<<1), PROCNUM)
#define JIT_COMPILED_FUNC_KNOWNBANK(adr, bank, mask, ofs) JIT_COMPILED_FUNC(adr+(ofs<<1), PROCNUM)
#define JIT_MAPPED(adr, PROCNUM) true
#endif

extern u32 saveBlockSizeJIT;
extern uint32_t jit_compiled_ops;
extern uint32_t jit_interpreted_ops;

#endif
