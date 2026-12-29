#include "jit_hot.h"

#include "armcpu.h"
#include "MMU.h"
#include "MMU_timing.h"
#include "instructions.h"
#include "utils/bits.h"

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
FORCEINLINE void hot_arm_begin(u32 i, u32 pc)
{
	ARMPROC.instruction = i;
	ARMPROC.next_instruction = pc + 4;
	ARMPROC.R[15] = pc + 8;
}

template<int PROCNUM>
static u32 hot_arm_b(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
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
static u32 hot_arm_bl(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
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
static u32 hot_arm_cmp_tst(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR))
		execute = arm_instructions_set[PROCNUM][INSTRUCTION_INDEX(i)](i);
	return finish_hot<PROCNUM, 0>(execute);
}

// CMP and TST with an immediate or a plain register, the most common flag tests.
template<int PROCNUM, bool IMM>
static u32 hot_arm_cmp(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
	u32 cpsr = ARMPROC.CPSR.val;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		const u32 a = ARMPROC.R[(i >> 16) & 0xF];
		const u32 b = IMM ? ROR(i & 0xFF, (i >> 7) & 0x1E) : ARMPROC.R[i & 0xF];
		const u32 r = a - b;
		cpsr = (cpsr & 0x0FFFFFFF) | (r & 0x80000000) | ((u32)(r == 0) << 30)
			| ((u32)(a >= b) << 29) | ((((a ^ b) & (a ^ r)) >> 31) << 28);
		ARMPROC.CPSR.val = cpsr;
	}
	return finish_hot<PROCNUM, 0>(1);
}

template<int PROCNUM, bool IMM>
static u32 hot_arm_tst(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		const u32 b = IMM ? ROR(i & 0xFF, (i >> 7) & 0x1E) : ARMPROC.R[i & 0xF];
		const u32 r = ARMPROC.R[(i >> 16) & 0xF] & b;
		u32 cpsr = (ARMPROC.CPSR.val & 0x3FFFFFFF) | (r & 0x80000000) | ((u32)(r == 0) << 30);
		if (IMM && (i & 0xF00))
			cpsr = (cpsr & ~(1u << 29)) | ((b >> 31) << 29);
		ARMPROC.CPSR.val = cpsr;
	}
	return finish_hot<PROCNUM, 0>(1);
}

template<int PROCNUM>
static u32 hot_arm_bx(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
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
static void hot_arm_shift(u32 i, int setCarry, u32 &shift_op, u32 &c)
{
	c = ARMPROC.CPSR.bits.C;
	if (i & (1u << 25)) {
		shift_op = ROR(i & 0xFF, (i >> 7) & 0x1E);
		if (setCarry && ((i >> 8) & 0xF))
			c = BIT31(shift_op);
		return;
	}

	u32 rm = ARMPROC.R[i & 0xF];
	u32 type = (i >> 5) & 3;
	int regShift = (i & 0x10) != 0;
	u32 amount = regShift ? (ARMPROC.R[(i >> 8) & 0xF] & 0xFF) : ((i >> 7) & 0x1F);

	if (!regShift) {
		if (type == 0) {
			if (!setCarry || amount == 0) {
				shift_op = rm << amount;
			} else {
				c = BIT_N(rm, 32 - amount);
				shift_op = rm << amount;
			}
		} else if (type == 1) {
			if (amount == 0) {
				shift_op = 0;
				if (setCarry)
					c = BIT31(rm);
			} else {
				if (setCarry)
					c = BIT_N(rm, amount - 1);
				shift_op = rm >> amount;
			}
		} else if (type == 2) {
			if (amount == 0) {
				shift_op = BIT31(rm) * 0xFFFFFFFFu;
				if (setCarry)
					c = BIT31(rm);
			} else {
				if (setCarry)
					c = BIT_N(rm, amount - 1);
				shift_op = (u32)((s32)rm >> amount);
			}
		} else {
			if (amount == 0) {
				shift_op = ((u32)ARMPROC.CPSR.bits.C << 31) | (rm >> 1);
				if (setCarry)
					c = BIT0(rm);
			} else {
				if (setCarry)
					c = BIT_N(rm, amount - 1);
				shift_op = ROR(rm, amount);
			}
		}
		return;
	}

	if (type == 0) {
		if (!setCarry) {
			shift_op = (amount >= 32) ? 0 : (rm << amount);
		} else if (amount == 0) {
			shift_op = rm;
		} else if (amount < 32) {
			c = BIT_N(rm, 32 - amount);
			shift_op = rm << amount;
		} else if (amount == 32) {
			shift_op = 0;
			c = BIT0(rm);
		} else {
			shift_op = 0;
			c = 0;
		}
	} else if (type == 1) {
		if (!setCarry) {
			shift_op = (amount >= 32) ? 0 : (rm >> amount);
		} else if (amount == 0) {
			shift_op = rm;
		} else if (amount < 32) {
			c = BIT_N(rm, amount - 1);
			shift_op = rm >> amount;
		} else if (amount == 32) {
			c = BIT31(rm);
			shift_op = 0;
		} else {
			c = 0;
			shift_op = 0;
		}
	} else if (type == 2) {
		if (!setCarry) {
			if (amount == 0)
				shift_op = rm;
			else if (amount < 32)
				shift_op = (u32)((s32)rm >> amount);
			else
				shift_op = BIT31(rm) * 0xFFFFFFFFu;
		} else if (amount == 0) {
			shift_op = rm;
		} else if (amount < 32) {
			c = BIT_N(rm, amount - 1);
			shift_op = (u32)((s32)rm >> amount);
		} else {
			c = BIT31(rm);
			shift_op = BIT31(rm) * 0xFFFFFFFFu;
		}
	} else {
		if (!setCarry) {
			if (amount == 0 || (amount & 0x1F) == 0)
				shift_op = rm;
			else
				shift_op = ROR(rm, amount & 0x1F);
		} else if (amount == 0) {
			shift_op = rm;
		} else {
			amount &= 0x1F;
			if (amount == 0) {
				shift_op = rm;
				c = BIT31(rm);
			} else {
				c = BIT_N(rm, amount - 1);
				shift_op = ROR(rm, amount);
			}
		}
	}
}

template<int PROCNUM>
static u32 hot_arm_interp_exec(u32 i)
{
	return arm_instructions_set[PROCNUM][INSTRUCTION_INDEX(i)](i);
}

template<int PROCNUM>
static u32 hot_arm_alu(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 op = (i >> 21) & 0xF;
		u32 rd = (i >> 12) & 0xF;
		int writesRd = !(op >= 0x8 && op <= 0xB);
		if (writesRd && rd == 15) {
			execute = hot_arm_interp_exec<PROCNUM>(i);
			return finish_hot<PROCNUM, 0>(execute);
		}

		int logicalS = (op == 0x0 || op == 0x1 || op == 0x8 || op == 0x9
			|| op == 0xC || op == 0xD || op == 0xE || op == 0xF);
		int setCarry = logicalS && (i & (1u << 20));
		if (op == 0x8 || op == 0x9)
			setCarry = 1;
		u32 shift_op, c;
		hot_arm_shift<PROCNUM>(i, setCarry, shift_op, c);
		u32 rn = ARMPROC.R[(i >> 16) & 0xF];
		int regShift = !(i & (1u << 25)) && (i & 0x10);
		u32 result = 0;

		switch (op) {
		case 0x0: result = rn & shift_op; break;
		case 0x1: result = rn ^ shift_op; break;
		case 0x2: result = rn - shift_op; break;
		case 0x3: result = shift_op - rn; break;
		case 0x4: result = rn + shift_op; break;
		case 0x5: result = rn + shift_op + ARMPROC.CPSR.bits.C; break;
		case 0x6: result = rn - shift_op - !ARMPROC.CPSR.bits.C; break;
		case 0x7: result = shift_op - rn + ARMPROC.CPSR.bits.C - 1; break;
		case 0x8: result = rn & shift_op; break;
		case 0x9: result = rn ^ shift_op; break;
		case 0xA: result = rn - shift_op; break;
		case 0xB: result = rn + shift_op; break;
		case 0xC: result = rn | shift_op; break;
		case 0xD: result = shift_op; break;
		case 0xE: result = rn & ~shift_op; break;
		default: result = ~shift_op; break;
		}

		if (writesRd)
			ARMPROC.R[rd] = result;

		if (op >= 0x8 && op <= 0xB) {
			ARMPROC.CPSR.bits.N = BIT31(result);
			ARMPROC.CPSR.bits.Z = (result == 0);
			if (op == 0x8 || op == 0x9)
				ARMPROC.CPSR.bits.C = c;
			else if (op == 0xA) {
				ARMPROC.CPSR.bits.C = !BorrowFrom(rn, shift_op);
				ARMPROC.CPSR.bits.V = OverflowFromSUB(result, rn, shift_op);
			} else {
				ARMPROC.CPSR.bits.C = CarryFrom(rn, shift_op);
				ARMPROC.CPSR.bits.V = OverflowFromADD(result, rn, shift_op);
			}
		} else if (i & (1u << 20)) {
			if (op == 0x5) {
				u32 v = rn;
				if (!ARMPROC.CPSR.bits.C) {
					ARMPROC.R[rd] = v + shift_op;
					ARMPROC.CPSR.bits.C = ARMPROC.R[rd] < v;
				} else {
					ARMPROC.R[rd] = v + shift_op + 1;
					ARMPROC.CPSR.bits.C = ARMPROC.R[rd] <= v;
				}
				result = ARMPROC.R[rd];
				ARMPROC.CPSR.bits.V = BIT31((v ^ shift_op ^ 0xFFFFFFFFu) & (v ^ result));
			} else if (op == 0x6) {
				u32 v = rn;
				if (!ARMPROC.CPSR.bits.C) {
					ARMPROC.R[rd] = v - shift_op - 1;
					ARMPROC.CPSR.bits.C = v > shift_op;
				} else {
					ARMPROC.R[rd] = v - shift_op;
					ARMPROC.CPSR.bits.C = v >= shift_op;
				}
				result = ARMPROC.R[rd];
				ARMPROC.CPSR.bits.V = BIT31((v ^ shift_op) & (v ^ result));
			} else if (op == 0x7) {
				u32 v = rn;
				if (!ARMPROC.CPSR.bits.C) {
					ARMPROC.R[rd] = shift_op - v - 1;
					ARMPROC.CPSR.bits.C = shift_op > v;
				} else {
					ARMPROC.R[rd] = shift_op - v;
					ARMPROC.CPSR.bits.C = shift_op >= v;
				}
				result = ARMPROC.R[rd];
				ARMPROC.CPSR.bits.V = BIT31((shift_op ^ v) & (shift_op ^ result));
			} else if (op == 0x2) {
				ARMPROC.CPSR.bits.C = !BorrowFrom(rn, shift_op);
				ARMPROC.CPSR.bits.V = OverflowFromSUB(result, rn, shift_op);
			} else if (op == 0x3) {
				ARMPROC.CPSR.bits.C = !BorrowFrom(shift_op, rn);
				ARMPROC.CPSR.bits.V = OverflowFromSUB(result, shift_op, rn);
			} else if (op == 0x4) {
				ARMPROC.CPSR.bits.C = CarryFrom(rn, shift_op);
				ARMPROC.CPSR.bits.V = OverflowFromADD(result, rn, shift_op);
			} else {
				ARMPROC.CPSR.bits.C = c;
			}
			ARMPROC.CPSR.bits.N = BIT31(result);
			ARMPROC.CPSR.bits.Z = (result == 0);
		}

		execute = regShift ? 2 : 1;
	}
	return finish_hot<PROCNUM, 0>(execute);
}

static int hot_arm_shift_is_ror_or_asr_reg(u32 opcode)
{
	if (opcode & (1u << 25))
		return 0;
	u32 type = (opcode >> 5) & 3;
	if (type == 3)
		return 1;
	return type == 2 && (opcode & 0x10);
}

static int hot_arm_alu_interprets(u32 opcode)
{
	if ((opcode & 0x0C000000) != 0)
		return 0;
	if (!(opcode & (1u << 25)) && (opcode & 0x90) == 0x90)
		return 0;
	if ((opcode & 0x0FBF0FFF) == 0x010F0000)
		return 0;
	if ((opcode & 0x0FB0FFF0) == 0x0120F000)
		return 0;
	if ((opcode & 0x0FB0F000) == 0x0320F000)
		return 0;

	u32 op = (opcode >> 21) & 0xF;
	u32 s = opcode & (1u << 20);
	int lslImm = !(opcode & (1u << 25)) && !(opcode & 0x10) && ((opcode >> 5) & 3) == 0;
	int slowShift = hot_arm_shift_is_ror_or_asr_reg(opcode);

	if (op >= 0x8 && op <= 0xB)
		return s ? 1 : 0;
	if (op == 0x5 || op == 0x6 || op == 0x7)
		return 1;
	if (op == 0xE && s)
		return 1;
	if (s && (op == 0x3) && lslImm)
		return 1;
	if (s && (op == 0x2 || op == 0x4) && ((opcode >> 12) & 0xF) == 15)
		return 1;
	if (slowShift)
		return 1;
	return 0;
}

template<int PROCNUM>
static u32 hot_arm_ldmia(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 c = 0;
		u32 rn = (i >> 16) & 0xF;
		u32 start = ARMPROC.R[rn];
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
			if (i & (1u << 21))
				start += 4;
		}
		if (i & (1u << 21)) {
			u32 bitList = (~((2u << rn) - 1)) & 0xFFFF;
			if (i & (1u << rn)) {
				if (i & bitList)
					ARMPROC.R[rn] = start;
			} else {
				ARMPROC.R[rn] = start;
			}
			execute = MMU_aluMemCycles<PROCNUM>((i & (1u << 15)) ? 4 : 2, c);
		} else {
			execute = MMU_aluMemCycles<PROCNUM>(2, c);
		}
	}
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static u32 hot_arm_stmia(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 c = 0;
		u32 rn = (i >> 16) & 0xF;
		u32 start = ARMPROC.R[rn];
		for (int b = 0; b < 16; b++) {
			if (i & (1u << b)) {
				_MMU_write32<PROCNUM>(start & 0xFFFFFFFC, ARMPROC.R[b]);
				c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(start);
				start += 4;
			}
		}
		if (i & (1u << 21))
			ARMPROC.R[rn] = start;
		execute = MMU_aluMemCycles<PROCNUM>(1, c);
	}
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static u32 hot_arm_ldmdb(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 c = 0;
		u32 rn = (i >> 16) & 0xF;
		u32 start = ARMPROC.R[rn];
		if (i & (1u << 15)) {
			start -= 4;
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
		for (int b = 14; b >= 0; b--) {
			if (i & (1u << b)) {
				start -= 4;
				ARMPROC.R[b] = _MMU_read32<PROCNUM>(start & 0xFFFFFFFC);
				c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_READ>(start);
			}
		}
		if (i & (1u << 21)) {
			u32 bitList = (~((2u << rn) - 1)) & 0xFFFF;
			if (i & (1u << rn)) {
				if (i & bitList)
					ARMPROC.R[rn] = start;
			} else {
				ARMPROC.R[rn] = start;
			}
		}
		execute = MMU_aluMemCycles<PROCNUM>(2, c);
	}
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static u32 hot_arm_stmdb(u32 i, u32 pc)
{
	hot_arm_begin<PROCNUM>(i, pc);
	u32 execute = 1;
	if (CONDITION(i) == 0xE || TEST_COND(CONDITION(i), CODE(i), ARMPROC.CPSR)) {
		u32 c = 0;
		u32 rn = (i >> 16) & 0xF;
		u32 start = ARMPROC.R[rn];
		for (int b = 0; b < 16; b++) {
			if (i & (1u << (15 - b))) {
				start -= 4;
				_MMU_write32<PROCNUM>(start & 0xFFFFFFFC, ARMPROC.R[15 - b]);
				c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(start);
			}
		}
		if (i & (1u << 21))
			ARMPROC.R[rn] = start;
		execute = MMU_aluMemCycles<PROCNUM>(1, c);
	}
	return finish_hot<PROCNUM, 0>(execute);
}

template<int PROCNUM>
static void hot_thumb_begin(u32 i, u32 pc)
{
	ARMPROC.instruction = i;
	ARMPROC.next_instruction = pc + 2;
	ARMPROC.R[15] = pc + 4;
}

template<int PROCNUM>
static u32 hot_thumb_bl10(u32 i, u32 pc)
{
	hot_thumb_begin<PROCNUM>(i, pc);
	ARMPROC.R[14] = ARMPROC.R[15] + ((((s32)i << 21) >> 21) << 12);
	return finish_hot<PROCNUM, 1>(1);
}

template<int PROCNUM>
static u32 hot_thumb_bl11(u32 i, u32 pc)
{
	hot_thumb_begin<PROCNUM>(i, pc);
	ARMPROC.R[15] = ARMPROC.R[14] + ((i & 0x7FF) << 1);
	ARMPROC.R[14] = ARMPROC.next_instruction | 1;
	ARMPROC.next_instruction = ARMPROC.R[15];
	return finish_hot<PROCNUM, 1>(4);
}

template<int PROCNUM>
static u32 hot_thumb_blx(u32 i, u32 pc)
{
	hot_thumb_begin<PROCNUM>(i, pc);
	ARMPROC.R[15] = (ARMPROC.R[14] + ((i & 0x7FF) << 1)) & 0xFFFFFFFC;
	ARMPROC.R[14] = ARMPROC.next_instruction | 1;
	ARMPROC.next_instruction = ARMPROC.R[15];
	ARMPROC.CPSR.bits.T = 0;
	return finish_hot<PROCNUM, 1>(3);
}

template<int PROCNUM>
static u32 hot_thumb_bx(u32 i, u32 pc)
{
	hot_thumb_begin<PROCNUM>(i, pc);
	u32 rm = ARMPROC.R[(i >> 3) & 0xF];
	ARMPROC.CPSR.bits.T = rm & 1;
	ARMPROC.R[15] = rm & (0xFFFFFFFC | ((rm & 1) << 1));
	ARMPROC.next_instruction = ARMPROC.R[15];
	return finish_hot<PROCNUM, 1>(3);
}

template<int PROCNUM>
static u32 hot_thumb_ldr_pcrel(u32 i, u32 pc)
{
	hot_thumb_begin<PROCNUM>(i, pc);
	u32 adr = (ARMPROC.R[15] & 0xFFFFFFFC) + ((i & 0xFF) << 2);
	ARMPROC.R[(i >> 8) & 7] = _MMU_read32<PROCNUM>(adr & 0xFFFFFFFC);
	return finish_hot<PROCNUM, 1>(MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_READ>(3, adr));
}

static u32 hot_arm_b_0(u32 i, u32 pc) { return hot_arm_b<0>(i, pc); }
static u32 hot_arm_b_1(u32 i, u32 pc) { return hot_arm_b<1>(i, pc); }
static u32 hot_arm_bl_0(u32 i, u32 pc) { return hot_arm_bl<0>(i, pc); }
static u32 hot_arm_bl_1(u32 i, u32 pc) { return hot_arm_bl<1>(i, pc); }
static u32 hot_arm_cmp_tst_0(u32 i, u32 pc) { return hot_arm_cmp_tst<0>(i, pc); }
static u32 hot_arm_cmp_tst_1(u32 i, u32 pc) { return hot_arm_cmp_tst<1>(i, pc); }
static u32 hot_arm_bx_0(u32 i, u32 pc) { return hot_arm_bx<0>(i, pc); }
static u32 hot_arm_bx_1(u32 i, u32 pc) { return hot_arm_bx<1>(i, pc); }
static u32 hot_arm_ldmia_0(u32 i, u32 pc) { return hot_arm_ldmia<0>(i, pc); }
static u32 hot_arm_ldmia_1(u32 i, u32 pc) { return hot_arm_ldmia<1>(i, pc); }
static u32 hot_arm_stmia_0(u32 i, u32 pc) { return hot_arm_stmia<0>(i, pc); }
static u32 hot_arm_stmia_1(u32 i, u32 pc) { return hot_arm_stmia<1>(i, pc); }
static u32 hot_arm_ldmdb_0(u32 i, u32 pc) { return hot_arm_ldmdb<0>(i, pc); }
static u32 hot_arm_ldmdb_1(u32 i, u32 pc) { return hot_arm_ldmdb<1>(i, pc); }
static u32 hot_arm_stmdb_0(u32 i, u32 pc) { return hot_arm_stmdb<0>(i, pc); }
static u32 hot_arm_stmdb_1(u32 i, u32 pc) { return hot_arm_stmdb<1>(i, pc); }
static u32 hot_arm_alu_0(u32 i, u32 pc) { return hot_arm_alu<0>(i, pc); }
static u32 hot_arm_alu_1(u32 i, u32 pc) { return hot_arm_alu<1>(i, pc); }
static u32 hot_thumb_bl10_0(u32 i, u32 pc) { return hot_thumb_bl10<0>(i, pc); }
static u32 hot_thumb_bl10_1(u32 i, u32 pc) { return hot_thumb_bl10<1>(i, pc); }
static u32 hot_thumb_bl11_0(u32 i, u32 pc) { return hot_thumb_bl11<0>(i, pc); }
static u32 hot_thumb_bl11_1(u32 i, u32 pc) { return hot_thumb_bl11<1>(i, pc); }
static u32 hot_thumb_blx_0(u32 i, u32 pc) { return hot_thumb_blx<0>(i, pc); }
static u32 hot_thumb_blx_1(u32 i, u32 pc) { return hot_thumb_blx<1>(i, pc); }
static u32 hot_thumb_bx_0(u32 i, u32 pc) { return hot_thumb_bx<0>(i, pc); }
static u32 hot_thumb_bx_1(u32 i, u32 pc) { return hot_thumb_bx<1>(i, pc); }
static u32 hot_thumb_ldr_pcrel_0(u32 i, u32 pc) { return hot_thumb_ldr_pcrel<0>(i, pc); }
static u32 hot_thumb_ldr_pcrel_1(u32 i, u32 pc) { return hot_thumb_ldr_pcrel<1>(i, pc); }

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
		if ((opcode & 0x0FFFFFF0) == 0x012FFF30)
			return proc ? hot_arm_cmp_tst_1 : hot_arm_cmp_tst_0;
		if ((opcode & 0x0F000010) == 0x0E000010)
			return proc ? hot_arm_cmp_tst_1 : hot_arm_cmp_tst_0;
		if ((opcode & 0x0FB00FF0) == 0x01000090 || (opcode & 0x0FB00FF0) == 0x01400090)
			return proc ? hot_arm_cmp_tst_1 : hot_arm_cmp_tst_0;
		if ((opcode & 0x0FBF0FFF) == 0x010F0000 || (opcode & 0x0FBF0FFF) == 0x014F0000)
			return proc ? hot_arm_cmp_tst_1 : hot_arm_cmp_tst_0;
		if ((opcode & 0x0FB0FFF0) == 0x0120F000 || (opcode & 0x0FB0FFF0) == 0x0160F000)
			return proc ? hot_arm_cmp_tst_1 : hot_arm_cmp_tst_0;
		if ((opcode & 0x0FB0F000) == 0x0320F000 || (opcode & 0x0FB0F000) == 0x0360F000)
			return proc ? hot_arm_cmp_tst_1 : hot_arm_cmp_tst_0;
		if ((opcode & 0x0FE000F0) == 0x00200090)
			return proc ? hot_arm_cmp_tst_1 : hot_arm_cmp_tst_0;
		if ((opcode & 0x0FF00000) == 0x03500000)
			return proc ? hot_arm_cmp<1, true> : hot_arm_cmp<0, true>;
		if ((opcode & 0x0FF00FF0) == 0x01500000)
			return proc ? hot_arm_cmp<1, false> : hot_arm_cmp<0, false>;
		if ((opcode & 0x0FF00000) == 0x03100000)
			return proc ? hot_arm_tst<1, true> : hot_arm_tst<0, true>;
		if ((opcode & 0x0FF00FF0) == 0x01100000)
			return proc ? hot_arm_tst<1, false> : hot_arm_tst<0, false>;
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
			&& !(opcode & (1u << 22)) && (opcode & (1u << 20))
			&& ((opcode >> 16) & 0xF) != 15 && (opcode & 0xFFFF))
			return proc ? hot_arm_ldmia_1 : hot_arm_ldmia_0;
		if ((opcode & 0x0E000000) == 0x08000000
			&& !(opcode & (1u << 24)) && (opcode & (1u << 23))
			&& !(opcode & (1u << 22))
			&& !(opcode & (1u << 20))
			&& ((opcode >> 16) & 0xF) != 15 && (opcode & 0xFFFF))
			return proc ? hot_arm_stmia_1 : hot_arm_stmia_0;
		if ((opcode & 0x0E000000) == 0x08000000
			&& (opcode & (1u << 24)) && !(opcode & (1u << 23))
			&& !(opcode & (1u << 22)) && (opcode & (1u << 20))
			&& ((opcode >> 16) & 0xF) != 15 && (opcode & 0xFFFF))
			return proc ? hot_arm_ldmdb_1 : hot_arm_ldmdb_0;
		if ((opcode & 0x0E000000) == 0x08000000
			&& (opcode & (1u << 24)) && !(opcode & (1u << 23))
			&& !(opcode & (1u << 22)) && !(opcode & (1u << 20))
			&& ((opcode >> 16) & 0xF) != 15 && (opcode & 0xFFFF))
			return proc ? hot_arm_stmdb_1 : hot_arm_stmdb_0;
		if (hot_arm_alu_interprets(opcode))
			return proc ? hot_arm_alu_1 : hot_arm_alu_0;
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
