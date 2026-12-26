#include "jit_hot.h"

#include "armcpu.h"
#include "MMU.h"
#include "MMU_timing.h"
#include "instructions.h"

#ifdef ARMPROC
#undef ARMPROC
#endif
#define ARMPROC (PROCNUM ? NDS_ARM7 : NDS_ARM9)

template<int PROCNUM, int thumb>
static u32 finish_hot(u32 execute)
{
	u32 next = ARMPROC.next_instruction;
	u32 fetch;
	if (thumb) {
		next &= 0xFFFFFFFE;
		fetch = (PROCNUM == 0) ? MMU_codeFetchCycles<PROCNUM, 32>(next) : MMU_codeFetchCycles<PROCNUM, 16>(next);
	} else {
		next &= 0xFFFFFFFC;
		fetch = MMU_codeFetchCycles<PROCNUM, 32>(next);
	}
	ARMPROC.instruct_adr = ARMPROC.next_instruction;
	return MMU_fetchExecuteCycles<PROCNUM>(execute, fetch);
}

template<int PROCNUM>
static u32 hot_arm_fetch()
{
	u32 i = _MMU_read32<PROCNUM, MMU_AT_CODE>(ARMPROC.instruct_adr);
	ARMPROC.instruction = i;
	ARMPROC.next_instruction = ARMPROC.instruct_adr + 4;
	ARMPROC.R[15] = ARMPROC.instruct_adr + 8;
	return i;
}

template<int PROCNUM>
static u32 hot_arm_b()
{
	u32 i = hot_arm_fetch<PROCNUM>();
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 off = ((s32)i << 8) >> 8;
		if (CONDITION(i) == 0xF) {
			ARMPROC.R[14] = ARMPROC.next_instruction;
			ARMPROC.CPSR.bits.T = 1;
		}
		ARMPROC.R[15] += off << 2;
		ARMPROC.R[15] &= 0xFFFFFFFC | (ARMPROC.CPSR.bits.T << 1);
		ARMPROC.next_instruction = ARMPROC.R[15];
		execute = 3;
	}
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static u32 hot_arm_bl()
{
	u32 i = hot_arm_fetch<PROCNUM>();
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 off = ((s32)i << 8) >> 8;
		if (CONDITION(i) == 0xF) {
			ARMPROC.CPSR.bits.T = 1;
			ARMPROC.R[15] += 2;
		}
		ARMPROC.R[14] = ARMPROC.next_instruction;
		ARMPROC.R[15] += off << 2;
		ARMPROC.R[15] &= 0xFFFFFFFC | (ARMPROC.CPSR.bits.T << 1);
		ARMPROC.next_instruction = ARMPROC.R[15];
		execute = 3;
	}
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static u32 hot_arm_cmp_tst()
{
	u32 i = hot_arm_fetch<PROCNUM>();
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR))
		execute = arm_instructions_set[PROCNUM][INSTRUCTION_INDEX(i)](i);
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static u32 hot_arm_bx()
{
	u32 i = hot_arm_fetch<PROCNUM>();
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 tmp = ARMPROC.R[i & 0xF];
		ARMPROC.CPSR.bits.T = tmp & 1;
		ARMPROC.R[15] = tmp & (0xFFFFFFFC | ((tmp & 1) << 1));
		ARMPROC.next_instruction = ARMPROC.R[15];
		execute = 3;
	}
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static u32 hot_arm_ldmia()
{
	u32 i = hot_arm_fetch<PROCNUM>();
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 c = 0;
		u32 start = ARMPROC.R[(i >> 16) & 0xF];
		for (int b = 0; b < 15; b++) {
			if (i & (1u << b)) {
				ARMPROC.R[b] = _MMU_read32<PROCNUM>(start & 0xFFFFFFFC);
				c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_READ>(start);
				start += 4;
			}
		}
		if (i & (1u << 15)) {
			u32 tmp = _MMU_read32<PROCNUM>(start & 0xFFFFFFFC);
			if (PROCNUM == 0) {
				ARMPROC.CPSR.bits.T = tmp & 1;
				ARMPROC.R[15] = tmp & 0xFFFFFFFE;
			} else {
				ARMPROC.R[15] = tmp & 0xFFFFFFFC;
			}
			ARMPROC.next_instruction = ARMPROC.R[15];
			c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_READ>(start);
		}
		execute = MMU_aluMemCycles<PROCNUM>(2, c);
	}
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static u32 hot_arm_stmia()
{
	u32 i = hot_arm_fetch<PROCNUM>();
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 c = 0;
		u32 start = ARMPROC.R[(i >> 16) & 0xF];
		for (int b = 0; b < 16; b++) {
			if (i & (1u << b)) {
				_MMU_write32<PROCNUM>(start & 0xFFFFFFFC, ARMPROC.R[b]);
				c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(start);
				start += 4;
			}
		}
		execute = MMU_aluMemCycles<PROCNUM>(1, c);
	}
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static u32 hot_thumb_bl_setup()
{
	u32 i = _MMU_read16<PROCNUM, MMU_AT_CODE>(ARMPROC.instruct_adr);
	ARMPROC.instruction = i;
	ARMPROC.next_instruction = ARMPROC.instruct_adr + 2;
	ARMPROC.R[15] = ARMPROC.instruct_adr + 4;
	return i;
}

template<int PROCNUM>
static u32 hot_thumb_bl10()
{
	u32 i = hot_thumb_bl_setup<PROCNUM>();
	ARMPROC.R[14] = ARMPROC.R[15] + ((((s32)i << 21) >> 21) << 12);
	return finish_hot<PROCNUM, 1>(1);
}

template<int PROCNUM>
static u32 hot_thumb_bl11()
{
	u32 i = hot_thumb_bl_setup<PROCNUM>();
	ARMPROC.R[15] = ARMPROC.R[14] + ((i & 0x7FF) << 1);
	ARMPROC.R[14] = ARMPROC.next_instruction | 1;
	ARMPROC.next_instruction = ARMPROC.R[15];
	return finish_hot<PROCNUM, 1>(4);
}

template<int PROCNUM>
static u32 hot_thumb_blx()
{
	u32 i = hot_thumb_bl_setup<PROCNUM>();
	ARMPROC.R[15] = (ARMPROC.R[14] + ((i & 0x7FF) << 1)) & 0xFFFFFFFC;
	ARMPROC.R[14] = ARMPROC.next_instruction | 1;
	ARMPROC.next_instruction = ARMPROC.R[15];
	ARMPROC.CPSR.bits.T = 0;
	return finish_hot<PROCNUM, 1>(3);
}

template<int PROCNUM>
static u32 hot_thumb_bx()
{
	u32 i = hot_thumb_bl_setup<PROCNUM>();
	u32 rm = ARMPROC.R[(i >> 3) & 0xF];
	ARMPROC.CPSR.bits.T = rm & 1;
	ARMPROC.R[15] = rm & (0xFFFFFFFC | ((rm & 1) << 1));
	ARMPROC.next_instruction = ARMPROC.R[15];
	return finish_hot<PROCNUM, 1>(3);
}

template<int PROCNUM>
static u32 hot_thumb_ldr_pcrel()
{
	u32 i = hot_thumb_bl_setup<PROCNUM>();
	u32 adr = (ARMPROC.R[15] & 0xFFFFFFFC) + ((i & 0xFF) << 2);
	ARMPROC.R[(i >> 8) & 7] = _MMU_read32<PROCNUM>(adr & 0xFFFFFFFC);
	return finish_hot<PROCNUM, 1>(MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_READ>(3, adr));
}

static u32 hot_arm_b_0() { return hot_arm_b<0>(); }
static u32 hot_arm_b_1() { return hot_arm_b<1>(); }
static u32 hot_arm_bl_0() { return hot_arm_bl<0>(); }
static u32 hot_arm_bl_1() { return hot_arm_bl<1>(); }
static u32 hot_arm_cmp_tst_0() { return hot_arm_cmp_tst<0>(); }
static u32 hot_arm_cmp_tst_1() { return hot_arm_cmp_tst<1>(); }
static u32 hot_arm_bx_0() { return hot_arm_bx<0>(); }
static u32 hot_arm_bx_1() { return hot_arm_bx<1>(); }
static u32 hot_arm_ldmia_0() { return hot_arm_ldmia<0>(); }
static u32 hot_arm_ldmia_1() { return hot_arm_ldmia<1>(); }
static u32 hot_arm_stmia_0() { return hot_arm_stmia<0>(); }
static u32 hot_arm_stmia_1() { return hot_arm_stmia<1>(); }
static u32 hot_thumb_bl10_0() { return hot_thumb_bl10<0>(); }
static u32 hot_thumb_bl10_1() { return hot_thumb_bl10<1>(); }
static u32 hot_thumb_bl11_0() { return hot_thumb_bl11<0>(); }
static u32 hot_thumb_bl11_1() { return hot_thumb_bl11<1>(); }
static u32 hot_thumb_blx_0() { return hot_thumb_blx<0>(); }
static u32 hot_thumb_blx_1() { return hot_thumb_blx<1>(); }
static u32 hot_thumb_bx_0() { return hot_thumb_bx<0>(); }
static u32 hot_thumb_bx_1() { return hot_thumb_bx<1>(); }
static u32 hot_thumb_ldr_pcrel_0() { return hot_thumb_ldr_pcrel<0>(); }
static u32 hot_thumb_ldr_pcrel_1() { return hot_thumb_ldr_pcrel<1>(); }

ArmJitHotOp arm_jit_hot_op(int proc, int thumb, u32 opcode)
{
	if (!thumb) {
		u32 cond = opcode >> 28;
		if (cond == 0xF)
			return 0;
		if ((opcode & 0x0E000000) == 0x0A000000 && (opcode & (1u << 24)))
			return proc ? hot_arm_bl_1 : hot_arm_bl_0;
		if ((opcode & 0x0E000000) == 0x0A000000)
			return proc ? hot_arm_b_1 : hot_arm_b_0;
		if ((opcode & 0x0FFFFFF0) == 0x012FFF10)
			return proc ? hot_arm_bx_1 : hot_arm_bx_0;
		if ((opcode & 0x0C000000) == 0 && (opcode & (1u << 20))
			&& !(opcode & (1u << 25)) && (opcode & 0x90) != 0x90) {
			u32 op = (opcode >> 21) & 0xF;
			if (op == 0x8 || op == 0xA)
				return proc ? hot_arm_cmp_tst_1 : hot_arm_cmp_tst_0;
		}
		if ((opcode & 0x0E000000) == 0x02000000 && (opcode & (1u << 20))) {
			u32 op = (opcode >> 21) & 0xF;
			if (op == 0x8 || op == 0xA)
				return proc ? hot_arm_cmp_tst_1 : hot_arm_cmp_tst_0;
		}
		if ((opcode & 0x0E000000) == 0x08000000
			&& !(opcode & (1u << 24)) && (opcode & (1u << 23))
			&& !(opcode & (1u << 22)) && !(opcode & (1u << 21))
			&& (opcode & (1u << 20)))
			return proc ? hot_arm_ldmia_1 : hot_arm_ldmia_0;
		if ((opcode & 0x0E000000) == 0x08000000
			&& !(opcode & (1u << 24)) && (opcode & (1u << 23))
			&& !(opcode & (1u << 22)) && !(opcode & (1u << 21))
			&& !(opcode & (1u << 20)))
			return proc ? hot_arm_stmia_1 : hot_arm_stmia_0;
		return 0;
	}

	if ((opcode & 0xF800) == 0xF000)
		return proc ? hot_thumb_bl10_1 : hot_thumb_bl10_0;
	if ((opcode & 0xF800) == 0xF800)
		return proc ? hot_thumb_bl11_1 : hot_thumb_bl11_0;
	if ((opcode & 0xF800) == 0xE800)
		return proc ? hot_thumb_blx_1 : hot_thumb_blx_0;
	if ((opcode & 0xFF87) == 0x4700)
		return proc ? hot_thumb_bx_1 : hot_thumb_bx_0;
	if ((opcode & 0xF800) == 0x4800)
		return proc ? hot_thumb_ldr_pcrel_1 : hot_thumb_ldr_pcrel_0;
	return 0;
}
