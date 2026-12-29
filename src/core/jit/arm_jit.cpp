/*	Copyright (C) 2006 yopyop
	Copyright (C) 2011 Loren Merritt
	Copyright (C) 2012 DeSmuME team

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

#include "types.h"

#include <unistd.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <vector>


#include "MMU.h"
#include "MMU_timing.h"
#include "armcpu.h"
#include "utils/bits.h"

#include "bios.h"

#include "jit_frontend.h"
#include "blockdecoder.h"
#include "jit_cycles.h"
#include "jit_hot.h"
#include "idle_skip.h"

#include "psp_emit.h"
#include "mips_code_emiter.h"

#include "Disassembler.h"

#include <malloc.h>
#include <string.h>
#include <psputils.h>
#include <pspkernel.h>
#include "psp_offload.h"
#include "op_hist.h"
#include "hw_mark.h"

u32 saveBlockSizeJIT = 0;
uint32_t block_procnum = 0;
u32 arm_jit_last_cycles = 0;
extern u32 arm_jit_slice_total;
uint32_t interpreted_cycles = 0;
uint32_t base_adr = 0;
uint32_t jit_compiled_ops = 0;
uint32_t jit_interpreted_ops = 0;

CACHE_ALIGN JIT_struct JIT;

uintptr_t *JIT_struct::JIT_MEM[2][0x4000] = {{0}};

//static u8 recompile_counts[(1<<26)/16];

enum {
	JIT_PAGE_SLOTS = 0x4000 / 2,
	JIT_MAIN_PAGES = 4 * 1024 * 1024 / 0x4000,
};

// Main RAM pages with no compiled code all point here. It only ever holds
// zeros: lookups miss, and invalidation skips slots that are already empty.
static uintptr_t s_emptyPage[JIT_PAGE_SLOTS] __attribute__((aligned(64)));
static uintptr_t *s_mainPages[JIT_MAIN_PAGES];
u32 pspnds_jit_lookback = 0;

static uintptr_t *JIT_MEM[2][32] = {
   //arm9
   {
      /* 0X*/  DUP2(JIT.ARM9_ITCM),
      /* 1X*/  DUP2(JIT.ARM9_ITCM), // mirror
      /* 2X*/  DUP2(s_emptyPage),
      /* 3X*/  DUP2(JIT.SWIRAM),
      /* 4X*/  DUP2(NULL),
      /* 5X*/  DUP2(NULL),
      /* 6X*/      NULL, 
                JIT.ARM9_LCDC,   // Plain ARM9-CPU Access (LCDC mode) (max 656KB)
      /* 7X*/  DUP2(NULL),
      /* 8X*/  DUP2(NULL),
      /* 9X*/  DUP2(NULL),
      /* AX*/  DUP2(NULL),
      /* BX*/  DUP2(NULL),
      /* CX*/  DUP2(NULL),
      /* DX*/  DUP2(NULL),
      /* EX*/  DUP2(NULL),
      /* FX*/  DUP2(JIT.ARM9_BIOS)
   },
   //arm7
   {
      /* 0X*/  DUP2(JIT.ARM7_BIOS),
      /* 1X*/  DUP2(NULL),
      /* 2X*/  DUP2(s_emptyPage),
      /* 3X*/       JIT.SWIRAM,
                   JIT.ARM7_ERAM,
      /* 4X*/       NULL,
                   JIT.ARM7_WIRAM,
      /* 5X*/  DUP2(NULL),
      /* 6X*/      JIT.ARM7_WRAM,      // VRAM allocated as Work RAM to ARM7 (max. 256K)
                NULL,
      /* 7X*/  DUP2(NULL),
      /* 8X*/  DUP2(NULL),
      /* 9X*/  DUP2(NULL),
      /* AX*/  DUP2(NULL),
      /* BX*/  DUP2(NULL),
      /* CX*/  DUP2(NULL),
      /* DX*/  DUP2(NULL),
      /* EX*/  DUP2(NULL),
      /* FX*/  DUP2(NULL)
      }
};

static u32 JIT_MASK[2][32] = {
   //arm9
   {
      /* 0X*/  DUP2(0x00007FFF),
      /* 1X*/  DUP2(0x00007FFF),
      /* 2X*/  DUP2(0x003FFFFF), // FIXME _MMU_MAIN_MEM_MASK
      /* 3X*/  DUP2(0x00007FFF),
      /* 4X*/  DUP2(0x00000000),
      /* 5X*/  DUP2(0x00000000),
      /* 6X*/      0x00000000,
                0x000FFFFF,
      /* 7X*/  DUP2(0x00000000),
      /* 8X*/  DUP2(0x00000000),
      /* 9X*/  DUP2(0x00000000),
      /* AX*/  DUP2(0x00000000),
      /* BX*/  DUP2(0x00000000),
      /* CX*/  DUP2(0x00000000),
      /* DX*/  DUP2(0x00000000),
      /* EX*/  DUP2(0x00000000),
      /* FX*/  DUP2(0x00007FFF)
   },
   //arm7
   {
      /* 0X*/  DUP2(0x00003FFF),
      /* 1X*/  DUP2(0x00000000),
      /* 2X*/  DUP2(0x003FFFFF),
      /* 3X*/       0x00007FFF,
                   0x0000FFFF,
      /* 4X*/       0x00000000,
                   0x0000FFFF,
      /* 5X*/  DUP2(0x00000000),
      /* 6X*/      0x0003FFFF,
                0x00000000,
      /* 7X*/  DUP2(0x00000000),
      /* 8X*/  DUP2(0x00000000),
      /* 9X*/  DUP2(0x00000000),
      /* AX*/  DUP2(0x00000000),
      /* BX*/  DUP2(0x00000000),
      /* CX*/  DUP2(0x00000000),
      /* DX*/  DUP2(0x00000000),
      /* EX*/  DUP2(0x00000000),
      /* FX*/  DUP2(0x00000000)
      }
};

static void init_jit_mem()
{
   static bool inited = false;  
   if(inited)
      return;
   inited = true;
   for(int proc=0; proc<2; proc++)
      for(int i=0; i<0x4000; i++) {
         uintptr_t *base = JIT_MEM[proc][i>>9];
         if (base == s_emptyPage)
            JIT.JIT_MEM[proc][i] = s_emptyPage;
         else
            JIT.JIT_MEM[proc][i] = base ? base + (((i<<14) & JIT_MASK[proc][i>>9]) >> 1) : 0;
      }
   
   currentBlock.init(); 
} 

// Point every mirror of a main RAM page at the same slots, for both CPUs.
static void map_main_page(u32 page, uintptr_t *slots)
{
	for (int proc = 0; proc < 2; proc++)
		for (u32 i = (0x02000000 >> 14) + page; i < (0x03000000 >> 14); i += JIT_MAIN_PAGES)
			JIT.JIT_MEM[proc][i] = slots;
}

static void arm_jit_set_func(u32 adr, u32 proc, uintptr_t fn)
{
	if ((adr & 0x0F000000) == 0x02000000) {
		const u32 page = (adr >> 14) & (JIT_MAIN_PAGES - 1);
		if (!s_mainPages[page]) {
			uintptr_t *slots = (uintptr_t *)memalign(64, JIT_PAGE_SLOTS * sizeof(uintptr_t));
			// Out of memory: this instruction just gets decoded again next time.
			if (!slots)
				return;
			memset(slots, 0, JIT_PAGE_SLOTS * sizeof(uintptr_t));
			s_mainPages[page] = slots;
			map_main_page(page, slots);
		}
	}
	JIT_COMPILED_FUNC(adr, proc) = fn;
}

extern "C" void pspnds_jit_invalidate_back(u32 proc, u32 adr)
{
	adr &= 0x0FFFFFFC;
	for (u32 i = 0; i <= pspnds_jit_lookback; i++, adr -= 2) {
		uintptr_t *page = JIT.JIT_MEM[proc][(adr & 0x0FFFFFFF) >> 14];
		if (page && page[(adr & 0x3FFE) >> 1])
			page[(adr & 0x3FFE) >> 1] = 0;
	}
}

bool pspnds_jit_groups = false;
static bool s_groupsWanted = true;

void arm_jit_set_groups(bool enable) { s_groupsWanted = enable; }

template<int PROCNUM> static u32 compile_now();
bool pspnds_jit_direct = true;
static void init_run_env();

// Entries for an instruction in the middle of a group, when something jumps there or
// a timeslice ends there. The first visit only interprets it, the next one compiles it.
// Main RAM entries are shared by both CPUs, so these ask which one is running.
static u32 group_inner_again(u32, u32, u32, u32 proc)
{
	return proc ? compile_now<1>() : compile_now<0>();
}

static u32 group_inner(u32, u32, u32 adr, u32 proc);

// What goes in the slots for these two. Units need them wrapped, see arm_jit_run.S.
static uintptr_t s_inner = (uintptr_t)group_inner, s_innerAgain = (uintptr_t)group_inner_again;

bool pspnds_jit_units = false;
static bool s_unitsWanted = true;
ArmRunEnv arm_jit_env[2];

void arm_jit_set_units(bool enable) { s_unitsWanted = enable; }

extern "C" void arm_jit_inner();
extern "C" void arm_jit_inner_again();
extern "C" u32 arm_jit_group_inner(u32 a, u32 b, u32 adr, u32 proc) { return group_inner(a, b, adr, proc); }
extern "C" u32 arm_jit_group_inner_again(u32 a, u32 b, u32 adr, u32 proc) { return group_inner_again(a, b, adr, proc); }

// Lines whose units keep being overwritten. Compiling a unit costs far more than running
// it a few times, so after JIT_MAX_BREAKS in about a second a line is interpreted.
enum { JIT_MAX_BREAKS = 16 };
struct LineBreaks { u32 line; u16 second; u16 count; };
static LineBreaks s_breaks[256];

static LineBreaks &line_breaks(u32 proc, u32 adr)
{
	const u32 line = ((adr & 0x0FFFFFFF) >> 5) | (proc << 31);
	LineBreaks &b = s_breaks[line & 255];
	const u16 second = (u16)(nds_timer >> 26);
	if (b.line != line || b.second != second) {
		b.line = line;
		b.second = second;
		b.count = 0;
	}
	return b;
}

// A write landed on compiled code at adr. Groups never leave their 32-byte line, so
// every group covering adr starts in the slots before it. These slots may themselves be
// inside a group that ends before adr, so they must not become empty.
extern "C" void pspnds_jit_break_groups(u32 proc, u32 adr)
{
	uintptr_t *page = JIT.JIT_MEM[proc][(adr & 0x0FFFFFFF) >> 14];
	const u32 slot = (adr & 0x3FFE) >> 1;
	// The rest of the line can branch back into the unit that covers adr.
	const u32 end = pspnds_jit_units ? (slot | 15) + 1 : slot;
	bool code = false;
	for (u32 i = slot & ~15u; i < end; i++)
		if (page[i]) {
			code |= page[i] != s_innerAgain;
			page[i] = s_innerAgain;
		}
	if (code && pspnds_jit_units)
		line_breaks(proc, adr).count++;
}

static bool thumb = false;
static uint32_t pc = 0;

static u32 instr_attributes(u32 opcode)
{
   return thumb ? thumb_attributes[opcode>>6]
                : instruction_attributes[INSTRUCTION_INDEX(opcode)];
}

static bool instr_is_conditional(u32 opcode)
{
	if(thumb) return false;
	
	return !(CONDITION(opcode) == 0xE
	         || (CONDITION(opcode) == 0xF && CODE(opcode) == 5));
}

static bool instr_is_branch(u32 opcode)
{ 
   u32 x = instr_attributes(opcode);
   if(thumb)
      return (x & BRANCH_ALWAYS)
          || ((x & BRANCH_POS0) && ((opcode&7) | ((opcode>>4)&8)) == 15)
          || (x & BRANCH_SWI)
          || (x & JIT_BYPASS);
   else
      return (x & BRANCH_ALWAYS)
          || ((x & BRANCH_POS12) && REG_POS(opcode,12) == 15)
          || ((x & BRANCH_LDM) && BIT15(opcode))
          || (x & BRANCH_SWI)
          || (x & JIT_BYPASS);
}

enum INSTR_R { DYNAREC, INTERPRET };

typedef INSTR_R (*DynaCompiler)(uint32_t pc, uint32_t opcode);

#define disable_op(name, PREOP, ...) static INSTR_R ARM_OP_##name##_##PREOP (uint32_t pc, const u32 i) { return INTERPRET; }

#define ARM_OP_REG_(name, PREOP, _rd) \
   static INSTR_R ARM_OP_##name##_##PREOP (uint32_t pc, const u32 i)\
   {\
      currentBlock.addOP(OP_##name, pc, _rd, REG_POS(i,16), (REG_POS(i,8) << 8 | REG_POS(i, 0)), 0, PRE_OP_##PREOP, instr_is_conditional(i) ? CONDITION(i) : -1);\
      return DYNAREC; \
   }

#define ARM_OP_IMM_(name, PREOP, _rd) \
   static INSTR_R ARM_OP_##name##_##PREOP (uint32_t pc, const u32 i)\
   {\
      currentBlock.addOP(OP_##name, pc, _rd, REG_POS(i,16), REG_POS(i, 0), ((i>>7)&0x1F), PRE_OP_##PREOP, instr_is_conditional(i) ? CONDITION(i) : -1);\
      return DYNAREC; \
   }

#define ARM_OP_IMM(name, PREOP) ARM_OP_IMM_(name, PREOP, REG_POS(i,12))
#define ARM_OP_REG(name, PREOP) ARM_OP_REG_(name, PREOP, REG_POS(i,12))

#define ARM_OP_REG_S(name, PREOP) \
   static INSTR_R ARM_OP_##name##_##PREOP (uint32_t pc, const u32 i)\
   {\
      if (REG_POS(i, 12) == 15) return INTERPRET; \
      currentBlock.addOP(OP_##name, pc, REG_POS(i,12), REG_POS(i,16), (REG_POS(i,8) << 8 | REG_POS(i, 0)), 0, PRE_OP_##PREOP, instr_is_conditional(i) ? CONDITION(i) : -1);\
      return DYNAREC; \
   }

#define ARM_OP_IMM_S(name, PREOP) \
   static INSTR_R ARM_OP_##name##_##PREOP (uint32_t pc, const u32 i)\
   {\
      if (REG_POS(i, 12) == 15) return INTERPRET; \
      currentBlock.addOP(OP_##name, pc, REG_POS(i,12), REG_POS(i,16), REG_POS(i, 0), ((i>>7)&0x1F), PRE_OP_##PREOP, instr_is_conditional(i) ? CONDITION(i) : -1);\
      return DYNAREC; \
   }

#define ARM_OP_UNDEF(T) \
   static const DynaCompiler ARM_OP_##T##_LSL_IMM = 0; \
   static const DynaCompiler ARM_OP_##T##_LSL_REG = 0; \
   static const DynaCompiler ARM_OP_##T##_LSR_IMM = 0; \
   static const DynaCompiler ARM_OP_##T##_LSR_REG = 0; \
   static const DynaCompiler ARM_OP_##T##_ASR_IMM = 0; \
   static const DynaCompiler ARM_OP_##T##_ASR_REG = 0; \
   static const DynaCompiler ARM_OP_##T##_ROR_IMM = 0; \
   static const DynaCompiler ARM_OP_##T##_ROR_REG = 0; \
   static const DynaCompiler ARM_OP_##T##_IMM_VAL = 0

ARM_OP_IMM(AND, LSL_IMM)
ARM_OP_REG(AND, LSL_REG)
ARM_OP_IMM(AND, LSR_IMM)
ARM_OP_REG(AND, LSR_REG)
ARM_OP_IMM(AND, ASR_IMM)

static INSTR_R ARM_OP_AND_ASR_REG (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_AND_ROR_IMM (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_AND_ROR_REG (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_AND_IMM_VAL (uint32_t pc, const u32 i) 
{ 
   currentBlock.addOP(OP_AND, pc, REG_POS(i,12), REG_POS(i,16), -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}


ARM_OP_IMM(EOR, LSL_IMM)
ARM_OP_REG(EOR, LSL_REG)
ARM_OP_IMM(EOR, LSR_IMM)
ARM_OP_REG(EOR, LSR_REG)
ARM_OP_IMM(EOR, ASR_IMM)
static INSTR_R ARM_OP_EOR_ASR_REG (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_EOR_ROR_IMM (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_EOR_ROR_REG (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_EOR_IMM_VAL (uint32_t pc, const u32 i) 
{ 
   currentBlock.addOP(OP_EOR, pc, REG_POS(i,12), REG_POS(i,16), -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}


ARM_OP_IMM(ORR, LSL_IMM)
ARM_OP_REG(ORR, LSL_REG)
ARM_OP_IMM(ORR, LSR_IMM)
ARM_OP_REG(ORR, LSR_REG)
ARM_OP_IMM(ORR, ASR_IMM)
static INSTR_R ARM_OP_ORR_ASR_REG (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ORR_ROR_IMM (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ORR_ROR_REG (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ORR_IMM_VAL (uint32_t pc, const u32 i) 
{ 
   currentBlock.addOP(OP_ORR, pc, REG_POS(i,12), REG_POS(i,16), -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}
 
ARM_OP_IMM(ADD, LSL_IMM)
ARM_OP_REG(ADD, LSL_REG)
ARM_OP_IMM(ADD, LSR_IMM)
ARM_OP_REG(ADD, LSR_REG)
ARM_OP_IMM(ADD, ASR_IMM)
static INSTR_R ARM_OP_ADD_ASR_REG (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADD_ROR_IMM (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADD_ROR_REG (uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADD_IMM_VAL (uint32_t pc, const u32 i) 
{ 
   currentBlock.addOP(OP_ADD, pc, REG_POS(i,12), REG_POS(i,16), -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

ARM_OP_IMM(SUB, LSL_IMM)
ARM_OP_REG(SUB, LSL_REG)
ARM_OP_IMM(SUB, LSR_IMM) 
ARM_OP_REG(SUB, LSR_REG)
ARM_OP_IMM(SUB, ASR_IMM)
static INSTR_R ARM_OP_SUB_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SUB_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SUB_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SUB_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   currentBlock.addOP(OP_SUB, pc, REG_POS(i,12), REG_POS(i,16), -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

ARM_OP_IMM(BIC, LSL_IMM)
ARM_OP_REG(BIC, LSL_REG)
ARM_OP_IMM(BIC, LSR_IMM) 
ARM_OP_REG(BIC, LSR_REG)
ARM_OP_IMM(BIC, ASR_IMM)
static INSTR_R ARM_OP_BIC_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_BIC_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_BIC_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_BIC_IMM_VAL(uint32_t pc, const u32 i)
{ 
   currentBlock.addOP(OP_AND, pc, REG_POS(i,12), REG_POS(i,16), -1, ~ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}



static INSTR_R ARM_OP_SBC_LSL_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SBC_LSL_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SBC_LSR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SBC_LSR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SBC_ASR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SBC_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SBC_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SBC_IMM_VAL(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_SBC_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }



ARM_OP_IMM(RSB, LSL_IMM)
ARM_OP_REG(RSB, LSL_REG)
ARM_OP_IMM(RSB, LSR_IMM)
ARM_OP_REG(RSB, LSR_REG)
ARM_OP_IMM(RSB, ASR_IMM)
static INSTR_R ARM_OP_RSB_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSB_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSB_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSB_IMM_VAL(uint32_t pc, const u32 i) 
{
   currentBlock.addOP(OP_RSB, pc, REG_POS(i,12), REG_POS(i,16), -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}



static INSTR_R ARM_OP_RSC_LSL_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSC_LSL_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSC_LSR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSC_LSR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSC_ASR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSC_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSC_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSC_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_RSC_IMM_VAL(uint32_t pc, const u32 i) { return INTERPRET; }

static INSTR_R ARM_OP_ADC_LSL_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADC_LSL_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADC_LSR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADC_LSR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADC_ASR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADC_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADC_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADC_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ADC_IMM_VAL(uint32_t pc, const u32 i) { return INTERPRET; }
 
//-----------------------------------------------------------------------------
//   MOV
//-----------------------------------------------------------------------------
 
static INSTR_R ARM_OP_MOV_LSL_IMM (uint32_t pc, const u32 i)
{
   if (i == 0xE1A00000)
      currentBlock.addOP(OP_NOP, pc, 0, 0, 0, 0, PRE_OP_NONE, -1);
   else
      currentBlock.addOP(OP_MOV, pc, REG_POS(i,12), REG_POS(i,16), REG_POS(i, 0), ((i>>7)&0x1F), PRE_OP_LSL_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   
   return DYNAREC; 
}


ARM_OP_REG(MOV, LSL_REG)
ARM_OP_IMM(MOV, LSR_IMM)
ARM_OP_REG(MOV, LSR_REG)
ARM_OP_IMM(MOV, ASR_IMM)
static INSTR_R ARM_OP_MOV_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MOV_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MOV_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MOV_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   currentBlock.addOP(OP_MOV, pc, REG_POS(i,12), -1, -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

//-----------------------------------------------------------------------------
//   MVN
//-----------------------------------------------------------------------------

ARM_OP_IMM(MVN, LSL_IMM)
ARM_OP_REG(MVN, LSL_REG)
ARM_OP_IMM(MVN, LSR_IMM)
ARM_OP_REG(MVN, LSR_REG)
ARM_OP_IMM(MVN, ASR_IMM)
static INSTR_R ARM_OP_MVN_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MVN_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MVN_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MVN_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   currentBlock.addOP(OP_MOV, pc, REG_POS(i,12), -1, -1, ~ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}


//-----------------------------------------------------------------------------
//   CMP
//-----------------------------------------------------------------------------


#define use_flagOPS
#ifdef use_flagOPS
/*
ARM_OP_IMM_(CMP, LSL_IMM, -1)
ARM_OP_REG_(CMP, LSL_REG, -1)
ARM_OP_IMM_(CMP, LSR_IMM, -1)
ARM_OP_REG_(CMP, LSR_REG, -1)
ARM_OP_IMM_(CMP, ASR_IMM, -1)
static INSTR_R ARM_OP_CMP_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; } 
static INSTR_R ARM_OP_CMP_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   currentBlock.addOP(OP_CMP, pc, -1, REG_POS(i,16), -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}*/

static INSTR_R ARM_OP_CMP_LSL_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_LSL_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_LSR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_LSR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_ASR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_CMP_IMM_VAL(uint32_t pc, const u32 i) { return INTERPRET; }

static INSTR_R ARM_OP_TST_LSL_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_LSL_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_LSR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_LSR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_ASR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_IMM_VAL(uint32_t pc, const u32 i) { return INTERPRET; }
/*/
ARM_OP_IMM_(TST, LSL_IMM, -1)
ARM_OP_REG_(TST, LSL_REG, -1)
ARM_OP_IMM_(TST, LSR_IMM, -1)
ARM_OP_REG_(TST, LSR_REG, -1)
ARM_OP_IMM_(TST, ASR_IMM, -1)
static INSTR_R ARM_OP_TST_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_TST_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   currentBlock.addOP(OP_TST, pc, -1, REG_POS(i,16), -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}*/

static INSTR_R ARM_OP_AND_S_LSL_IMM(uint32_t pc, const u32 i)
{
   if (REG_POS(i, 12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_AND_S, pc, REG_POS(i, 12), REG_POS(i,16), REG_POS(i, 0), ((i>>7)&0x1F), PRE_OP_LSL_IMM, instr_is_conditional(i) ? CONDITION(i) : -1);
   return DYNAREC;
}
ARM_OP_REG_S(AND_S, LSL_REG)
ARM_OP_IMM_S(AND_S, LSR_IMM)
ARM_OP_REG_S(AND_S, LSR_REG)
ARM_OP_IMM_S(AND_S, ASR_IMM)
static INSTR_R ARM_OP_AND_S_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_AND_S_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_AND_S_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_AND_S_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   if (REG_POS(i, 12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_AND_S, pc, REG_POS(i, 12), REG_POS(i,16), (i>>7)&0x1E, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_ORR_S_LSL_IMM(uint32_t pc, const u32 i)
{
   if (REG_POS(i, 12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_ORR_S, pc, REG_POS(i, 12), REG_POS(i,16), REG_POS(i, 0), ((i>>7)&0x1F), PRE_OP_LSL_IMM, instr_is_conditional(i) ? CONDITION(i) : -1);
   return DYNAREC;
}
ARM_OP_REG_S(ORR_S, LSL_REG)
ARM_OP_IMM_S(ORR_S, LSR_IMM)
ARM_OP_REG_S(ORR_S, LSR_REG)
ARM_OP_IMM_S(ORR_S, ASR_IMM)
static INSTR_R ARM_OP_ORR_S_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ORR_S_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ORR_S_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_ORR_S_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   if (REG_POS(i, 12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_ORR_S, pc, REG_POS(i, 12), REG_POS(i,16), (i>>7)&0x1E, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}


static INSTR_R ARM_OP_EOR_S_LSL_IMM(uint32_t pc, const u32 i)
{
   if (REG_POS(i, 12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_EOR_S, pc, REG_POS(i, 12), REG_POS(i,16), REG_POS(i, 0), ((i>>7)&0x1F), PRE_OP_LSL_IMM, instr_is_conditional(i) ? CONDITION(i) : -1);
   return DYNAREC;
}
ARM_OP_REG_S(EOR_S, LSL_REG)
ARM_OP_IMM_S(EOR_S, LSR_IMM)
ARM_OP_REG_S(EOR_S, LSR_REG)
ARM_OP_IMM_S(EOR_S, ASR_IMM)
static INSTR_R ARM_OP_EOR_S_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_EOR_S_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_EOR_S_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_EOR_S_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   if (REG_POS(i, 12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_EOR_S, pc, REG_POS(i, 12), REG_POS(i,16), (i>>7)&0x1E, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_MOV_S_LSL_IMM(uint32_t pc, const u32 i)
{
   if (REG_POS(i, 12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_MOV_S, pc, REG_POS(i, 12), -1, REG_POS(i, 0), ((i>>7)&0x1F), PRE_OP_LSL_IMM, instr_is_conditional(i) ? CONDITION(i) : -1);
   return DYNAREC;
}
ARM_OP_REG_S(MOV_S, LSL_REG)
ARM_OP_IMM_S(MOV_S, LSR_IMM)
ARM_OP_REG_S(MOV_S, LSR_REG)
ARM_OP_IMM_S(MOV_S, ASR_IMM)
static INSTR_R ARM_OP_MOV_S_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MOV_S_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MOV_S_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MOV_S_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   if (REG_POS(i, 12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_MOV_S, pc, REG_POS(i, 12), -1, (i>>7)&0x1E, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

ARM_OP_IMM_S(MVN_S, LSL_IMM)
ARM_OP_REG_S(MVN_S, LSL_REG)
ARM_OP_IMM_S(MVN_S, LSR_IMM)
ARM_OP_REG_S(MVN_S, LSR_REG)
ARM_OP_IMM_S(MVN_S, ASR_IMM)
static INSTR_R ARM_OP_MVN_S_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MVN_S_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MVN_S_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; }
static INSTR_R ARM_OP_MVN_S_IMM_VAL(uint32_t pc, const u32 i) 
{ 
   if (REG_POS(i, 12) == 15)
      return INTERPRET;
   // The carry comes from the constant before it is inverted.
   if ((i>>7)&0x1E)
      return INTERPRET;
   currentBlock.addOP(OP_MOV_S, pc, REG_POS(i, 12), -1, (i>>7)&0x1E, ~ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

#else
   
   ARM_OP_UNDEF(AND_S);
   ARM_OP_UNDEF(EOR_S);
   ARM_OP_UNDEF(ORR_S);
   ARM_OP_UNDEF(MOV_S);
   ARM_OP_UNDEF(MVN_S);
   ARM_OP_UNDEF(CMP );
   ARM_OP_UNDEF(TST );
#endif

static INSTR_R arm_op_s_shift(uint32_t pc, const u32 i, op opcode, int rd, int rs1, int rs2, int imm, opType preop)
{
   if (rd == 15)
      return INTERPRET;
   currentBlock.addOP(opcode, pc, rd, rs1, rs2, imm, preop, instr_is_conditional(i) ? CONDITION(i) : -1);
   return DYNAREC;
}

#define ARM_OP_S_FORMS(name, opcode) \
static INSTR_R ARM_OP_##name##_LSL_IMM(uint32_t pc, const u32 i) { return arm_op_s_shift(pc, i, opcode, REG_POS(i,12), REG_POS(i,16), REG_POS(i,0), ((i>>7)&0x1F), PRE_OP_LSL_IMM); } \
static INSTR_R ARM_OP_##name##_LSL_REG(uint32_t pc, const u32 i) { return arm_op_s_shift(pc, i, opcode, REG_POS(i,12), REG_POS(i,16), (REG_POS(i,8) << 8 | REG_POS(i,0)), 0, PRE_OP_LSL_REG); } \
static INSTR_R ARM_OP_##name##_LSR_IMM(uint32_t pc, const u32 i) { return arm_op_s_shift(pc, i, opcode, REG_POS(i,12), REG_POS(i,16), REG_POS(i,0), ((i>>7)&0x1F), PRE_OP_LSR_IMM); } \
static INSTR_R ARM_OP_##name##_LSR_REG(uint32_t pc, const u32 i) { return arm_op_s_shift(pc, i, opcode, REG_POS(i,12), REG_POS(i,16), (REG_POS(i,8) << 8 | REG_POS(i,0)), 0, PRE_OP_LSR_REG); } \
static INSTR_R ARM_OP_##name##_ASR_IMM(uint32_t pc, const u32 i) { return arm_op_s_shift(pc, i, opcode, REG_POS(i,12), REG_POS(i,16), REG_POS(i,0), ((i>>7)&0x1F), PRE_OP_ASR_IMM); } \
static INSTR_R ARM_OP_##name##_ASR_REG(uint32_t pc, const u32 i) { return INTERPRET; } \
static INSTR_R ARM_OP_##name##_ROR_IMM(uint32_t pc, const u32 i) { return INTERPRET; } \
static INSTR_R ARM_OP_##name##_ROR_REG(uint32_t pc, const u32 i) { return INTERPRET; } \
static INSTR_R ARM_OP_##name##_IMM_VAL(uint32_t pc, const u32 i) { return arm_op_s_shift(pc, i, opcode, REG_POS(i,12), REG_POS(i,16), -1, ROR((i&0xFF), (i>>7)&0x1E), PRE_OP_IMM); }

ARM_OP_S_FORMS(SUB_S, OP_SUB_S)
ARM_OP_S_FORMS(ADD_S, OP_ADD_S)
ARM_OP_UNDEF(RSB_S);
ARM_OP_UNDEF(ADC_S);
ARM_OP_UNDEF(SBC_S);
ARM_OP_UNDEF(RSC_S);
ARM_OP_UNDEF(TEQ  );
ARM_OP_UNDEF(CMN  );
//ARM_OP_UNDEF(ORR_S);
//ARM_OP_UNDEF(MOV_S);
ARM_OP_UNDEF(BIC_S);
//ARM_OP_UNDEF(MVN_S);

static INSTR_R ARM_OP_MUL(uint32_t pc, const u32 i) 
{
   currentBlock.addOP(OP_MUL, pc, REG_POS(i,16), REG_POS(i,0), REG_POS(i,8), -1, PRE_OP_NONE, instr_is_conditional(i) ? CONDITION(i) : -1);
   return DYNAREC; 
} 

static INSTR_R ARM_OP_MLA(uint32_t pc, const u32 i) {
   return INTERPRET;
}


static INSTR_R ARM_OP_UMULL(uint32_t pc, const u32 i) {
   return INTERPRET;
}

static INSTR_R ARM_OP_SMULL(uint32_t pc, const u32 i) {
   return INTERPRET;
}

static INSTR_R ARM_OP_UMLAL(uint32_t pc, const u32 i) {
   return INTERPRET;
}

#define ARM_OP_MUL_S 0
#define ARM_OP_MLA_S 0
#define ARM_OP_MLA_S 0
#define ARM_OP_MUL_S 0

#define ARM_OP_UMULL_S     0
#define ARM_OP_UMLAL_S     0
#define ARM_OP_SMULL_S     0
#define ARM_OP_SMLAL       0
#define ARM_OP_SMLAL_S     0

#define ARM_OP_SMUL_B_B    0
#define ARM_OP_SMUL_T_B    0
#define ARM_OP_SMUL_B_T    0
#define ARM_OP_SMUL_T_T    0

#define ARM_OP_SMLA_B_B    0
#define ARM_OP_SMLA_T_B    0
#define ARM_OP_SMLA_B_T    0
#define ARM_OP_SMLA_T_T    0

#define ARM_OP_SMULW_B     0
#define ARM_OP_SMULW_T     0
#define ARM_OP_SMLAW_B     0
#define ARM_OP_SMLAW_T     0

#define ARM_OP_SMLAL_B_B   0
#define ARM_OP_SMLAL_T_B   0
#define ARM_OP_SMLAL_B_T   0
#define ARM_OP_SMLAL_T_T   0

#define ARM_OP_QADD        0
#define ARM_OP_QSUB        0
#define ARM_OP_QDADD       0
#define ARM_OP_QDSUB       0

//#define ARM_OP_CLZ         0
static INSTR_R ARM_OP_CLZ(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_CLZ, pc, REG_POS(i,12), REG_POS(i,0), -1, -1, PRE_OP_NONE, instr_is_conditional(i) ? CONDITION(i) : -1);
   return DYNAREC; 
}

#define ARM_MEM_OP_DEF2(T, Q) \
   static const DynaCompiler ARM_OP_##T##_M_LSL_##Q = 0; \
   static const DynaCompiler ARM_OP_##T##_P_LSL_##Q = 0; \
   static const DynaCompiler ARM_OP_##T##_M_LSR_##Q = 0; \
   static const DynaCompiler ARM_OP_##T##_P_LSR_##Q = 0; \
   static const DynaCompiler ARM_OP_##T##_M_ASR_##Q = 0; \
   static const DynaCompiler ARM_OP_##T##_P_ASR_##Q = 0; \
   static const DynaCompiler ARM_OP_##T##_M_ROR_##Q = 0; \
   static const DynaCompiler ARM_OP_##T##_P_ROR_##Q = 0; \

#define ARM_MEM_OP_LSL0_OFF(T) \
   static const DynaCompiler ARM_OP_##T##_M_LSR_IMM_OFF = 0; \
   static const DynaCompiler ARM_OP_##T##_P_LSR_IMM_OFF = 0; \
   static const DynaCompiler ARM_OP_##T##_M_ASR_IMM_OFF = 0; \
   static const DynaCompiler ARM_OP_##T##_P_ASR_IMM_OFF = 0; \
   static const DynaCompiler ARM_OP_##T##_M_ROR_IMM_OFF = 0; \
   static const DynaCompiler ARM_OP_##T##_P_ROR_IMM_OFF = 0;

#define ARM_MEM_OP_DEF(T) \
   ARM_MEM_OP_DEF2(T, IMM_OFF_PREIND); \
   ARM_MEM_OP_LSL0_OFF(T); \
   ARM_MEM_OP_DEF2(T, IMM_OFF_POSTIND)

ARM_MEM_OP_DEF(STR);
ARM_MEM_OP_DEF(LDR);
ARM_MEM_OP_DEF(STRB);
ARM_MEM_OP_DEF(LDRB);

static INSTR_R arm_mem_reg_lsl0(uint32_t pc, const u32 i, op opcode, bool load, bool minus)
{
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   u32 shift = (i >> 7) & 0x1F;
   opType off = minus ? PRE_OP_REG_OFF_M : PRE_OP_REG_OFF;
   if (load)
      currentBlock.addOP(opcode, pc, REG_POS(i,12), REG_POS(i,16), REG_POS(i,0), shift, off, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   else
      currentBlock.addOP(opcode, pc, REG_POS(i,16), REG_POS(i,12), REG_POS(i,0), shift, off, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_LDR_P_LSL_IMM_OFF(uint32_t pc, const u32 i) { return arm_mem_reg_lsl0(pc, i, OP_LDR, true, false); }
static INSTR_R ARM_OP_STR_P_LSL_IMM_OFF(uint32_t pc, const u32 i) { return arm_mem_reg_lsl0(pc, i, OP_STR, false, false); }
static INSTR_R ARM_OP_LDRB_P_LSL_IMM_OFF(uint32_t pc, const u32 i) { return arm_mem_reg_lsl0(pc, i, OP_LDRB, true, false); }
static INSTR_R ARM_OP_STRB_P_LSL_IMM_OFF(uint32_t pc, const u32 i) { return arm_mem_reg_lsl0(pc, i, OP_STRB, false, false); }
static INSTR_R ARM_OP_LDR_M_LSL_IMM_OFF(uint32_t pc, const u32 i) { return arm_mem_reg_lsl0(pc, i, OP_LDR, true, true); }
static INSTR_R ARM_OP_STR_M_LSL_IMM_OFF(uint32_t pc, const u32 i) { return arm_mem_reg_lsl0(pc, i, OP_STR, false, true); }
static INSTR_R ARM_OP_LDRB_M_LSL_IMM_OFF(uint32_t pc, const u32 i) { return arm_mem_reg_lsl0(pc, i, OP_LDRB, true, true); }
static INSTR_R ARM_OP_STRB_M_LSL_IMM_OFF(uint32_t pc, const u32 i) { return arm_mem_reg_lsl0(pc, i, OP_STRB, false, true); } 


inline bool isMainMemory(u32 addr)
{
   return ((addr & 0x0F000000) == 0x02000000) && ((addr&(~0x3FFF)) != MMU.DTCMRegion);
}

inline bool isDTCM(u32 addr)
{
   return (addr<0x02000000) && block_procnum == ARMCPU_ARM9;
}

static INSTR_R ARM_OP_STR_P_IMM_OFF_PREIND(uint32_t pc, const u32 i){
   currentBlock.addOP(OP_STR, pc, REG_POS(i,16), REG_POS(i,12), -1,  ((i)&0xFFF), PRE_OP_PRE_P, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_STR_M_IMM_OFF_PREIND(uint32_t pc, const u32 i){
   currentBlock.addOP(OP_STR, pc, REG_POS(i,16), REG_POS(i,12), -1,  ((i)&0xFFF), PRE_OP_PRE_M, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_STR_M_IMM_OFF(uint32_t pc, const u32 i){
   currentBlock.addOP(OP_STR, pc, REG_POS(i,16), REG_POS(i,12), -1, -((i)&0xFFF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_STR_P_IMM_OFF(uint32_t pc, const u32 i){
   currentBlock.addOP(OP_STR, pc, REG_POS(i,16), REG_POS(i,12), -1, ((i)&0xFFF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_STR_M_IMM_OFF_POSTIND(uint32_t pc, const u32 i){
   currentBlock.addOP(OP_STR, pc, REG_POS(i,16), REG_POS(i,12), -1,  ((i)&0xFFF), PRE_OP_POST_M, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_STR_P_IMM_OFF_POSTIND(uint32_t pc, const u32 i){
   currentBlock.addOP(OP_STR, pc, REG_POS(i,16), REG_POS(i,12), -1,  ((i)&0xFFF), PRE_OP_POST_P, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_LDR_M_IMM_OFF_PREIND(uint32_t pc, const u32 i){

   if (REG_POS(i,12) == 15)
      return INTERPRET;

   u32 addr = _ARMPROC.R[REG_POS(i,16)];

   currentBlock.addOP(OP_LDR, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_PRE_M, instr_is_conditional(i) ? CONDITION(i) : -1, isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_LDR_P_IMM_OFF_PREIND(uint32_t pc, const u32 i){

   if (REG_POS(i,12) == 15)
      return INTERPRET;

   u32 addr = _ARMPROC.R[REG_POS(i,16)];

   currentBlock.addOP(OP_LDR, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_PRE_P, instr_is_conditional(i) ? CONDITION(i) : -1, isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_LDR_M_IMM_OFF(uint32_t pc, const u32 i){

   if (REG_POS(i,12) == 15) 
      return INTERPRET;

   u32 addr = _ARMPROC.R[REG_POS(i,16)];

   currentBlock.addOP(OP_LDR, pc, REG_POS(i,12), REG_POS(i,16), -1, -((i)&0xFFF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1, isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_LDR_P_IMM_OFF(uint32_t pc, const u32 i){

   if (REG_POS(i,12) == 15)
      return INTERPRET;

   u32 addr = _ARMPROC.R[REG_POS(i,16)] + ((i)&0xFFF);

   /*if (isDTCM(addr))
      currentBlock.addOP(OP_LDR, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_DIRECTDTCM);
   else*/
      currentBlock.addOP(OP_LDR, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1, isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   
   return DYNAREC; 
}

static INSTR_R ARM_OP_LDR_M_IMM_OFF_POSTIND(uint32_t pc, const u32 i){

   if (REG_POS(i,12) == 15)
      return INTERPRET;

   u32 addr = _ARMPROC.R[REG_POS(i,16)];

   currentBlock.addOP(OP_LDR, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_POST_M, instr_is_conditional(i) ? CONDITION(i) : -1,isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_LDR_P_IMM_OFF_POSTIND(uint32_t pc, const u32 i){

   if (REG_POS(i,12) == 15)
      return INTERPRET;

   u32 addr = _ARMPROC.R[REG_POS(i,16)];

   currentBlock.addOP(OP_LDR, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_POST_P, instr_is_conditional(i) ? CONDITION(i) : -1, isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_STRB_M_IMM_OFF_PREIND(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRB, pc, REG_POS(i,16), REG_POS(i,12), -1, ((i)&0xFFF), PRE_OP_PRE_M, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_STRB_P_IMM_OFF_PREIND(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRB, pc, REG_POS(i,16), REG_POS(i,12), -1, ((i)&0xFFF), PRE_OP_PRE_P, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_STRB_M_IMM_OFF(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRB, pc, REG_POS(i,16), REG_POS(i,12), -1, -((i)&0xFFF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_STRB_P_IMM_OFF(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRB, pc, REG_POS(i,16), REG_POS(i,12), -1, ((i)&0xFFF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_STRB_M_IMM_OFF_POSTIND(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRB, pc, REG_POS(i,16), REG_POS(i,12), -1, ((i)&0xFFF), PRE_OP_POST_M, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_STRB_P_IMM_OFF_POSTIND(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRB, pc, REG_POS(i,16), REG_POS(i,12), -1, ((i)&0xFFF), PRE_OP_POST_P, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_LDRB_M_IMM_OFF_PREIND(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_LDRB, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_PRE_M, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_LDRB_P_IMM_OFF_PREIND(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_LDRB, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_PRE_P, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_LDRB_M_IMM_OFF(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_LDRB, pc, REG_POS(i,12), REG_POS(i,16), -1, -((i)&0xFFF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_LDRB_P_IMM_OFF(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_LDRB, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_LDRB_M_IMM_OFF_POSTIND(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_LDRB, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_POST_M, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}
static INSTR_R ARM_OP_LDRB_P_IMM_OFF_POSTIND(uint32_t pc, const u32 i){
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_LDRB, pc, REG_POS(i,12), REG_POS(i,16), -1, ((i)&0xFFF), PRE_OP_POST_P, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}


#define ARM_MEM_HALF_OP_DEF2(T, P) \
   static const DynaCompiler ARM_OP_##T##_##P##M_REG_OFF = 0; \
   static const DynaCompiler ARM_OP_##T##_##P##P_REG_OFF = 0; \
   static const DynaCompiler ARM_OP_##T##_##P##M_IMM_OFF = 0; \
   static const DynaCompiler ARM_OP_##T##_##P##P_IMM_OFF = 0

#define ARM_MEM_HALF_OP_DEF(T) \
   ARM_MEM_HALF_OP_DEF2(T, POS_INDE_); \
   ARM_MEM_HALF_OP_DEF2(T, ); \
   ARM_MEM_HALF_OP_DEF2(T, PRE_INDE_)


//ARM_MEM_HALF_OP_DEF(STRH);
//ARM_MEM_HALF_OP_DEF(LDRH);
ARM_MEM_HALF_OP_DEF(STRSB); 
ARM_MEM_HALF_OP_DEF(LDRSB);
ARM_MEM_HALF_OP_DEF(STRSH);
ARM_MEM_HALF_OP_DEF(LDRSH);

static INSTR_R ARM_OP_STRH_P_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   u32 addr = _ARMPROC.R[REG_POS(i,16)];

   currentBlock.addOP(OP_STRH, pc, REG_POS(i, 16), REG_POS(i,12), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,  isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   return DYNAREC; 
}
static INSTR_R ARM_OP_STRH_M_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   u32 addr = _ARMPROC.R[REG_POS(i,16)];

   currentBlock.addOP(OP_STRH, pc, REG_POS(i, 16), REG_POS(i,12), -1, -(((i>>4)&0xF0)+(i&0xF)), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1,  isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_STRH_P_REG_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRH, pc, REG_POS(i, 16), REG_POS(i, 12), REG_POS(i,0), 0, PRE_OP_REG_OFF, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_STRH_M_REG_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRH, pc, REG_POS(i, 16), REG_POS(i, 12), REG_POS(i,0), 0, PRE_OP_REG_OFF_M, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_STRH_PRE_INDE_P_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15 || REG_POS(i,16) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRH, pc, REG_POS(i, 16), REG_POS(i,12), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_PRE_P, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_STRH_PRE_INDE_M_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15 || REG_POS(i,16) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRH, pc, REG_POS(i, 16), REG_POS(i,12), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_PRE_M, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_STRH_PRE_INDE_P_REG_OFF(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R ARM_OP_STRH_PRE_INDE_M_REG_OFF(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R ARM_OP_STRH_POS_INDE_P_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15 || REG_POS(i,16) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRH, pc, REG_POS(i, 16), REG_POS(i,12), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_POST_P, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_STRH_POS_INDE_M_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15 || REG_POS(i,16) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_STRH, pc, REG_POS(i, 16), REG_POS(i,12), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_POST_M, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_STRH_POS_INDE_P_REG_OFF(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R ARM_OP_STRH_POS_INDE_M_REG_OFF(uint32_t pc, const u32 i)
{
   return INTERPRET;
}


//LDRH
static INSTR_R ARM_OP_LDRH_P_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   u32 addr = _ARMPROC.R[REG_POS(i, 16)] + (((i>>4)&0xF0)+(i&0xF));
   currentBlock.addOP(OP_LDRH, pc, REG_POS(i,12), REG_POS(i, 16), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1, isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   return DYNAREC; 
}
static INSTR_R ARM_OP_LDRH_M_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   u32 addr = _ARMPROC.R[REG_POS(i, 16)] - (((i>>4)&0xF0)+(i&0xF));

   currentBlock.addOP(OP_LDRH, pc, REG_POS(i,12), REG_POS(i, 16), -1, -(((i>>4)&0xF0)+(i&0xF)), PRE_OP_IMM, instr_is_conditional(i) ? CONDITION(i) : -1, isMainMemory(addr) ? EXTFL_DIRECTMEMACCESS : EXTFL_NONE);
   return DYNAREC; 
}

static INSTR_R ARM_OP_LDRH_P_REG_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_LDRH, pc, REG_POS(i,12), REG_POS(i, 16), REG_POS(i, 0), 0, PRE_OP_REG_OFF, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_LDRH_M_REG_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15)
      return INTERPRET;
   currentBlock.addOP(OP_LDRH, pc, REG_POS(i,12), REG_POS(i, 16), REG_POS(i, 0), 0, PRE_OP_REG_OFF_M, instr_is_conditional(i) ? CONDITION(i) : -1, EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_LDRH_PRE_INDE_P_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15 || REG_POS(i,16) == 15 || REG_POS(i,12) == REG_POS(i,16))
      return INTERPRET;
   currentBlock.addOP(OP_LDRH, pc, REG_POS(i,12), REG_POS(i, 16), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_PRE_P, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_LDRH_PRE_INDE_M_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15 || REG_POS(i,16) == 15 || REG_POS(i,12) == REG_POS(i,16))
      return INTERPRET;
   currentBlock.addOP(OP_LDRH, pc, REG_POS(i,12), REG_POS(i, 16), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_PRE_M, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_LDRH_PRE_INDE_P_REG_OFF(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R ARM_OP_LDRH_PRE_INDE_M_REG_OFF(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R ARM_OP_LDRH_POS_INDE_P_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15 || REG_POS(i,16) == 15 || REG_POS(i,12) == REG_POS(i,16))
      return INTERPRET;
   currentBlock.addOP(OP_LDRH, pc, REG_POS(i,12), REG_POS(i, 16), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_POST_P, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_LDRH_POS_INDE_M_IMM_OFF(uint32_t pc, const u32 i)
{
   if (REG_POS(i,12) == 15 || REG_POS(i,16) == 15 || REG_POS(i,12) == REG_POS(i,16))
      return INTERPRET;
   currentBlock.addOP(OP_LDRH, pc, REG_POS(i,12), REG_POS(i, 16), -1, ((i>>4)&0xF0)+(i&0xF), PRE_OP_POST_M, instr_is_conditional(i) ? CONDITION(i) : -1,EXTFL_NONE);
   return DYNAREC;
}

static INSTR_R ARM_OP_LDRH_POS_INDE_P_REG_OFF(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R ARM_OP_LDRH_POS_INDE_M_REG_OFF(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

#define SIGNEXTEND_24(i) (((s32)i<<8)>>8)

static INSTR_R ARM_OP_B(uint32_t pc, const u32 i)
{
   u32 tmp = _ARMPROC.R[15];
   u32 off = SIGNEXTEND_24(i);
   bool _thumb = (CONDITION(i)==0xF);

	tmp += (off<<2);

	currentBlock.branch_addr = tmp & (0xFFFFFFFC|(BIT0(tmp)<<1));

   //if (currentBlock.branch_addr == currentBlock.start_addr) printf("WARNING: B to self\n");
   return INTERPRET;
}

#define ARM_OP_BL 0

//-----------------------------------------------------------------------------
//   MRS / MSR
//-----------------------------------------------------------------------------
static INSTR_R ARM_OP_MRS_CPSR(uint32_t pc, const u32 i)
{
   return INTERPRET;
}


static INSTR_R ARM_OP_MRS_SPSR(uint32_t pc, const u32 i)
{
   return INTERPRET;
}


//static OP_RESULT ARM_OP_BKPT(uint32_t pc, const u32 i) { emit_prefetch(); return OPR_RESULT(OPR_CONTINUE, 1); }

//-----------------------------------------------------------------------------
//   SWP/SWPB
//-----------------------------------------------------------------------------

#define _ARMPROC (block_procnum ? NDS_ARM7:NDS_ARM9)

static INSTR_R ARM_OP_SWP (uint32_t pc, const u32 i) { return INTERPRET;  };
static INSTR_R ARM_OP_SWPB(uint32_t pc, const u32 i) { return INTERPRET;  };

static INSTR_R ARM_OP_MCR(uint32_t pc, const u32 i){ 
   return INTERPRET;
}



static INSTR_R ARM_OP_SWI(uint32_t pc, const u32 i){
   currentBlock.addOP(OP_SWI, pc, -1, ((i>>16)&0x1F), -1, -1, PRE_OP_NONE, instr_is_conditional(i) ? CONDITION(i) : -1);
   return DYNAREC;
}

static INSTR_R ARM_OP_BX(uint32_t pc, const u32 i){
   u32 tmp = _ARMPROC.R[REG_POS(i, 0)];
	currentBlock.branch_addr = tmp & (0xFFFFFFFC|(BIT0(tmp)<<1));

   return INTERPRET;
}

//-----------------------------------------------------------------------------
//   LDRD / STRD
//-----------------------------------------------------------------------------

static INSTR_R ARM_OP_LDRD_STRD_POST_INDEX(uint32_t pc, const u32 i){
   return INTERPRET;
}

static INSTR_R ARM_OP_STMIA(uint32_t pc, const u32 i){
   return INTERPRET;
   currentBlock.addOP(OP_STMIA, pc, -1, i, REG_POS(i,16), -1, PRE_OP_NONE, instr_is_conditional(i) ? CONDITION(i) : -1);
   return DYNAREC;
}


#define ARM_OP_LDRD_STRD_OFFSET_PRE_INDEX 0
#define ARM_OP_MSR_CPSR 0
#define ARM_OP_BX 0
#define ARM_OP_BLX_REG 0
#define ARM_OP_BKPT 0
#define ARM_OP_MSR_SPSR 0
#define ARM_OP_STREX 0
#define ARM_OP_LDREX 0
#define ARM_OP_MSR_CPSR_IMM_VAL 0
#define ARM_OP_MSR_SPSR_IMM_VAL 0
#define ARM_OP_STMDA 0
#define ARM_OP_LDMDA 0
#define ARM_OP_STMDA_W 0
#define ARM_OP_LDMDA_W 0
#define ARM_OP_STMDA2 0
#define ARM_OP_LDMDA2 0
#define ARM_OP_STMDA2_W 0
#define ARM_OP_LDMDA2_W 0
//#define ARM_OP_STMIA 0
#define ARM_OP_LDMIA 0
#define ARM_OP_STMIA_W 0
#define ARM_OP_LDMIA_W 0
#define ARM_OP_STMIA2 0
#define ARM_OP_LDMIA2 0
#define ARM_OP_STMIA2_W 0
#define ARM_OP_LDMIA2_W 0
#define ARM_OP_STMDB 0
#define ARM_OP_LDMDB 0
#define ARM_OP_STMDB_W 0
#define ARM_OP_LDMDB_W 0
#define ARM_OP_STMDB2 0
#define ARM_OP_LDMDB2 0
#define ARM_OP_STMDB2_W 0
#define ARM_OP_LDMDB2_W 0
#define ARM_OP_STMIB 0
#define ARM_OP_LDMIB 0
#define ARM_OP_STMIB_W 0
#define ARM_OP_LDMIB_W 0
#define ARM_OP_STMIB2 0
#define ARM_OP_LDMIB2 0
#define ARM_OP_STMIB2_W 0
#define ARM_OP_LDMIB2_W 0
#define ARM_OP_STC_OPTION 0
#define ARM_OP_LDC_OPTION 0
#define ARM_OP_STC_M_POSTIND 0
#define ARM_OP_LDC_M_POSTIND 0
#define ARM_OP_STC_P_POSTIND 0
#define ARM_OP_LDC_P_POSTIND 0
#define ARM_OP_STC_M_IMM_OFF 0
#define ARM_OP_LDC_M_IMM_OFF 0
#define ARM_OP_STC_M_PREIND 0
#define ARM_OP_LDC_M_PREIND 0
#define ARM_OP_STC_P_IMM_OFF 0
#define ARM_OP_LDC_P_IMM_OFF 0
#define ARM_OP_STC_P_PREIND 0
#define ARM_OP_LDC_P_PREIND 0
#define ARM_OP_CDP 0
#define ARM_OP_MRC 0
#define ARM_OP_UND 0
static const DynaCompiler arm_instruction_compilers[4096] = {
#define TABDECL(x) ARM_##x
#include "instruction_tabdef.inc"
#undef TABDECL
};

////////
// THUMB
////////

static INSTR_R THUMB_OP_ASR(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R THUMB_OP_LSL_0(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_MOV, pc, _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}

static INSTR_R THUMB_OP_LSL(uint32_t pc, const u32 i)
{
   return INTERPRET;
}


static INSTR_R THUMB_OP_LSR_0(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_LSR_0, pc, _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}

static INSTR_R THUMB_OP_LSR(uint32_t pc, const u32 i)
{
   return INTERPRET; 
}


static INSTR_R THUMB_OP_MOV_IMM8(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_MOV, pc, _REG_NUM(i, 8), -1, -1, i&0xff, PRE_OP_IMM);
   return DYNAREC;
}


static INSTR_R THUMB_OP_ADD_IMM8(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_ADD, pc, _REG_NUM(i, 8), _REG_NUM(i, 8), -1, i&0xff, PRE_OP_IMM);
   return DYNAREC;
}

static INSTR_R THUMB_OP_ADD_IMM3(uint32_t pc, const u32 i)
{
   u32 imm = (i>>6)&0x07;
   currentBlock.addOP(OP_ADD, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), -1, imm, PRE_OP_IMM);
   return DYNAREC;
}

static INSTR_R THUMB_OP_ADD_REG(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_ADD, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), _REG_NUM(i, 6));
   return DYNAREC;
}

static INSTR_R THUMB_OP_SUB_REG(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_SUB, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), _REG_NUM(i, 6));
   return DYNAREC;
}

static INSTR_R THUMB_OP_CMP_IMM8(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_CMP, pc, -1, _REG_NUM(i, 8), -1, i&0xff, PRE_OP_IMM);
   return DYNAREC; 
}

static INSTR_R THUMB_OP_SUB_IMM8(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_SUB, pc, _REG_NUM(i, 8), _REG_NUM(i, 8), -1, i&0xff, PRE_OP_IMM);
   return DYNAREC;
}

static INSTR_R THUMB_OP_SUB_IMM3(uint32_t pc, const u32 i)
{
   u32 imm = (i>>6)&0x07;
   currentBlock.addOP(OP_SUB, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), -1, imm, PRE_OP_IMM);
   return DYNAREC;
}

//-----------------------------------------------------------------------------
//   AND
//-----------------------------------------------------------------------------

static INSTR_R THUMB_OP_AND(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_AND, pc, _REG_NUM(i, 0), _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}

static INSTR_R THUMB_OP_BIC(uint32_t pc, const u32 i)
{
   return INTERPRET;
}


static INSTR_R THUMB_OP_CMN(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R THUMB_OP_NEG(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_NEG, pc, _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}



//-----------------------------------------------------------------------------
//   EOR
//-----------------------------------------------------------------------------

static INSTR_R THUMB_OP_EOR(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_EOR, pc, _REG_NUM(i, 0), _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}

//-----------------------------------------------------------------------------
//   MVN
//-----------------------------------------------------------------------------

static INSTR_R THUMB_OP_MVN(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_MVN, pc, _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}

static INSTR_R THUMB_OP_ORR(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_ORR, pc, _REG_NUM(i, 0), _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}

//-----------------------------------------------------------------------------
//   TST
//-----------------------------------------------------------------------------
static INSTR_R THUMB_OP_TST(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_TST, pc, -1, _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}

static INSTR_R THUMB_OP_CMP(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_CMP, pc, -1, _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}

static INSTR_R THUMB_OP_ROR_REG(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R THUMB_OP_MOV_SPE(uint32_t pc, const u32 i)
{
   u32 Rd = _REG_NUM(i, 0) | ((i>>4)&8);
   
   currentBlock.addOP(OP_MOV, pc, Rd, REG_POS(i, 3), -1, -1, PRE_OP_NONE, -1, EXTFL_NOFLAGS);
   return DYNAREC; 
}

static INSTR_R THUMB_OP_ADD_SPE(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R THUMB_OP_MUL_REG(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_MUL, pc, _REG_NUM(i, 0), _REG_NUM(i, 0), _REG_NUM(i, 3));
   return DYNAREC; 
}


static INSTR_R THUMB_OP_CMP_SPE(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R THUMB_OP_B_COND(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_BRANCH, pc, -1, i, -1, -1, PRE_OP_NONE, (i >> 8) & 0xF);
   return DYNAREC;
}

static INSTR_R THUMB_OP_B_UNCOND(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_BRANCH, pc, -1, i);
   return DYNAREC;
}

static INSTR_R THUMB_OP_ADJUST_P_SP(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_ADD, pc, 13, 13, -1, ((i&0x7F)<<2), PRE_OP_IMM, -1, EXTFL_NOFLAGS);
   return DYNAREC;
}

static INSTR_R THUMB_OP_ADJUST_M_SP(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_ADD, pc, 13, 13, -1, -((i&0x7F)<<2), PRE_OP_IMM, -1, EXTFL_NOFLAGS);
   return DYNAREC;
} 

static INSTR_R THUMB_OP_ADD_2PC(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R THUMB_OP_ADD_2SP(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_ADD, pc, _REG_NUM(i, 8), 13, -1, ((i&0xFF)<<2), PRE_OP_IMM, -1, EXTFL_NOFLAGS);
   return DYNAREC;
}

static INSTR_R THUMB_OP_BL_10(uint32_t pc, const u32 i)
{
   return INTERPRET; 
}

static INSTR_R THUMB_OP_POP(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_POP, pc, -1, i, -1, 0);
   return DYNAREC;
}

static INSTR_R THUMB_OP_PUSH(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_PUSH, pc, -1, i, -1, 0);
   return DYNAREC;
}

static INSTR_R THUMB_OP_SWI_THUMB(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_SWI, pc, -1, i&0x1F);
   return DYNAREC;
}

static INSTR_R THUMB_OP_STRB_REG_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_STRB, pc, _REG_NUM(i, 3), _REG_NUM(i, 0), _REG_NUM(i, 6), 0, PRE_OP_REG_OFF);
   return DYNAREC;
}

static INSTR_R THUMB_OP_LDRB_REG_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_LDRB, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), _REG_NUM(i, 6), 0, PRE_OP_REG_OFF);
   return DYNAREC;
}


static INSTR_R THUMB_OP_STRH_REG_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_STRH, pc, _REG_NUM(i, 3), _REG_NUM(i, 0), _REG_NUM(i, 6), 0, PRE_OP_REG_OFF);
   return DYNAREC;
}

static INSTR_R THUMB_OP_LDRH_REG_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_LDRH, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), _REG_NUM(i, 6), 0, PRE_OP_REG_OFF);
   return DYNAREC;
}

static INSTR_R THUMB_OP_STRB_IMM_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_STRB, pc, _REG_NUM(i, 3), _REG_NUM(i, 0), -1, (i >> 6) & 0x1F, PRE_OP_IMM);
   return DYNAREC;
}

static INSTR_R THUMB_OP_LDRB_IMM_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_LDRB, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), -1, (i >> 6) & 0x1F, PRE_OP_IMM);
   return DYNAREC;
}

static INSTR_R THUMB_OP_STRH_IMM_OFF(uint32_t pc, const u32 i)
{
   u32 adr = _ARMPROC.R[_REG_NUM(i, 3)] + ((i>>5)&0x3E);

   if (isMainMemory(adr))
      currentBlock.addOP(OP_STRH, pc, _REG_NUM(i, 3), _REG_NUM(i, 0), -1, ((i>>5)&0x3E), PRE_OP_IMM, -2, EXTFL_DIRECTMEMACCESS);
   else
      currentBlock.addOP(OP_STRH, pc, _REG_NUM(i, 3), _REG_NUM(i, 0), -1, ((i>>5)&0x3E), PRE_OP_IMM, -2);
   return DYNAREC;
}

static INSTR_R THUMB_OP_LDRH_IMM_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_LDRH, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), -1, ((i >> 5) & 0x3E), PRE_OP_IMM);
   return DYNAREC;
}


static INSTR_R THUMB_OP_STR_IMM_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_STR, pc, _REG_NUM(i, 3), _REG_NUM(i, 0), -1, ((i >> 4) & 0x7C), PRE_OP_IMM);
   return DYNAREC;
}

static INSTR_R THUMB_OP_STR_REG_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_STR, pc, _REG_NUM(i, 3), _REG_NUM(i, 0), _REG_NUM(i, 6), 0, PRE_OP_REG_OFF);
   return DYNAREC;
}

static INSTR_R THUMB_OP_LDR_REG_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_LDR, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), _REG_NUM(i, 6), 0, PRE_OP_REG_OFF);
   return DYNAREC;
}

static INSTR_R THUMB_OP_LDR_IMM_OFF(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_LDR, pc, _REG_NUM(i, 0), _REG_NUM(i, 3), -1, ((i >> 4) & 0x7C), PRE_OP_IMM);
   return DYNAREC;
}



static INSTR_R THUMB_OP_BL_11(uint32_t pc, const u32 i)
{
   return INTERPRET;
}


static INSTR_R THUMB_OP_BLX(uint32_t pc, const u32 i)
{
   return INTERPRET;
}

static INSTR_R THUMB_OP_BLX_THUMB(uint32_t pc, const u32 i)
{
   return INTERPRET;
}


static INSTR_R THUMB_OP_BX_THUMB(uint32_t pc, const u32 i)
{
   return INTERPRET;
}



#define THUMB_OP_INTERPRET       0

#define THUMB_OP_UND_THUMB       THUMB_OP_INTERPRET

#define THUMB_OP_ASR_0           THUMB_OP_INTERPRET

#define THUMB_OP_LSL_REG         THUMB_OP_INTERPRET
#define THUMB_OP_LSR_REG         THUMB_OP_INTERPRET
#define THUMB_OP_ASR_REG         THUMB_OP_INTERPRET
#define THUMB_OP_ADC_REG         THUMB_OP_INTERPRET
#define THUMB_OP_SBC_REG         THUMB_OP_INTERPRET
#define THUMB_OP_ROR_REG         THUMB_OP_INTERPRET

static INSTR_R THUMB_OP_LDR_SPREL(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_LDR, pc, _REG_NUM(i, 8), 13, -1, (i & 0xFF) << 2, PRE_OP_IMM, -1, 128);
   return DYNAREC;
}

static INSTR_R THUMB_OP_STR_SPREL(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_STR, pc, 13, _REG_NUM(i, 8), -1, (i & 0xFF) << 2, PRE_OP_IMM);
   return DYNAREC;
}

#define THUMB_OP_LDR_PCREL       THUMB_OP_INTERPRET


#define THUMB_OP_LDRSB_REG_OFF   THUMB_OP_INTERPRET
#define THUMB_OP_LDRSH_REG_OFF   THUMB_OP_INTERPRET


// UNDEFINED OPS
#define THUMB_OP_BKPT_THUMB      THUMB_OP_INTERPRET

static INSTR_R THUMB_OP_PUSH_LR(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_PUSH, pc, -1, i, -1, 1);
   return DYNAREC;
}

static INSTR_R THUMB_OP_POP_PC(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_POP, pc, -1, i, -1, 1);
   return DYNAREC;
}

static INSTR_R THUMB_OP_STMIA_THUMB(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_STMIA, pc, -1, i);
   return DYNAREC;
}

static INSTR_R THUMB_OP_LDMIA_THUMB(uint32_t pc, const u32 i)
{
   currentBlock.addOP(OP_LDMIA, pc, -1, i);
   return DYNAREC;
}


static const DynaCompiler thumb_instruction_compilers[1024] = {
#define TABDECL(x) THUMB_##x
#include "thumb_tabdef.inc"
#undef TABDECL
};

// ============================================================================================= IMM

//-----------------------------------------------------------------------------
//   Generic instruction wrapper
//-----------------------------------------------------------------------------

template<int PROCNUM, int thumb>
static u32 FASTCALL OP_DECODE()
{
	u32 cycles;
	u32 adr = ARMPROC.instruct_adr;
	if(thumb)
	{
		ARMPROC.next_instruction = adr + 2;
		ARMPROC.R[15] = adr + 4;
		u32 opcode = _MMU_read16<PROCNUM, MMU_AT_CODE>(adr);
		op_hist_thumb(PROCNUM, opcode);
		cycles = thumb_instructions_set[PROCNUM][opcode>>6](opcode);
	}
	else
	{
		ARMPROC.next_instruction = adr + 4;
		ARMPROC.R[15] = adr + 8;
		u32 opcode = _MMU_read32<PROCNUM, MMU_AT_CODE>(adr);
		op_hist_arm(PROCNUM, opcode);
		if(CONDITION(opcode) == 0xE || TEST_COND(CONDITION(opcode), CODE(opcode), ARMPROC.CPSR))
			cycles = arm_instructions_set[PROCNUM][INSTRUCTION_INDEX(opcode)](opcode);
		else
			cycles = 1;
	}
	u32 next = ARMPROC.next_instruction;
	u32 fetch;
	if(thumb)
	{
		next &= 0xFFFFFFFE;
		fetch = (PROCNUM == 0) ? MMU_codeFetchCycles<PROCNUM,32>(next) : MMU_codeFetchCycles<PROCNUM,16>(next);
	}
	else
	{
		next &= 0xFFFFFFFC;
		fetch = MMU_codeFetchCycles<PROCNUM,32>(next);
	}
	ARMPROC.instruct_adr = ARMPROC.next_instruction;
	return MMU_fetchExecuteCycles<PROCNUM>(cycles, fetch);
}

struct ItpDesc
{
	u32 count;
	u32 pc[16];
	u32 op[16];
};

static ItpDesc itp_desc[2048];
static u32 itp_desc_used = 0;

template<int PROCNUM, int thumb>
static u32 FASTCALL arm_jit_run_itp(const ItpDesc *desc)
{
	u32 cycles = 0;
	for(u32 i = 0; i < desc->count; i++)
	{
		if(ARMPROC.instruct_adr != desc->pc[i])
			break;
		cycles += OP_DECODE<PROCNUM, thumb>();
	}
	return cycles;
}

static u32 FASTCALL arm_jit_run_itp_0a(const ItpDesc *desc) { return arm_jit_run_itp<0,0>(desc); }
static u32 FASTCALL arm_jit_run_itp_0t(const ItpDesc *desc) { return arm_jit_run_itp<0,1>(desc); }
static u32 FASTCALL arm_jit_run_itp_1a(const ItpDesc *desc) { return arm_jit_run_itp<1,0>(desc); }
static u32 FASTCALL arm_jit_run_itp_1t(const ItpDesc *desc) { return arm_jit_run_itp<1,1>(desc); }

static const ArmOpCompiled op_decode[2][2] = { OP_DECODE<0,0>, OP_DECODE<0,1>, OP_DECODE<1,0>, OP_DECODE<1,1> };


bool instr_does_prefetch(u32 opcode)
{
	u32 x = instr_attributes(opcode);
	if(thumb)
		return thumb_instruction_compilers[opcode>>6]
			   && (x & BRANCH_ALWAYS);
	else
		return instr_is_branch(opcode) && arm_instruction_compilers[INSTRUCTION_INDEX(opcode)]
			   && ((x & BRANCH_ALWAYS) || (x & BRANCH_LDM));
}


//-----------------------------------------------------------------------------
//   Compiler
//-----------------------------------------------------------------------------

void emit_checkblock_count(){
   printf("block here\n");
}

static void emit_native_prologue(bool save_s)
{
   const u32 save_insns = 3 + (save_s ? 5 : 0);
   emit_addiu(psp_sp, psp_sp, (u16)-48);
   emit_sw(psp_ra, psp_sp, 28);
   emit_sw(psp_k1, psp_sp, 44);
   const u32 bne_at = emit_getCurrAdr();
   emit_bne(psp_k1, psp_zero, bne_at + 8 + save_insns * 4);
   emit_nop();
   emit_sw(psp_gp, psp_sp, 20);
   emit_sw(psp_fp, psp_sp, 24);
   emit_sw(psp_k0, psp_sp, 32);
   if (save_s) {
      emit_sw(psp_s0, psp_sp, 0);
      emit_sw(psp_s1, psp_sp, 4);
      emit_sw(psp_s2, psp_sp, 8);
      emit_sw(psp_s3, psp_sp, 12);
      emit_sw(psp_s4, psp_sp, 16);
   }
}

static void emit_native_epilogue(bool save_s)
{
   const u32 restore_insns = 3 + (save_s ? 5 : 0);
   emit_lw(psp_k1, psp_sp, 44);
   const u32 bne_at = emit_getCurrAdr();
   emit_bne(psp_k1, psp_zero, bne_at + 8 + restore_insns * 4);
   emit_nop();
   emit_lw(psp_gp, psp_sp, 20);
   emit_lw(psp_fp, psp_sp, 24);
   emit_lw(psp_k0, psp_sp, 32);
   if (save_s) {
      emit_lw(psp_s0, psp_sp, 0);
      emit_lw(psp_s1, psp_sp, 4);
      emit_lw(psp_s2, psp_sp, 8);
      emit_lw(psp_s3, psp_sp, 12);
      emit_lw(psp_s4, psp_sp, 16);
   }
   emit_lw(psp_ra, psp_sp, 28);
   emit_addiu(psp_sp, psp_sp, 48);
}

// Emits the cost of a plain load or store: the address goes in a0 and the cost comes
// back in v0. Returns false for the forms that need the general routine. Must agree
// with charge_arm() and charge_thumb().
static bool emit_access_cost(u32 proc, u32 opcode, u32 pc, bool thumb)
{
	u32 bits = 32, rb, ro = 16, shift = 0;
	s32 off = 0;
	bool load, sub = false, rotated = false;

	if (thumb) {
		const u32 top = opcode >> 12;
		rb = (opcode >> 3) & 7;
		load = (opcode & (1u << 11)) != 0;
		if (top == 5) {
			static const u8 sizes[8] = { 32, 16, 8, 8, 32, 16, 8, 16 };
			const u32 kind = (opcode >> 9) & 7;
			ro = (opcode >> 6) & 7;
			bits = sizes[kind];
			load = kind >= 3;
			rotated = kind == 4;
		} else if (top == 6 || top == 7) {
			const bool byte = top == 7;
			bits = byte ? 8 : 32;
			off = ((opcode >> 6) & 0x1F) << (byte ? 0 : 2);
			rotated = load && !byte;
		} else if (top == 8) {
			bits = 16;
			off = ((opcode >> 6) & 0x1F) << 1;
		} else if (top == 9) {
			rb = 13;
			off = (opcode & 0xFF) << 2;
		} else
			return false;
	} else {
		if ((opcode >> 28) != 0xE)
			return false;
		const u32 kind = (opcode >> 25) & 7;
		const bool pre = (opcode & (1u << 24)) != 0;
		rb = (opcode >> 16) & 0xF;
		load = (opcode & (1u << 20)) != 0;
		sub = !(opcode & (1u << 23));
		if (((opcode >> 12) & 0xF) == 15)
			return false;
		if (kind == 2 || (kind == 3 && !(opcode & 0x70))) {
			bits = (opcode & (1u << 22)) ? 8 : 32;
			if (kind == 2)
				off = opcode & 0xFFF;
			else {
				ro = opcode & 0xF;
				shift = (opcode >> 7) & 0x1F;
			}
		} else if (kind == 0 && (opcode & 0x90) == 0x90 && (opcode & 0x60)) {
			bits = ((opcode >> 5) & 3) == 2 ? 8 : 16;
			if (opcode & (1u << 22))
				off = ((opcode >> 4) & 0xF0) | (opcode & 0xF);
			else
				ro = opcode & 0xF;
		} else
			return false;
		if (ro == 15)
			return false;
		if (!pre) {
			off = 0;
			ro = 16;
		}
		if (sub)
			off = -off;
	}

	if (pspnds_jit_groups) {
		// The plain accesses have a routine that does both, see emit_jit_read().
		const u32 kind = currentBlock.getOP(0)._op;
		const u32 size = (kind == OP_LDR || kind == OP_STR) ? 32 : (kind == OP_LDRH || kind == OP_STRH) ? 16
			: (kind == OP_LDRB || kind == OP_STRB) ? 8 : 0;
		if (size == bits && load == (kind == OP_LDR || kind == OP_LDRH || kind == OP_LDRB)) {
			currentBlock.charge = rotated ? block::CHARGE_ROTATED : block::CHARGE_ADDRESS;
			return true;
		}
		if (pspnds_jit_units)
			return false;
	}
	if (rb == 15) {
		emit_li(psp_a0, pc + (thumb ? 4 : 8) + off, 2);
		off = 0;
	} else
		emit_lw(psp_a0, RCPU, _reg(rb));
	if (ro < 15) {
		emit_lw(psp_a1, RCPU, _reg(ro));
		if (shift)
			emit_sll(psp_a1, psp_a1, shift);
		if (sub)
			emit_subu(psp_a0, psp_a0, psp_a1);
		else
			emit_addu(psp_a0, psp_a0, psp_a1);
	}
	if (off)
		emit_addiu(psp_a0, psp_a0, (u16)off);
	if (rotated) {
		emit_andi(psp_a0, psp_a0, 3);
		emit_sll(psp_a0, psp_a0, 3);
	}
	emit_jal(arm_jit_charge_fn(proc, bits, load));
	emit_addiu(psp_a1, psp_zero, load ? 3 : 2);
	return true;
}

// The instruction in currentBlock, with its cost left in a0 for the finish routine.
template<int PROCNUM>
static void emit_single_body()
{
	const u32 only_pc = currentBlock.getOP(0).op_pc;
	const u32 opcode = thumb ? _MMU_read16<PROCNUM, MMU_AT_CODE>(only_pc) : _MMU_read32<PROCNUM, MMU_AT_CODE>(only_pc);
	const bool live = arm_jit_cycles_need_live(opcode, thumb ? 1 : 0);

	if (live) {
		if (!emit_access_cost(PROCNUM, opcode, only_pc, thumb)) {
			emit_li(psp_a0, PROCNUM, 2);
			emit_li(psp_a1, opcode, 2);
			emit_li(psp_a2, only_pc, 2);
			emit_li(psp_a3, thumb ? 1 : 0, 2);
			emit_jal(arm_jit_precharge);
			emit_nop();
		}
		if (currentBlock.charge == block::CHARGE_NONE)
			emit_sw(psp_v0, psp_sp, 32);
	}

	if (thumb)
		currentBlock.emitThumbBlock<PROCNUM>();
	else
		currentBlock.emitArmBlock<PROCNUM>();

	if (live)
		emit_lw(psp_a0, psp_sp, 32);
	else
		emit_li(psp_a0, thumb ? arm_jit_charge_thumb(PROCNUM, opcode, only_pc) : arm_jit_charge_arm(PROCNUM, opcode, only_pc), 2);
}

// One instruction. arm_jit_invoke() lets it use any register, so it only keeps ra, and
// it ends with a jump to the finish routine, which returns to the scheduler.
template<int PROCNUM>
static u32 compile_single()
{
	void *code_ptr = emit_GetPtr();
	emit_addiu(psp_sp, psp_sp, (u16)-48);
	emit_sw(psp_ra, psp_sp, 28);
	emit_li(psp_k0, ((u32)&ARMPROC), 2);
	emit_single_body<PROCNUM>();
	emit_lw(psp_ra, psp_sp, 28);
	emit_j(arm_jit_finish_fn(PROCNUM, thumb ? 1 : 0, currentBlock.manualPrefetch));
	emit_addiu(psp_sp, psp_sp, 48);

	make_address_range_executable((u32)code_ptr, (u32)emit_GetPtr());
	arm_jit_set_func(base_adr, PROCNUM, (uintptr_t)code_ptr);
	return interpreted_cycles;
}

// Hands a helper its opcode, so it does not read it back from DS memory. The address is
// the live one: main memory is mirrored, and every mirror shares this entry.
static ArmOpCompiled emit_hot_stub(ArmJitHotOp hot, u32 opcode, u32 proc)
{
	void *code_ptr = emit_GetPtr();
	emit_li(psp_a0, opcode, 2);
	const u32 live = (u32)(proc ? &NDS_ARM7.instruct_adr : &NDS_ARM9.instruct_adr);
	emit_lui(psp_a1, (live + 0x8000) >> 16);
	emit_j(hot);
	emit_lw(psp_a1, psp_a1, (u16)live);
	make_address_range_executable((u32)code_ptr, (u32)emit_GetPtr());
	return (ArmOpCompiled)code_ptr;
}

template<int PROCNUM>
static u32 compile_basicblock()
{
   uint32_t opcode = 0;
   void* code_ptr = emit_GetPtr();
   const bool save_s = thumb && (!currentBlock.onlyITP || currentBlock.getNOpcodes() > 1);

   emit_native_prologue(save_s);

   //StartCodeDump();

   emit_li(psp_k0,((u32)&ARMPROC), 2);

   if (!currentBlock.onlyITP && currentBlock.getNOpcodes() > 1) {
      currentBlock.emitBudgetedBlock<PROCNUM>(thumb);
   } else if (!currentBlock.onlyITP) {
      u32 only_pc = currentBlock.getOP(0).op_pc;
      u32 opcode = thumb ? _MMU_read16<PROCNUM, MMU_AT_CODE>(only_pc) : _MMU_read32<PROCNUM, MMU_AT_CODE>(only_pc);
      if (arm_jit_cycles_need_live(opcode, thumb ? 1 : 0)) {
         emit_li(psp_a0, PROCNUM, 2);
         emit_li(psp_a1, opcode, 2);
         emit_li(psp_a2, only_pc, 2);
         emit_li(psp_a3, thumb ? 1 : 0, 2);
         emit_jal(arm_jit_precharge);
         emit_nop();
         emit_li(psp_k0, ((u32)&ARMPROC), 2);
      } else {
         u32 exec = thumb ? arm_jit_charge_thumb(PROCNUM, opcode, only_pc) : arm_jit_charge_arm(PROCNUM, opcode, only_pc);
         emit_li(psp_at, (u32)&arm_jit_saved_execute[PROCNUM], 2);
         emit_li(psp_v0, exec, 2);
         emit_sw(psp_v0, psp_at, 0);
      }
   }

   if (currentBlock.onlyITP)
   {
      ItpDesc *desc = &itp_desc[itp_desc_used++];
      desc->count = currentBlock.getNOpcodes();
      for (u32 i = 0; i < desc->count; i++)
      {
         desc->pc[i] = currentBlock.getOP(i).op_pc;
         desc->op[i] = currentBlock.getOP(i).rs1;
      }
      emit_li(psp_a0, (u32)desc, 2);
      if (PROCNUM == 0 && !thumb) emit_jal(arm_jit_run_itp_0a);
      else if (PROCNUM == 0) emit_jal(arm_jit_run_itp_0t);
      else if (!thumb) emit_jal(arm_jit_run_itp_1a);
      else emit_jal(arm_jit_run_itp_1t);
      emit_nop();
   }
   else if (currentBlock.getNOpcodes() > 1) {
      /* budgeted emitter already wrote the instruction bodies */
   }
   else if (thumb){
      currentBlock.emitThumbBlock<PROCNUM>();
   }else{
      currentBlock.emitArmBlock<PROCNUM>();
   }

   /*if (strcmp(">:1:03:228FFE20:8DA0D787:049532BF:1CCCFF37:46FE1542", currentBlock.block_hash) == 0) {
      //emit_jal(emit_checkblock_count);
      //emit_nop();
      CodeDump("1_04_dump.bin");
      die("Code dump\n");
   }*/ 

   if (currentBlock.getNOpcodes() <= 1 && currentBlock.manualPrefetch && !currentBlock.onlyITP) 
   {
      emit_lw(psp_at, RCPU, _next_instr);
      emit_sw(psp_at, RCPU, _instr_adr);
   }

   if (!currentBlock.onlyITP && currentBlock.getNOpcodes() <= 1) {
      emit_li(psp_a0, PROCNUM, 2);
      emit_li(psp_a1, thumb ? 1 : 0, 2);
      emit_jal(arm_jit_postfinish);
      emit_nop();
      emit_li(psp_at, (u32)&arm_jit_last_cycles, 2);
      emit_sw(psp_v0, psp_at, 0);
   }

   emit_native_epilogue(save_s);
   if (!currentBlock.onlyITP && currentBlock.getNOpcodes() > 1) {
      emit_li(psp_at, (u32)&arm_jit_slice_total, 2);
      emit_lw(psp_v0, psp_at, 0);
   } else if (!currentBlock.onlyITP) {
      emit_li(psp_at, (u32)&arm_jit_last_cycles, 2);
      emit_lw(psp_v0, psp_at, 0);
   }
   emit_jra();
   emit_nop();
   
   make_address_range_executable((u32)code_ptr, (u32)emit_GetPtr());
   arm_jit_set_func(base_adr, PROCNUM, (uintptr_t)code_ptr);
   return interpreted_cycles;
}


template<int PROCNUM>
void build_ArmBasicblock(){

   uint32_t opnum = 0;
   const u32 isize = 4;
   const uint32_t imask = 0xFFFFFFFC;

   for (uint32_t has_ended = 0; has_ended == 0; opnum ++, pc += isize){
      
      uint32_t op = _MMU_read32<PROCNUM, MMU_AT_CODE>(pc&imask);

      if (opnum > 0 && (instr_is_branch(op) || arm_jit_cycles_need_live(op, 0)
            || !arm_jit_native_supported_arm(op) || arm_instruction_compilers[INSTRUCTION_INDEX(op)] == 0)) {
         // The block may be a single instruction, so it still has to move the PC.
         currentBlock.manualPrefetch = true;
         break;
      }

      DynaCompiler fc = arm_instruction_compilers[INSTRUCTION_INDEX(op)];
      // Opcodes with a hot handler never reach the native emitters at the start
      // of a block, and some of those emitters are unfinished. Interpret them here.
      INSTR_R res = (fc == 0 || !arm_jit_native_supported_arm(op) || arm_jit_hot_op(PROCNUM, 0, op)) ? INTERPRET : fc(pc, op);
      if (res == INTERPRET)
         jit_interpreted_ops++;
      else
         jit_compiled_ops++;

      has_ended = instr_is_branch(op) || (opnum >= (my_config.DynarecBlockSize - 1))
         || res == INTERPRET || arm_jit_cycles_need_live(op, 0);

      if (res == INTERPRET) {
         currentBlock.addOP(OP_ITP, pc, -1, op, -1, -1, PRE_OP_NONE, instr_is_conditional(op) ? CONDITION(op) : -1);
      }
      

      if (has_ended && (!instr_does_prefetch(op) || res == INTERPRET)) //prefetch next instruction
         currentBlock.manualPrefetch = true;

      if (opnum == 0)
         interpreted_cycles += op_decode[PROCNUM][false]();
   }

}

template<int PROCNUM>
void build_ThumbBasicblock(){

   const u32 isize = 2;
   const uint32_t imask = 0xFFFFFFFE;

   for (uint32_t i = 0, has_ended = 0; has_ended == 0; i ++, pc += isize){

      uint32_t op = _MMU_read16<PROCNUM, MMU_AT_CODE>(pc&imask);

      if (i > 0 && (instr_is_branch(op) || arm_jit_cycles_need_live(op, 1)
            || !arm_jit_native_supported_thumb(op) || thumb_instruction_compilers[op>>6] == 0)) {
         // The block may be a single instruction, so it still has to move the PC.
         currentBlock.manualPrefetch = true;
         break;
      }
   
      DynaCompiler fc = thumb_instruction_compilers[op>>6];
      INSTR_R res = (fc == 0 || !arm_jit_native_supported_thumb(op) || arm_jit_hot_op(PROCNUM, 1, op)) ? INTERPRET : fc(pc, op);
      if (res == INTERPRET)
         jit_interpreted_ops++;
      else
         jit_compiled_ops++;

      if (res == INTERPRET)
         currentBlock.addOP(OP_ITP, pc, -1, op, -1, -1, PRE_OP_NONE, false);

      has_ended = instr_is_branch(op) || (i >= (my_config.DynarecBlockSize - 1))
         || res == INTERPRET || arm_jit_cycles_need_live(op, 1);
      
      // The Thumb helpers only set next_instruction, branches included, so the
      // block always has to copy it into instruct_adr.
      if (has_ended)
         currentBlock.manualPrefetch = true;

      if (i == 0)
         interpreted_cycles += op_decode[PROCNUM][true]();
   }
}

static volatile int s_jitCompileLock = 0;

static void jit_compile_lock()
{
	while (__sync_lock_test_and_set(&s_jitCompileLock, 1)) {
#ifdef PSP
		sceKernelDelayThread(0);
#endif
	}
}

static void jit_compile_unlock()
{
	__sync_lock_release(&s_jitCompileLock);
}

// Stands in for a short backward branch, and offers the loop to the idle skipper
// each time the branch is taken.
template<int PROCNUM, int THUMB> static u32 idle_branch(u32 i, u32 pc)
{
	static ArmJitHotOp arm_b = arm_jit_hot_op(PROCNUM, 0, 0x0A000000);
	const u32 c = THUMB ? op_decode[PROCNUM][1]() : arm_b(i, pc);
	if (ARMPROC.instruct_adr <= pc)
		idle_skip_enter(PROCNUM, pc);
	return c;
}

static u32 group_inner(u32, u32, u32 adr, u32 proc)
{
	const bool t = proc ? NDS_ARM7.CPSR.bits.T : NDS_ARM9.CPSR.bits.T;
	JIT_COMPILED_FUNC(adr, proc) = s_innerAgain;
	return op_decode[proc][t]();
}

template<int PROCNUM>
static ArmJitHotOp pick_hot_op(u32 adr, u32 opcode, bool locked)
{
	// The skipper needs single-instruction blocks and one CPU at a time.
	if (idle_skip_enabled() && saveBlockSizeJIT == 1 && !locked
		&& idle_skip_is_candidate(adr, opcode, thumb))
		return thumb ? idle_branch<PROCNUM, 1> : idle_branch<PROCNUM, 0>;
	return arm_jit_hot_op(PROCNUM, thumb ? 1 : 0, opcode);
}

enum GroupOp { GROUP_NO, GROUP_DECODED, GROUP_ADD_HI, GROUP_SET_REG };

// Decodes an instruction for the body of a group, into currentBlock where it has an
// emitter. Only instructions that touch nothing but R0-R14 and the flags, never read
// the PC as a register, and have a fixed cost.
static GroupOp decode_group_op(u32 adr, u32 op, u32 &rd, u32 &value, u32 &execute)
{
	currentBlock.clearBlock();
	execute = 1;
	if (thumb) {
		const u32 lo = _REG_NUM(op, 0), rs = _REG_NUM(op, 3);
		const u32 hd = lo | ((op >> 4) & 8), hs = (op >> 3) & 0xF;
		if (op < 0x1800 && (op & 0xFFC0) != 0x0000 && (op & 0xFFC0) != 0x0800) {
			const u32 n = (op >> 6) & 0x1F;
			currentBlock.addOP(op < 0x0800 ? OP_LSL : op < 0x1000 ? OP_LSR : OP_ASR, adr, lo, rs, -1, n ? n : 32, PRE_OP_IMM);
			return GROUP_DECODED;
		}
		if ((op & 0xFC00) == 0x4400) {
			if ((op & 0xFF00) == 0x4700 || hd == 15 || hs == 15)
				return GROUP_NO;
			if ((op & 0xFF00) == 0x4400) {
				rd = hd;
				value = hs;
				return GROUP_ADD_HI;
			}
			if ((op & 0xFF00) == 0x4500) {
				currentBlock.addOP(OP_CMP, adr, -1, hd, hs);
				return GROUP_DECODED;
			}
		} else if ((op & 0xF800) == 0xA000) {
			rd = _REG_NUM(op, 8);
			value = ((adr + 4) & ~3u) + ((op & 0xFF) << 2);
			return GROUP_SET_REG;
		} else if ((op & 0xF800) == 0xF000) { // first half of BL
			rd = 14;
			value = adr + 4 + ((((s32)op << 21) >> 21) << 12);
			return GROUP_SET_REG;
		} else if (!(op < 0x4400 && (op & 0xFFC0) != 0x4340)
			&& (op & 0xF800) != 0xA800 && (op & 0xFF00) != 0xB000)
			return GROUP_NO;
		DynaCompiler fc = thumb_instruction_compilers[op >> 6];
		if (!fc || arm_jit_cycles_need_live(op, 1) || fc(adr, op) == INTERPRET)
			return GROUP_NO;
		execute = arm_jit_charge_thumb(block_procnum, op, adr);
		return GROUP_DECODED;
	}

	const bool imm = op & (1u << 25);
	const u32 alu = (op >> 21) & 0xF;
	const u32 rn = REG_POS(op, 16);
	if ((op >> 28) == 0xF || (op & 0x0C000000) || (!imm && (op & 0x90) == 0x90))
		return GROUP_NO;
	if (rn == 15 && alu != 13 && alu != 15)
		return GROUP_NO;
	if (!imm && (REG_POS(op, 0) == 15 || ((op & 0x10) && REG_POS(op, 8) == 15)))
		return GROUP_NO;
	const u32 cond = instr_is_conditional(op) ? CONDITION(op) : -1;
	const u32 rotated = ROR(op & 0xFF, (op >> 7) & 0x1E);
	if (alu >= 8 && alu <= 11) {
		if ((op & 0x0FF00000) == 0x03500000)
			currentBlock.addOP(OP_CMP, adr, -1, rn, -1, rotated, PRE_OP_IMM, cond);
		else if ((op & 0x0FF00FF0) == 0x01500000)
			currentBlock.addOP(OP_CMP, adr, -1, rn, REG_POS(op, 0), 0, PRE_OP_LSL_IMM, cond);
		else if ((op & 0x0FF00000) == 0x03100000)
			currentBlock.addOP(OP_TST, adr, -1, rn, (op >> 7) & 0x1E, rotated, PRE_OP_IMM, cond);
		else
			return GROUP_NO;
		return GROUP_DECODED;
	}
	if (REG_POS(op, 12) == 15)
		return GROUP_NO;
	if (!imm && (op & 0x10)) {
		// A shift by register takes a cycle more, but only when the condition holds.
		if (cond != (u32)-1)
			return GROUP_NO;
		execute = 2;
	}
	DynaCompiler fc = arm_instruction_compilers[INSTRUCTION_INDEX(op)];
	if (!fc || !arm_jit_native_supported_arm(op) || arm_jit_hot_op(block_procnum, 0, op) || fc(adr, op) == INTERPRET)
		return GROUP_NO;
	currentBlock.optimize_basicblock();
	return GROUP_DECODED;
}

// True when running op reads or changes nothing that depends on the clock.
static bool clock_free(u32 op)
{
	if (thumb)
		return op < 0x4800 || (op & 0xF000) == 0xA000 || (op & 0xFF00) == 0xB000
			|| ((op & 0xF000) == 0xD000 && ((op >> 8) & 0xF) < 0xE) || op >= 0xE000;
	if ((op >> 28) == 0xF)
		return false;
	if ((op & 0x0E000000) == 0x0A000000 || (op & 0x0FFFFFF0) == 0x012FFF10)
		return true;
	const u32 alu = (op >> 21) & 0xF;
	return !(op & 0x0C000000) && ((op & (1u << 25)) || (op & 0x90) != 0x90)
		&& (alu < 8 || alu > 11 || (op & (1u << 20)));
}

// Native instructions that always go on to the one after them: loads, stores and
// everything a group body takes.
static bool falls_through(u32 op)
{
	if (thumb)
		return op < 0x4400 || (op >= 0x5000 && op < 0xB100) || (op & 0xFE00) == 0xB400
			|| (op & 0xFF00) == 0xBC00 || (op & 0xF000) == 0xC000;
	return (op >> 28) != 0xF && !(op & 0x08000000) && REG_POS(op, 12) != 15 && REG_POS(op, 16) != 15;
}

// Leaves an instruction that has its own emitter in currentBlock, or returns false.
static bool decode_native(u32 adr, u32 op)
{
	currentBlock.clearBlock();
	DynaCompiler fc = thumb ? thumb_instruction_compilers[op >> 6] : arm_instruction_compilers[INSTRUCTION_INDEX(op)];
	if (!fc || !(thumb ? arm_jit_native_supported_thumb(op) : arm_jit_native_supported_arm(op)) || fc(adr, op) == INTERPRET)
		return false;
	if (!thumb)
		currentBlock.optimize_basicblock();
	currentBlock.manualPrefetch = thumb || !instr_does_prefetch(op);
	return true;
}

static u32 emit_group_exit(psp_gpr_t a, psp_gpr_t b)
{
	const u32 site = emit_getPointAdr();
	emit_bne(a, b, emit_getCurrAdr() + 8);
	return site;
}

static void patch_group_exit(u32 site)
{
	psp_insn_t insn;
	insn.word = *(u32 *)&CodeCache[site];
	insn.itype.imm = (u16)((emit_getCurrAdr() - ((u32)&CodeCache[site] + 4)) >> 2);
	insert_instruction2(insn, site);
}

// Several instructions as one entry: a body of instructions that touch only the CPU's
// own registers and flags, then one instruction of any kind.
//
// It gives the same result as running them one by one:
// - The entry checks that the last instruction would start before the scheduler had to
//   switch CPUs or end the timeslice (room). The body cannot raise an event, halt a CPU
//   or write memory, so nothing else could have stopped the loop in between.
// - Every code fetch of the body is in the 32-byte line of the entry. The entry checks
//   that this line was the last one looked up (ARM9 main RAM), or that the last fetch
//   was the entry itself (ARM7), so each fetch has a cost known here.
//   The same holds for the fetch after the last instruction when that one falls
//   through, so it skips the finish routine and only stores the address it fetched.
// - nds_timer is moved on before a last instruction that could look at it.
// When a check fails, the first instruction is interpreted alone.
template<int PROCNUM>
static bool compile_group(bool locked)
{
	const u32 isize = thumb ? 2 : 4;
	const u32 head = base_adr;
	const bool main9 = PROCNUM == 0 && (head & 0x0F000000) == 0x02000000;
	if (PROCNUM == 0 && !main9 && head >= 0x02000000)
		return false;

	// Cost of the body, and how far it goes.
	u32 rd = 0, value = 0, execute = 0, cost = 0, last = head, fetch = 1;
	for (; ((last + isize) ^ head) < 32; last += isize) {
		const u32 op = thumb ? _MMU_read16<PROCNUM, MMU_AT_CODE>(last) : _MMU_read32<PROCNUM, MMU_AT_CODE>(last);
		if (decode_group_op(last, op, rd, value, execute) == GROUP_NO)
			break;
		if (PROCNUM == 1)
			fetch = thumb ? _MMU_accesstime<PROCNUM, MMU_AT_CODE, 16, MMU_AD_READ, true>(last + isize, true)
				: _MMU_accesstime<PROCNUM, MMU_AT_CODE, 32, MMU_AD_READ, true>(last + isize, true);
		cost += std::max(execute, fetch);
	}
	const u32 op = thumb ? _MMU_read16<PROCNUM, MMU_AT_CODE>(last) : _MMU_read32<PROCNUM, MMU_AT_CODE>(last);
	const ArmJitHotOp hot = pick_hot_op<PROCNUM>(last, op, locked);
	const bool sequential = !hot && falls_through(op) && ((last + isize) ^ head) < 32 && decode_native(last, op);
	if (last == head && !sequential)
		return false;
	if (sequential && PROCNUM == 1)
		fetch = thumb ? _MMU_accesstime<PROCNUM, MMU_AT_CODE, 16, MMU_AD_READ, true>(last + isize, true)
			: _MMU_accesstime<PROCNUM, MMU_AT_CODE, 32, MMU_AD_READ, true>(last + isize, true);

	void *code_ptr = emit_GetPtr();
	u32 exits[3];
	int nexits = 0;
	emit_li(psp_t0, head, 2);
	// Mirrors of an address share its entry, and the address is built into the code.
	// For ARM7 the check of the last fetch below covers that.
	if (last != head || PROCNUM == 0)
		exits[nexits++] = emit_group_exit(psp_a2, psp_t0);
	if (last != head) {
		emit_slti(psp_t1, psp_a1, cost + 1);
		exits[nexits++] = emit_group_exit(psp_t1, psp_zero);
	}
	if (PROCNUM == 1 || main9) {
		const u32 state = main9 ? (u32)&MMU_timing_storage.arm9codeCache : (u32)&MMU_timing_storage.arm7codeFetch;
		emit_lui(psp_t2, (state + 0x8000) >> 16);
		emit_lw(psp_t2, psp_t2, (u16)state);
		if (main9)
			emit_andi(psp_t0, psp_t0, 0x7E0);
		exits[nexits++] = emit_group_exit(psp_t2, psp_t0);
	}
	emit_lui(psp_k0, (u32)&ARMPROC >> 16);
	emit_ori(psp_k0, psp_k0, (u32)&ARMPROC & 0xFFFF);
	emit_addiu(psp_sp, psp_sp, (u16)-48);
	emit_sw(psp_ra, psp_sp, 28);

	currentBlock.emitGroupBegin();
	for (u32 at = head; at != last; at += isize) {
		const u32 op = thumb ? _MMU_read16<PROCNUM, MMU_AT_CODE>(at) : _MMU_read32<PROCNUM, MMU_AT_CODE>(at);
		switch (decode_group_op(at, op, rd, value, execute)) {
		case GROUP_ADD_HI:
			emit_lw(psp_a0, RCPU, _reg(rd));
			emit_lw(psp_a1, RCPU, _reg(value));
			emit_addu(psp_a0, psp_a0, psp_a1);
			emit_sw(psp_a0, RCPU, _reg(rd));
			break;
		case GROUP_SET_REG:
			emit_li(psp_a0, value, 2);
			emit_sw(psp_a0, RCPU, _reg(rd));
			break;
		default:
			currentBlock.emitGroupOp<PROCNUM>(thumb);
			break;
		}
	}
	currentBlock.emitGroupEnd();

	if (last != head) {
		emit_li(psp_a1, last, 2);
		emit_sw(psp_a1, RCPU, _instr_adr);
	}
	if (PROCNUM == 1 && last != head && !sequential) {
		const u32 state = (u32)&MMU_timing_storage.arm7codeFetch;
		emit_lui(psp_t2, (state + 0x8000) >> 16);
		emit_sw(psp_a1, psp_t2, (u16)state);
	}
	if (last != head && !clock_free(op)) {
		const u32 clock = (u32)&nds_timer;
		emit_lui(psp_t2, (clock + 0x8000) >> 16);
		emit_lw(psp_t0, psp_t2, (u16)clock);
		emit_addiu(psp_t1, psp_t0, cost << PROCNUM);
		emit_sltu(psp_t0, psp_t1, psp_t0);
		emit_sw(psp_t1, psp_t2, (u16)clock);
		emit_beq(psp_t0, psp_zero, emit_getCurrAdr() + 5 * 4);
		emit_nop();
		emit_lw(psp_t0, psp_t2, (u16)(clock + 4));
		emit_addiu(psp_t0, psp_t0, 1);
		emit_sw(psp_t0, psp_t2, (u16)(clock + 4));
	}

	psp_gpr_t total = psp_v0;
	if (hot) {
		emit_li(psp_a0, op, 2);
		emit_jal(hot);
		emit_nop();
	} else if (decode_native(last, op)) {
		emit_single_body<PROCNUM>();
		if (sequential) {
			emit_li(psp_t0, last + isize, 2);
			emit_sw(psp_t0, RCPU, _instr_adr);
			const u32 state = PROCNUM ? (u32)&MMU_timing_storage.arm7codeFetch : (u32)&MMU_timing_storage.arm9codeFetch;
			emit_lui(psp_t2, (state + 0x8000) >> 16);
			if (PROCNUM == 0 && ((last + isize) & 2)) // ARM9 always fetches whole words
				emit_addiu(psp_t0, psp_t0, (u16)-2);
			emit_sw(psp_t0, psp_t2, (u16)state);
			total = psp_a0;
			if (fetch > 1) {
				emit_addiu(psp_v0, psp_zero, fetch);
				emit_max(psp_a0, psp_a0, psp_v0);
			}
		} else {
			emit_jal(arm_jit_finish_fn(PROCNUM, thumb ? 1 : 0, currentBlock.manualPrefetch));
			emit_nop();
		}
	} else {
		emit_jal(op_decode[PROCNUM][thumb ? 1 : 0]);
		emit_nop();
	}
	emit_lw(psp_ra, psp_sp, 28);
	emit_addiu(psp_v0, total, cost);
	emit_jra();
	emit_addiu(psp_sp, psp_sp, 48);

	for (int i = 0; i < nexits; i++)
		patch_group_exit(exits[i]);
	emit_j(op_decode[PROCNUM][thumb ? 1 : 0]);
	emit_nop();

	make_address_range_executable((u32)code_ptr, (u32)emit_GetPtr());
	arm_jit_set_func(head, PROCNUM, (uintptr_t)code_ptr);
	if (JIT_COMPILED_FUNC(head, PROCNUM) == (uintptr_t)code_ptr)
		for (u32 at = head + isize; at <= last; at += isize)
			if (!JIT_COMPILED_FUNC(at, PROCNUM))
				JIT_COMPILED_FUNC(at, PROCNUM) = s_inner;
	return true;
}

// Units
//
// A unit covers one 32-byte line of DS code from its first instruction (head) to the end
// of the line or an instruction that always goes elsewhere. It is a row of segments: each
// is a body as in compile_group(), then a load, a store or a branch. Every segment has a
// slot, so a run can start at any of them. At its end a unit jumps to the unit of the
// next instruction, through that one's slot, without going back to runAhead().
//
// It gives the same result as running the instructions one by one:
// - A segment starts by checking that its last instruction would start before the limit,
//   which is where the scheduler would switch CPUs or end the timeslice.
// - Only accesses outside plain memory, and instructions handed to C++, can raise an event,
//   halt a CPU or freeze the bus. The first add JIT_LINK_STOP to the time, so the next
//   check fails; the others return to arm_jit_back, which looks at all of it.
// - A write that hits compiled code ends the run the same way, since it may have hit the
//   rest of this unit. It clears the slots, so the unit is not entered again.
// - Fetch costs are known when compiling, except for ARM9 main memory outside the line,
//   which asks the emulated cache (arm_jit_fetch9).
extern "C" {
void arm_jit_dyn(); void arm_jit_leave(); void arm_jit_step_a(); void arm_jit_step_t(); void arm_jit_link(); void arm_jit_goto();
void arm_jit_sync_cpu(); void arm_jit_fetch9(); void arm_jit_idle(); void arm_jit_short();
}
extern u32 jit_link_pc;
void emit_linked_read32(u32 proc);
uint32 emit_Halfbranch(int cond);
void CompleteCondition(u32 cond, u32 _addr, u32 label);

static void init_run_env()
{
	for (int p = 0; p < 2; p++) {
		ArmRunEnv &e = arm_jit_env[p];
		e.cpu = p ? &NDS_ARM7 : &NDS_ARM9;
		e.proc = p;
		e.pages = JIT.JIT_MEM[p];
		e.last = p ? (u32 *)&MMU_timing_storage.arm7codeFetch : (u32 *)&MMU_timing_storage.arm9codeFetch;
		e.last_mask = p ? ~0u : ~3u;
		e.line = p ? 0 : (const u32 *)&MMU_timing_storage.arm9codeCache;
		e.stop = CPU_FREEZE_WAIT_IRQ | CPU_FREEZE_IDLE_LOOP | (p ? CPU_FREEZE_OVERCLOCK_HACK : 0);
		e.reschedule = nds_reschedule_flag();
		e.execute = &execute;
		e.freeze_bus = &nds.freezeBus;
		e.step[0] = op_decode[p][0];
		e.step[1] = op_decode[p][1];
	}
}
static_assert(offsetof(armcpu_t, instruct_adr) == 8 && offsetof(armcpu_t, CPSR) == 80 && offsetof(armcpu_t, freeze) == 184
	&& offsetof(ArmRunEnv, step) == 40, "arm_jit_run.S");

// A segment with several instructions, where the time left is too short for all of them. The
// first times they are interpreted one by one. If it keeps happening, arm_jit_make_short()
// writes a copy that looks at the time before each one.
struct ShortSegment {
	u32 after;  // where the unit goes on when the body is done
	u16 left;   // visits until it is worth it
	u8 length;  // bytes from the first instruction to the last
	u8 all : 1, flags : 1, thumb : 1, proc : 1; // all: the last instruction belongs to the body
};
enum { JIT_SHORT_VISITS = 64 };
bool pspnds_jit_short = true;
static_assert(sizeof(ShortSegment) == 8 && offsetof(ShortSegment, left) == 4, "arm_jit_run.S");

struct UnitExit { u32 site, pc; bool several; ShortSegment seg; };
static UnitExit s_exits[32];
static int s_nexits;
static u32 s_label[16]; // where each segment of the unit starts, by halfword
static u32 s_unitHead;

template<int PROCNUM>
static u32 code_op(u32 adr)
{
	return thumb ? _MMU_read16<PROCNUM, MMU_AT_CODE>(adr) : _MMU_read32<PROCNUM, MMU_AT_CODE>(adr);
}

// The interrupt handler in the ARM9 BIOS runs up to 263 times a frame.
bool pspnds_jit_bios = true;
static inline bool in_bios9(u32 adr) { return adr >= 0xFFFF0000; }

// Cost of an ARM7 or ARM9 BIOS code fetch. For the rest of ARM9 this only covers fetches
// known to cost 1.
template<int PROCNUM>
static u32 code_fetch(u32 adr, bool sequential)
{
	if (PROCNUM == 0)
		return in_bios9(adr) ? _MMU_accesstime<0, MMU_AT_CODE, 32, MMU_AD_READ, true>(adr, sequential) : 1;
	return thumb ? _MMU_accesstime<PROCNUM, MMU_AT_CODE, 16, MMU_AD_READ, true>(adr, sequential)
		: _MMU_accesstime<PROCNUM, MMU_AT_CODE, 32, MMU_AD_READ, true>(adr, sequential);
}

static void emit_step(u32 adr)
{
	emit_lui(psp_a2, adr >> 16);
	emit_j((u32)(thumb ? arm_jit_step_t : arm_jit_step_a));
	emit_ori(psp_a2, psp_a2, adr & 0xFFFF);
}

template<int PROCNUM>
static void emit_add_time(u32 cycles)
{
	if (cycles)
		emit_addiu(psp_s0, psp_s0, cycles << PROCNUM);
}

template<int PROCNUM>
static void emit_add_time_reg(psp_gpr_t cycles)
{
	if (PROCNUM)
		emit_sll(cycles, cycles, 1);
	emit_addu(psp_s0, psp_s0, cycles);
}

// The cycles of an access in `cycles`, or the fetch in `fetch` if that takes longer, into
// `to`. JIT_LINK_STOP is not a time, so it stays out of the comparison.
static void emit_max_access(psp_gpr_t to, psp_gpr_t cycles, psp_gpr_t fetch)
{
	emit_andi(psp_t6, cycles, 0xFFFF);
	emit_subu(psp_t7, cycles, psp_t6);
	emit_max(psp_t6, psp_t6, fetch);
	emit_addu(to, psp_t6, psp_t7);
}

// The instruction took `execute` cycles, or the access cycles in reg, and the one at adr is
// next. Fetches it and adds the time. Leaves adr in a2.
template<int PROCNUM>
static void emit_fetch(u32 adr, bool sequential, u32 execute, psp_gpr_t reg = psp_zero)
{
	emit_li(psp_a2, adr, 2);
	if (PROCNUM == 0 && (adr & 0x0F000000) == 0x02000000 && ((adr ^ s_unitHead) & ~31u)) {
		emit_jal(arm_jit_fetch9);
		if (reg == psp_zero) {
			emit_addiu(psp_t5, psp_zero, execute);
			emit_max(psp_v0, psp_v0, psp_t5);
		} else {
			emit_nop();
			emit_max_access(psp_v0, reg, psp_v0);
		}
		emit_add_time_reg<PROCNUM>(psp_v0);
		return;
	}
	const u32 fetch = code_fetch<PROCNUM>(adr, sequential);
	if (reg == psp_zero)
		emit_add_time<PROCNUM>(std::max(execute, fetch));
	else {
		if (fetch > 1) {
			emit_addiu(psp_t5, psp_zero, fetch);
			emit_max_access(reg, reg, psp_t5);
		}
		emit_add_time_reg<PROCNUM>(reg);
	}
}

// Go on at adr, which is in a2.
template<int PROCNUM>
static void emit_link(u32 adr)
{
	if (adr - s_unitHead < 32 && !((adr ^ s_unitHead) & ~31u) && s_label[(adr - s_unitHead) >> 1]) {
		emit_beq(psp_zero, psp_zero, s_label[(adr - s_unitHead) >> 1]);
		emit_nop();
		return;
	}
	uintptr_t *page = JIT.JIT_MEM[PROCNUM][(adr & 0x0FFFC000) >> 14];
	if (!page || page == s_emptyPage) {
		emit_j(arm_jit_goto);
		emit_nop();
		return;
	}
	const u32 slot = (u32)&page[(adr & 0x3FFE) >> 1];
	emit_lui(psp_t0, (slot + 0x8000) >> 16);
	emit_j(arm_jit_link);
	emit_lw(psp_t0, psp_t0, (u16)slot);
}

struct UnitBranch { u32 target, cond, execute; bool link; };

// A branch to a fixed address, with a fetch cost that can be worked out.
template<int PROCNUM>
static bool decode_branch(u32 adr, u32 op, u32 head, UnitBranch &b)
{
	b.cond = 0xE;
	b.link = false;
	b.execute = 3;
	if (thumb) {
		if ((op & 0xF000) == 0xD000) {
			b.cond = (op >> 8) & 0xF;
			if (b.cond >= 0xE)
				return false;
			b.target = adr + 4 + ((s32)(s8)op << 1);
		} else if ((op & 0xF800) == 0xE000) {
			b.target = adr + 4 + (((s32)(op << 21) >> 21) << 1);
			b.execute = 1;
		} else if ((op & 0xF800) == 0xF800 && adr != head) {
			const u32 first = code_op<PROCNUM>(adr - 2);
			if ((first & 0xF800) != 0xF000)
				return false;
			b.target = adr + 2 + (((s32)(first << 21) >> 21) << 12) + ((op & 0x7FF) << 1);
			b.execute = 4;
			b.link = true;
		} else
			return false;
	} else {
		if ((op & 0x0E000000) != 0x0A000000 || (op >> 28) == 0xF)
			return false;
		b.cond = op >> 28;
		b.link = op & (1u << 24);
		b.target = (adr + 8 + (((s32)(op << 8) >> 8) << 2)) & ~3u;
	}
	if (PROCNUM == 1)
		return b.target != adr + (thumb ? 2 : 4);
	if (in_bios9(adr))
		return in_bios9(b.target) && b.target != adr + 4;
	return b.target < 0x03000000;
}

// Leaves a plain load or store in currentBlock, set up to charge its own cost.
template<int PROCNUM>
static bool decode_access(u32 adr, u32 op)
{
	if (arm_jit_hot_op(PROCNUM, thumb ? 1 : 0, op) || !arm_jit_cycles_need_live(op, thumb ? 1 : 0) || !decode_native(adr, op))
		return false;
	const u32 kind = currentBlock.getOP(0)._op;
	if (kind != OP_LDR && kind != OP_LDRH && kind != OP_LDRB && kind != OP_STR && kind != OP_STRH && kind != OP_STRB)
		return false;
	return emit_access_cost(PROCNUM, op, adr, thumb);
}

// The way into a segment from outside. The mirrors of an address share its slot, and the
// address is built into the code, so any other mirror runs one instruction at a time.
// The word before it is where the segment itself starts, see unit_segment().
static uintptr_t emit_unit_entry(u32 adr, u32 inner)
{
	emit_Write32(inner ? inner : emit_getCurrAdr() + 7 * 4);
	const uintptr_t entry = (uintptr_t)emit_GetPtr();
	emit_li(psp_t0, adr, 2);
	if (inner) {
		emit_beq(psp_a2, psp_t0, inner);
		emit_nop();
	} else {
		emit_beq(psp_a2, psp_t0, emit_getCurrAdr() + 4 * 4);
		emit_nop();
	}
	emit_j((u32)(thumb ? arm_jit_step_t : arm_jit_step_a));
	emit_nop();
	return entry;
}

// Where the segment at adr starts if a unit has one, else 0. Only for use from the same
// line: a write to a line drops all of its units at once.
template<int PROCNUM>
static u32 unit_segment(u32 adr)
{
	const uintptr_t f = JIT_COMPILED_FUNC(adr, PROCNUM);
	if (f < (uintptr_t)CodeCache || f >= (uintptr_t)CodeCache + ARM_JIT_CODE_SIZE)
		return 0;
	// Another mirror of the line, or the other instruction set, does not count.
	const u32 *entry = (const u32 *)f;
	return (entry[0] & 0xFFFF) == adr >> 16 && (entry[1] & 0xFFFF) == (adr & 0xFFFF) ? entry[-1] : 0;
}

template<int P> u32 direct_alu(u32, u32); template<int P> u32 direct_signed(u32, u32, u32);
template<int P> u32 direct_block(u32, u32, u32); template<int P> u64 direct_block_pc(u32, u32, u32); template<int P> u64 direct_bx(u32, u32);

enum Direct { DIRECT_NO, DIRECT_ALU, DIRECT_SIGNED, DIRECT_BLOCK, DIRECT_BLOCK_PC, DIRECT_BX, DIRECT_ACCESS };
// Instructions that a routine in blockdecoder.cpp runs without leaving the unit. The unit
// checks the condition first. DIRECT_ACCESS is a conditional load or store, done inline.
static Direct direct_kind(u32 op)
{
	if (!pspnds_jit_direct || thumb || (op >> 28) == 0xF)
		return DIRECT_NO;
	const u32 rd = REG_POS(op, 12), rn = REG_POS(op, 16), rm = op & 15;
	if ((op & 0x0FFFFFD0) == 0x012FFF10)
		return rm == 15 || ((op & 0x20) && block_procnum) ? DIRECT_NO : DIRECT_BX;
	if ((op & 0x0E400000) == 0x08000000) {
		const u32 pu = (op >> 23) & 3;
		if (rn == 15 || !(op & 0xFFFF) || (pu != 1 && pu != 2))
			return DIRECT_NO;
		if (!(op & 0x8000)) return DIRECT_BLOCK;
		return (op & (1u << 20)) ? DIRECT_BLOCK_PC : DIRECT_NO;
	}
	if (op & 0x0C000000)
		return DIRECT_NO;
	const bool imm = op & (1u << 25);
	if (!imm && (op & 0x90) == 0x90) {
		if ((op & 0x60) == 0) {
			if (op & (1u << 24)) return DIRECT_NO; // SWP
			return rd == 15 || rn == 15 || rm == 15 || REG_POS(op, 8) == 15 ? DIRECT_NO : DIRECT_ALU;
		}
		return (op & (1u << 20)) && (op & 0x40) && rd != 15 && rn != 15 && (rm != 15 || (op & (1u << 22)))
			&& ((op & (1u << 24)) || !(op & (1u << 21))) // no such form
			&& !(((op & (1u << 21)) || !(op & (1u << 24))) && rn == rd) ? DIRECT_SIGNED : DIRECT_NO;
	}
	const u32 alu = (op >> 21) & 15;
	if (alu >= 8 && alu <= 11 && !(op & (1u << 20)))
		return (op & 0x0FFF0FF0) == 0x016F0F10 && rm != 15 && rd != 15 ? DIRECT_ALU // CLZ
			: (op & 0x0FFF0FFF) == 0x010F0000 && rd != 15 ? DIRECT_ALU : DIRECT_NO; // MRS CPSR
	if (rd == 15 && (alu < 8 || alu > 11))
		return DIRECT_NO;
	if (rn == 15 || (!imm && (rm == 15 || ((op & 0x10) && REG_POS(op, 8) == 15))))
		return DIRECT_NO;
	return DIRECT_ALU;
}

template<int PROCNUM>
static void compile_unit()
{
	const u32 isize = thumb ? 2 : 4;
	const u32 head = base_adr;
	bool step = line_breaks(PROCNUM, head).count > JIT_MAX_BREAKS;
	if (PROCNUM == 0 && head >= 0x02000000 && (head & 0x0F000000) != 0x02000000) {
		// Fetches from here depend on the one before. In the BIOS that works as on the ARM7.
		// In Thumb code two instructions share a fetch, which nothing here allows for.
		step = !in_bios9(head) || thumb || !pspnds_jit_bios;
	}
	if (step) {
		arm_jit_set_func(head, PROCNUM, thumb ? (uintptr_t)arm_jit_step_t : (uintptr_t)arm_jit_step_a);
		return;
	}
	const u32 end = (head & ~31u) + 32;
	u32 rd = 0, value = 0, execute = 0;
	s_unitHead = head;
	s_nexits = 0;
	memset(s_label, 0, sizeof(s_label));
	void *const flush_from = emit_GetPtr();
	void *code_ptr = (void *)emit_unit_entry(head, 0);

	u32 at = head;
	bool more = true;
	while (more) {
		if (at != head)
			if (const u32 segment = unit_segment<PROCNUM>(at)) {
				emit_j(segment);
				emit_nop();
				break;
			}
		s_label[(at - head) >> 1] = emit_getCurrAdr();

		// How far the body goes, and its cost.
		u32 cost = 0, last = at;
		bool all = false;
		for (;;) {
			if (decode_group_op(last, code_op<PROCNUM>(last), rd, value, execute) == GROUP_NO)
				break;
			if (last + isize == end) {
				all = true;
				break;
			}
			last += isize;
			cost += std::max(execute, code_fetch<PROCNUM>(last, true));
		}
		const u32 op = code_op<PROCNUM>(last);
		const u32 body = all ? end : last;
		UnitBranch branch;
		const bool literal = !all && thumb && (op & 0xF800) == 0x4800;
		const bool access = !all && (literal || decode_access<PROCNUM>(last, op));
		const bool jump = !all && !access && decode_branch<PROCNUM>(last, op, head, branch);
		Direct direct = all || access || jump ? DIRECT_NO : direct_kind(op);
		const u32 always = (op & 0x0FFFFFFF) | 0xE0000000;
		if (!all && !access && !jump && !thumb && pspnds_jit_direct && direct == DIRECT_NO && (op >> 28) < 0xE
			&& ((op & 0x0C000000) == 0x04000000 || (op & 0x0E000090) == 0x90)
			&& decode_access<PROCNUM>(last, always))
			direct = DIRECT_ACCESS;
		const ArmJitHotOp hot = all || access || jump || direct ? 0 : pick_hot_op<PROCNUM>(last, op, false);
		const bool native = !all && !access && !jump && !hot && !direct && decode_native(last, op);

		if (body == at && !access && !jump && !hot && !native && !direct) {
			emit_step(last);
			break;
		}
		if (cost) {
			emit_addiu(psp_t1, psp_s0, cost << PROCNUM);
			emit_slt(psp_t1, psp_t1, psp_s1);
		} else
			emit_slt(psp_t1, psp_s0, psp_s1);
		s_exits[s_nexits].pc = at;
		s_exits[s_nexits].several = false;
		s_exits[s_nexits++].site = emit_getPointAdr();
		emit_beq(psp_t1, psp_zero, emit_getCurrAdr() + 8);
		emit_lui(psp_a2, at >> 16);

		currentBlock.emitGroupBegin();
		for (u32 a = at; a != body; a += isize) {
			switch (decode_group_op(a, code_op<PROCNUM>(a), rd, value, execute)) {
			case GROUP_ADD_HI:
				emit_lw(psp_a0, RCPU, _reg(rd));
				emit_lw(psp_a1, RCPU, _reg(value));
				emit_addu(psp_a0, psp_a0, psp_a1);
				emit_sw(psp_a0, RCPU, _reg(rd));
				break;
			case GROUP_SET_REG:
				emit_li(psp_a0, value, 2);
				emit_sw(psp_a0, RCPU, _reg(rd));
				break;
			default:
				currentBlock.emitGroupOp<PROCNUM>(thumb);
				break;
			}
		}
		const bool flags = currentBlock.emitGroupEnd();
		emit_add_time<PROCNUM>(cost);
		if (cost && pspnds_jit_short) {
			UnitExit &e = s_exits[s_nexits - 1];
			e.several = true;
			const ShortSegment seg = { emit_getCurrAdr(), JIT_SHORT_VISITS, (u8)(last - at), all, flags, thumb, PROCNUM };
			e.seg = seg;
		}
		const u32 next = last + isize;
		more = false;

		if (all) {
			emit_fetch<PROCNUM>(end, true, execute);
			emit_link<PROCNUM>(end);
		} else if (access) {
			psp_gpr_t cycles = psp_v1;
			jit_link_pc = last;
			if (literal) {
				emit_li(psp_a0, ((last + 4) & ~3u) + ((op & 0xFF) << 2), 2);
				emit_linked_read32(PROCNUM);
				emit_sw(psp_v0, RCPU, _reg((op >> 8) & 7));
			} else {
				decode_access<PROCNUM>(last, op);
				const u32 kind = currentBlock.getOP(0)._op;
				if (kind == OP_STR || kind == OP_STRH || kind == OP_STRB)
					cycles = psp_v0;
				currentBlock.emitGroupBegin();
				currentBlock.emitGroupOp<PROCNUM>(thumb);
				currentBlock.emitGroupEnd();
			}
			if (next == end) {
				if (cycles == psp_v0) {
					emit_move(psp_v1, psp_v0);
					cycles = psp_v1;
				}
				emit_fetch<PROCNUM>(end, true, 0, cycles);
				emit_link<PROCNUM>(end);
			} else {
				const u32 fetch = code_fetch<PROCNUM>(next, true);
				if (fetch > 1) {
					emit_addiu(psp_t5, psp_zero, fetch);
					emit_max_access(cycles, cycles, psp_t5);
				}
				emit_add_time_reg<PROCNUM>(cycles);
				more = true;
			}
		} else if (jump) {
			u32 skip = 0, skipFrom = 0;
			if (branch.cond != 0xE) {
				if (!flags)
					emit_lbu(psp_gp, RCPU, _flags + 3);
				skip = emit_Halfbranch(branch.cond);
				skipFrom = emit_getCurrAdr();
			}
			if (branch.link) {
				emit_li(psp_t0, thumb ? next | 1 : next, 2);
				emit_sw(psp_t0, RCPU, _reg(14));
			}
			emit_fetch<PROCNUM>(branch.target, false, branch.execute);
			if (idle_skip_enabled() && idle_skip_is_candidate(last, op, thumb)) {
				emit_li(psp_a0, (u32)idle_skip_entry(PROCNUM, last), 2);
				emit_lui(psp_a1, last >> 16);
				emit_jal(arm_jit_idle);
				emit_ori(psp_a1, psp_a1, last & 0xFFFF);
			}
			emit_link<PROCNUM>(branch.target);
			if (branch.cond != 0xE) {
				CompleteCondition(branch.cond, skip, emit_getCurrAdr() + (emit_getCurrAdr() - skipFrom) + 8);
				emit_fetch<PROCNUM>(next, true, 1);
				if (next == end)
					emit_link<PROCNUM>(end);
				else
					more = true;
			}
		} else if (direct) {
			u32 skip = 0, skipFrom = 0;
			const u32 cond = op >> 28;
			if (cond != 0xE) {
				if (!flags)
					emit_lbu(psp_gp, RCPU, _flags + 3);
				skip = emit_Halfbranch(cond);
				skipFrom = emit_getCurrAdr();
			}
			psp_gpr_t cycles = psp_v0;
			if (direct == DIRECT_ACCESS) {
				jit_link_pc = last;
				decode_access<PROCNUM>(last, always);
				const u32 kind = currentBlock.getOP(0)._op;
				if (kind != OP_STR && kind != OP_STRH && kind != OP_STRB)
					cycles = psp_v1;
				currentBlock.emitGroupBegin();
				currentBlock.emitGroupOp<PROCNUM>(thumb);
				currentBlock.emitGroupEnd();
			} else {
				emit_li(psp_a0, always, 2);
				emit_li(psp_a1, last, 2);
				emit_jal((u32)(direct == DIRECT_ALU ? (void *)direct_alu<PROCNUM> : direct == DIRECT_SIGNED ? (void *)direct_signed<PROCNUM>
					: direct == DIRECT_BLOCK ? (void *)direct_block<PROCNUM> : direct == DIRECT_BLOCK_PC ? (void *)direct_block_pc<PROCNUM> : (void *)direct_bx<PROCNUM>));
				emit_addu(psp_a2, psp_s2, psp_s0);
			}
			if (direct == DIRECT_BLOCK_PC || direct == DIRECT_BX) {
				emit_j((u32)arm_jit_dyn);
				emit_nop();
				if (cond != 0xE) {
					CompleteCondition(cond, skip, emit_getCurrAdr() + (emit_getCurrAdr() - skipFrom) + 8);
					emit_fetch<PROCNUM>(next, true, 1);
					if (next == end)
						emit_link<PROCNUM>(end);
					else
						more = true;
				}
			} else if (next == end) {
				if (cycles == psp_v0) {
					emit_move(psp_v1, psp_v0);
					cycles = psp_v1;
				}
				emit_fetch<PROCNUM>(end, true, 0, cycles);
				emit_link<PROCNUM>(end);
				if (cond != 0xE) {
					CompleteCondition(cond, skip, emit_getCurrAdr() + (emit_getCurrAdr() - skipFrom) + 8);
					emit_fetch<PROCNUM>(end, true, 1);
					emit_link<PROCNUM>(end);
				}
			} else {
				const u32 fetch = code_fetch<PROCNUM>(next, true);
				if (fetch > 1) {
					emit_addiu(psp_t5, psp_zero, fetch);
					emit_max_access(cycles, cycles, psp_t5);
				}
				emit_add_time_reg<PROCNUM>(cycles);
				if (cond != 0xE) {
					emit_beq(psp_zero, psp_zero, emit_getCurrAdr() + 3 * 4);
					emit_nop();
					CompleteCondition(cond, skip, emit_getCurrAdr() + (emit_getCurrAdr() - skipFrom) + 8);
					emit_add_time<PROCNUM>(std::max(1u, fetch));
				}
				more = true;
			}
		} else if (hot) {
			emit_lui(psp_a2, last >> 16);
			emit_jal(arm_jit_sync_cpu);
			emit_ori(psp_a2, psp_a2, last & 0xFFFF);
			emit_li(psp_a0, op, 2);
			emit_j(hot);
			emit_move(psp_ra, psp_s3);
		} else if (native) {
			decode_native(last, op);
			emit_li(psp_a2, last, 2);
			emit_jal(arm_jit_sync_cpu);
			emit_move(psp_k0, psp_s4);
			emit_single_body<PROCNUM>();
			emit_j(arm_jit_finish_fn(PROCNUM, thumb ? 1 : 0, currentBlock.manualPrefetch));
			emit_move(psp_ra, psp_s3);
		} else
			emit_step(last);

		at = next;
	}

	for (int i = 0; i < s_nexits; i++) {
		patch_group_exit(s_exits[i].site);
		if (s_exits[i].several) {
			emit_jal(arm_jit_short);
			emit_ori(psp_a2, psp_a2, s_exits[i].pc & 0xFFFF);
			const u32 *w = (const u32 *)&s_exits[i].seg;
			for (u32 k = 0; k < sizeof(ShortSegment) / 4; k++)
				emit_Write32(w[k]);
			continue;
		}
		emit_j((u32)(thumb ? arm_jit_step_t : arm_jit_step_a));
		emit_ori(psp_a2, psp_a2, s_exits[i].pc & 0xFFFF);
	}

	arm_jit_set_func(head, PROCNUM, (uintptr_t)code_ptr);
	if (JIT_COMPILED_FUNC(head, PROCNUM) == (uintptr_t)code_ptr)
		for (u32 a = head + isize; a < at; a += isize) {
			uintptr_t &slot = JIT_COMPILED_FUNC(a, PROCNUM);
			if (s_label[(a - head) >> 1]) {
				if (!slot || slot == s_inner || slot == s_innerAgain)
					slot = emit_unit_entry(a, s_label[(a - head) >> 1]);
			} else if (!slot)
				slot = s_inner;
		}
	make_address_range_executable((u32)flush_from, (u32)emit_GetPtr());
}

template<int PROCNUM>
static void compile_short(const ShortSegment &seg, const u32 at)
{
	const u32 isize = thumb ? 2 : 4;
	u32 exits[17], pcs[17];
	int n = 0;
	const u32 last = at + seg.length;
	for (u32 a = at; ; a += isize) {
		emit_slt(psp_t1, psp_s0, psp_s1);
		pcs[n] = a;
		exits[n++] = emit_getPointAdr();
		emit_beq(psp_t1, psp_zero, emit_getCurrAdr() + 8);
		emit_lui(psp_a2, a >> 16);
		if (a == last && !seg.all)
			break;
		u32 rd = 0, value = 0, execute = 0;
		currentBlock.emitGroupBegin();
		switch (decode_group_op(a, code_op<PROCNUM>(a), rd, value, execute)) {
		case GROUP_ADD_HI:
			emit_lw(psp_a0, RCPU, _reg(rd));
			emit_lw(psp_a1, RCPU, _reg(value));
			emit_addu(psp_a0, psp_a0, psp_a1);
			emit_sw(psp_a0, RCPU, _reg(rd));
			break;
		case GROUP_SET_REG:
			emit_li(psp_a0, value, 2);
			emit_sw(psp_a0, RCPU, _reg(rd));
			break;
		default:
			currentBlock.emitGroupOp<PROCNUM>(thumb);
			break;
		}
		currentBlock.emitGroupEnd();
		if (a == last)
			break;
		emit_add_time<PROCNUM>(std::max(execute, code_fetch<PROCNUM>(a + isize, true)));
	}
	if (seg.flags)
		emit_lbu(psp_gp, RCPU, _flags + 3);
	emit_j(seg.after);
	emit_nop();
	for (int i = 0; i < n; i++) {
		patch_group_exit(exits[i]);
		emit_j(arm_jit_leave);
		emit_ori(psp_a2, psp_a2, pcs[i] & 0xFFFF);
	}
}

// Called by arm_jit_short. `seg` sits right behind the two instructions that got here.
extern "C" u32 arm_jit_make_short(ShortSegment *seg, u32 at)
{
	if (GetFreeSpace() < 16 * 1024) {
		seg->left = 0xFFFF; // the cache is emptied soon
		return (u32)(seg->thumb ? arm_jit_step_t : arm_jit_step_a);
	}
	thumb = seg->thumb;
	block_procnum = seg->proc;
	const u32 code = (u32)emit_GetPtr();
	if (seg->proc)
		compile_short<1>(*seg, at);
	else
		compile_short<0>(*seg, at);
	make_address_range_executable(code, (u32)emit_GetPtr());
	// The pad jumps straight there from now on.
	u32 *const pad = (u32 *)seg - 2;
	pad[0] = 0x08000000 | ((code >> 2) & 0x03FFFFFF);
	make_address_range_executable((u32)pad, (u32)(pad + 1));
	return code;
}

// Much code runs only once, while a game starts or loads. With groups on, an empty
// entry is interpreted the first time, which keeps that code out of the cache.
template<int PROCNUM> u32 arm_jit_compile()
{
	if (!pspnds_jit_groups)
		return compile_now<PROCNUM>();
	const u32 adr = ARMPROC.instruct_adr;
	arm_jit_set_func(adr, PROCNUM, s_innerAgain);
	return op_decode[PROCNUM][ARMPROC.CPSR.bits.T]();
}

template<int PROCNUM> static u32 compile_now()
{
	const bool locked = psp_offload_arm7_parallel();
	if (locked)
		jit_compile_lock();

   // prevent endless recompilation of self-modifying code, which would be a memleak since we only free code all at once.
	// also allows us to clear compiled_funcs[] while leaving it sparsely allocated, if the OS does memory overcommit.
	block_procnum = PROCNUM;
   interpreted_cycles = 0;

   thumb = ARMPROC.CPSR.bits.T == 1;
   base_adr = ARMPROC.instruct_adr;
   pc = base_adr;

   currentBlock.start_addr = base_adr;

	/*u32 mask_adr = (base_adr & 0x07FFFFFE) >> 4;
	if(((recompile_counts[mask_adr >> 1] >> 4*(mask_adr & 1)) & 0xF) > 8)
	{
		ArmOpCompiled f = op_decode[PROCNUM][thumb];
		arm_jit_set_func(base_adr, PROCNUM, (uintptr_t)f);
		return f();
	}
	recompile_counts[mask_adr >> 1] += 1 << 4*(mask_adr & 1);*/

   if (GetFreeSpace() < 16 * 1024 || itp_desc_used >= 2048){
      //printf("Dynarec code reset\n");
      arm_jit_reset(true,true);
      pspnds_jit_full_resets++;
   }

   {
      u32 opcode = thumb ? _MMU_read16<PROCNUM, MMU_AT_CODE>(base_adr) : _MMU_read32<PROCNUM, MMU_AT_CODE>(base_adr);
      if (pspnds_jit_units) {
         compile_unit<PROCNUM>();
         return op_decode[PROCNUM][thumb ? 1 : 0]();
      }
      if (pspnds_jit_groups && !locked && compile_group<PROCNUM>(locked))
         return op_decode[PROCNUM][thumb ? 1 : 0]();
      ArmJitHotOp hot = pick_hot_op<PROCNUM>(base_adr, opcode, locked);
      if (hot) {
         arm_jit_set_func(base_adr, PROCNUM, (uintptr_t)emit_hot_stub(hot, opcode, PROCNUM));
         if (locked)
            jit_compile_unlock();
         return hot(opcode, base_adr);
      }
   }

   currentBlock.clearBlock(); 

   if (!thumb) {
      build_ArmBasicblock<PROCNUM>(); 
      currentBlock.optimize_basicblock();
      /*ArmOpCompiled f = op_decode[PROCNUM][thumb];
		arm_jit_set_func(base_adr, PROCNUM, (uintptr_t)f);
		return f();*/
   }else{
      build_ThumbBasicblock<PROCNUM>();
      currentBlock.optimize_basicblockThumb();
   }

   if (currentBlock.onlyITP && currentBlock.getNOpcodes() == 1) {
      arm_jit_set_func(base_adr, PROCNUM, (uintptr_t)op_decode[PROCNUM][thumb ? 1 : 0]);
      if (locked)
         jit_compile_unlock();
      return interpreted_cycles;
   }

   u32 compiled = (currentBlock.getNOpcodes() == 1 && !currentBlock.onlyITP)
      ? compile_single<PROCNUM>() : compile_basicblock<PROCNUM>();
   if (locked)
      jit_compile_unlock();
   return compiled;
}

template u32 arm_jit_compile<0>();
template u32 arm_jit_compile<1>();

extern "C" int pspnds_jit_slice_live(void);

extern "C" uintptr_t arm_jit_lookup(u32 proc)
{
	armcpu_t *cpu = proc ? &NDS_ARM7 : &NDS_ARM9;
	cpu->instruct_adr &= cpu->CPSR.bits.T ? 0xFFFFFFFE : 0xFFFFFFFC;
	return JIT_COMPILED_FUNC(cpu->instruct_adr, proc);
}

extern "C" u32 arm_jit_compile_proc(u32 proc)
{
	return proc ? arm_jit_compile<1>() : arm_jit_compile<0>();
}

extern "C" u32 arm_jit_exec_proc(u32 proc)
{
	return proc ? armcpu_exec<1, true>() : armcpu_exec<0, true>();
}

extern "C" s32 arm_jit_catchup_step(u32 proc, s32 self, s32 other, const u64 *timer_base)
{
	if (proc == 0)
	{
		self += (s32)armcpu_exec<0, true>();
		nds_timer = *timer_base + (self < other ? self : other);
	}
	else
	{
		self += (s32)(armcpu_exec<1, true>() << 1);
		nds_timer = *timer_base + (other < self ? other : self);
	}
	return self;
}

extern "C" int arm_jit_is_native(uintptr_t fn)
{
	uintptr_t start = (uintptr_t)CodeCache;
	return fn >= start && fn < start + ARM_JIT_CODE_SIZE;
}

extern "C" int arm_jit_catchup_cont(u32 proc, s32 self, s32 other, s32 s32next)
{
	if (self >= other || self >= s32next)
		return 0;
	if (!pspnds_jit_slice_live())
		return 0;
	armcpu_t *cpu = proc ? &NDS_ARM7 : &NDS_ARM9;
	u32 mask = proc ? (CPU_FREEZE_WAIT_IRQ | CPU_FREEZE_OVERCLOCK_HACK) : CPU_FREEZE_WAIT_IRQ;
	if (cpu->freeze & mask)
		return 0;
	if (nds.freezeBus)
		return 0;
	return 1;
}

extern "C" void arm_jit_publish_timer(const u64 *timer_base, s32 arm9, s32 arm7)
{
	nds_timer = *timer_base + (arm9 < arm7 ? arm9 : arm7);
}

// How far the running block may go before the scheduler needs control back.
// A block that starts outside a catch-up loop has no window and runs one
// instruction, which is what the interpreter schedule expects there.
static bool slice_armed = false;
static bool slice_live = false;
static u32 slice_proc = 0;
static s32 slice_arm9 = 0;
static s32 slice_arm7 = 0;
static s32 slice_limit = 0;
static s32 slice_entry_self = 0;
static s32 slice_entry_other = 0;
static const u64 *slice_base = 0;
static u32 slice_total = 0;
u32 arm_jit_slice_total = 0;

extern "C" void arm_jit_begin_exec(u32 proc, s32 arm9, s32 arm7, s32 limit, const u64 *timer_base)
{
	slice_proc = proc;
	slice_arm9 = arm9;
	slice_arm7 = arm7;
	slice_limit = limit;
	slice_entry_self = proc ? arm7 : arm9;
	slice_entry_other = proc ? arm9 : arm7;
	slice_base = timer_base;
	slice_armed = true;
}

extern "C" void arm_jit_end_exec()
{
	slice_armed = false;
}

// Called on entry to every block longer than one instruction.
extern "C" void arm_jit_block_begin()
{
	slice_total = 0;
	arm_jit_slice_total = 0;
	slice_live = slice_armed;
	slice_armed = false;
}

extern "C" int arm_jit_block_continue(u32 cycles)
{
	slice_total += cycles;
	arm_jit_slice_total = slice_total;
	if (!slice_live)
		return 0;
	if (slice_proc)
		slice_arm7 += (s32)(cycles << 1);
	else
		slice_arm9 += (s32)cycles;
	if (slice_base)
		nds_timer = *slice_base + (slice_arm9 < slice_arm7 ? slice_arm9 : slice_arm7);

	s32 self = slice_proc ? slice_arm7 : slice_arm9;
	if (self >= slice_limit)
		return 0;
	if (slice_entry_self >= slice_entry_other)
		return 0;
	if (self >= slice_entry_other)
		return 0;
	if (!pspnds_jit_slice_live())
		return 0;
	armcpu_t *cpu = slice_proc ? &NDS_ARM7 : &NDS_ARM9;
	u32 mask = slice_proc ? (CPU_FREEZE_WAIT_IRQ | CPU_FREEZE_OVERCLOCK_HACK) : CPU_FREEZE_WAIT_IRQ;
	if (cpu->freeze & mask)
		return 0;
	if (nds.freezeBus)
		return 0;
	return 1;
}

void arm_jit_reset(bool enable, bool suppress_msg)
{
   if (!suppress_msg)
	   printf("CPU mode: %s\n", enable?"JIT":"Interpreter");

   saveBlockSizeJIT = my_config.DynarecBlockSize; //CommonSettings.jit_max_block_size;
   pspnds_jit_lookback = 2 * (saveBlockSizeJIT - 1);
   pspnds_jit_groups = s_groupsWanted && saveBlockSizeJIT == 1 && CommonSettings.advanced_timing
      && !psp_offload_arm7_parallel();
   pspnds_jit_units = pspnds_jit_groups && s_unitsWanted;
   jit_rcpu = pspnds_jit_units ? psp_s4 : psp_k0;
   s_inner = pspnds_jit_units ? (uintptr_t)arm_jit_inner : (uintptr_t)group_inner;
   s_innerAgain = pspnds_jit_units ? (uintptr_t)arm_jit_inner_again : (uintptr_t)group_inner_again;
   init_run_env();
   slice_armed = slice_live = false;

   // MMU writes always clear JIT entries when HAVE_JIT is compiled in, even if
   // the interpreter is the active CPU. Map the banks before any RAM write.
#ifdef PSP
   pspnds_hw_mark("jit-map-begin");
#endif
   init_jit_mem();
#ifdef PSP
   pspnds_hw_mark("jit-map-end");
#endif

   // Always drop compiled pointers. A later ROM load can run with the
   // interpreter while the previous code cache is already gone.
   #define JITFREE(x) memset(x,0,sizeof(x));
      for (int i = 0; i < JIT_MAIN_PAGES; i++)
         if (s_mainPages[i])
            memset(s_mainPages[i], 0, JIT_PAGE_SLOTS * sizeof(uintptr_t));
      JITFREE(JIT.SWIRAM);
      JITFREE(JIT.ARM9_ITCM);
      JITFREE(JIT.ARM9_LCDC);
      JITFREE(JIT.ARM9_BIOS);
      JITFREE(JIT.ARM7_BIOS);
      JITFREE(JIT.ARM7_ERAM);
      JITFREE(JIT.ARM7_WIRAM);
      JITFREE(JIT.ARM7_WRAM);
   #undef JITFREE

#ifdef PSP
   pspnds_hw_mark("jit-tables-cleared");
#endif
   resetCodeCache();
#ifdef PSP
   pspnds_hw_mark("jit-cache-cleared");
#endif
   itp_desc_used = 0;

   if (enable)
   {
      //printf("JIT: max block size %d instruction(s)\n", CommonSettings.jit_max_block_size);
   }
}

void arm_jit_close()
{
   for (int i = 0; i < JIT_MAIN_PAGES; i++) {
      if (!s_mainPages[i])
         continue;
      map_main_page(i, s_emptyPage);
      free(s_mainPages[i]);
      s_mainPages[i] = 0;
   }
   resetCodeCache();
   itp_desc_used = 0;
}
