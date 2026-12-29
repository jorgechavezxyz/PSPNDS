#include "jit_cycles.h"

#include "armcpu.h"
#include "MMU.h"
#include "MMU_timing.h"
#include "instructions.h"

u32 arm_jit_saved_execute[2];

static armcpu_t *cpu_of(u32 proc)
{
	return proc ? &NDS_ARM7 : &NDS_ARM9;
}

static u32 reg_live(u32 proc, u32 reg)
{
	return cpu_of(proc)->R[reg];
}

static u32 reg_pc(u32 proc, u32 reg, u32 pc, u32 thumb)
{
	if (reg != 15)
		return reg_live(proc, reg);
	return pc + (thumb ? 4 : 8);
}

static u32 popcount16(u32 v)
{
	u32 n = 0;
	for (int i = 0; i < 16; i++)
		if (v & (1u << i))
			n++;
	return n;
}

static bool arm_cond(u32 proc, u32 opcode)
{
	u32 cond = opcode >> 28;
	if (cond == 0xE)
		return true;
	return TEST_COND(cond, CODE(opcode), cpu_of(proc)->CPSR);
}

static u32 arm_shift_cycles(u32 opcode)
{
	if (opcode & (1u << 25))
		return 1;
	if (opcode & (1u << 4))
		return 2;
	return 1;
}

template<int PROCNUM>
static u32 arm_mem_cycles(u32 opcode, u32 pc)
{
	u32 rn = (opcode >> 16) & 0xF;
	u32 rd = (opcode >> 12) & 0xF;
	bool imm = (opcode & (1u << 25)) == 0;
	bool pre = opcode & (1u << 24);
	bool up = opcode & (1u << 23);
	bool byte = opcode & (1u << 22);
	bool writeback = opcode & (1u << 21);
	bool load = opcode & (1u << 20);
	u32 base = reg_pc(PROCNUM, rn, pc, 0);
	u32 offset;
	if (imm)
		offset = opcode & 0xFFF;
	else {
		u32 rm = opcode & 0xF;
		u32 amount = (opcode >> 7) & 0x1F;
		u32 type = (opcode >> 5) & 3;
		u32 rmval = reg_pc(PROCNUM, rm, pc, 0);
		if (type == 0)
			offset = amount ? (rmval << amount) : rmval;
		else if (type == 1)
			offset = amount ? (rmval >> amount) : 0;
		else if (type == 2)
			offset = amount ? (u32)((s32)rmval >> amount) : (u32)((s32)rmval >> 31);
		else
			offset = amount ? ((rmval >> amount) | (rmval << (32 - amount))) : rmval;
	}
	u32 adr = base;
	if (pre)
		adr = up ? base + offset : base - offset;
	else if (writeback)
		adr = base;
	u32 alu = load ? ((rd == 15) ? 5 : 3) : 2;
	if (byte) {
		if (load)
			return MMU_aluMemAccessCycles<PROCNUM, 8, MMU_AD_READ>(alu, adr);
		return MMU_aluMemAccessCycles<PROCNUM, 8, MMU_AD_WRITE>(alu, adr);
	}
	if (load)
		return MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_READ>(alu, adr);
	return MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(alu, adr);
}

template<int PROCNUM>
static u32 arm_block_cycles(u32 opcode, u32 pc)
{
	u32 rn = (opcode >> 16) & 0xF;
	u32 list = opcode & 0xFFFF;
	bool load = opcode & (1u << 20);
	bool up = opcode & (1u << 23);
	bool pre = opcode & (1u << 24);
	u32 start = reg_pc(PROCNUM, rn, pc, 0);
	u32 n = popcount16(list);
	if (!up)
		start -= n * 4;
	if (pre == up)
		start += 4;
	u32 c = 0;
	for (int b = 0; b < 16; b++) {
		if (list & (1u << b)) {
			if (load)
				c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_READ>(start);
			else
				c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(start);
			start += 4;
		}
	}
	return MMU_aluMemCycles<PROCNUM>(load ? 2 : 1, c);
}

static int arm_is_half_or_signed(u32 opcode)
{
	if (opcode & (1u << 25))
		return 0;
	if ((opcode & 0x90) != 0x90)
		return 0;
	return ((opcode >> 5) & 3) != 0;
}

template<int PROCNUM>
static u32 arm_half_cycles(u32 opcode, u32 pc)
{
	u32 rn = (opcode >> 16) & 0xF;
	u32 rd = (opcode >> 12) & 0xF;
	bool imm = opcode & (1u << 22);
	bool pre = opcode & (1u << 24);
	bool up = opcode & (1u << 23);
	bool writeback = opcode & (1u << 21);
	bool load = opcode & (1u << 20);
	u32 sh = (opcode >> 5) & 3;
	u32 base = reg_pc(PROCNUM, rn, pc, 0);
	u32 offset = imm ? (((opcode >> 4) & 0xF0) | (opcode & 0xF)) : reg_pc(PROCNUM, opcode & 0xF, pc, 0);
	u32 adr = base;
	if (pre)
		adr = up ? base + offset : base - offset;
	else if (writeback)
		adr = base;
	u32 alu = load ? ((rd == 15) ? 5 : 3) : 2;
	if (sh == 2) {
		if (load)
			return MMU_aluMemAccessCycles<PROCNUM, 8, MMU_AD_READ>(alu, adr);
		return MMU_aluMemAccessCycles<PROCNUM, 8, MMU_AD_WRITE>(alu, adr);
	}
	if (load)
		return MMU_aluMemAccessCycles<PROCNUM, 16, MMU_AD_READ>(alu, adr);
	return MMU_aluMemAccessCycles<PROCNUM, 16, MMU_AD_WRITE>(alu, adr);
}

template<int PROCNUM>
static u32 charge_arm(u32 opcode, u32 pc)
{
	if (!arm_cond(PROCNUM, opcode))
		return 1;

	u32 kind = (opcode >> 25) & 7;
	if (kind <= 1) {
		u32 op = (opcode >> 21) & 0xF;
		u32 rd = (opcode >> 12) & 0xF;
		if ((opcode & 0x0FE000F0) == 0x00000090) {
			u32 rs = (opcode >> 8) & 0xF;
			u32 v = reg_live(PROCNUM, rs);
			u32 c = 1;
			v >>= 8;
			if (v == 0 || v == 0xFFFFFF) return c + 1;
			v >>= 8;
			if (v == 0 || v == 0xFFFF) return c + 2;
			v >>= 8;
			if (v == 0 || v == 0xFF) return c + 3;
			return c + 4;
		}
		if (arm_is_half_or_signed(opcode))
			return arm_half_cycles<PROCNUM>(opcode, pc);
		if (op >= 0x8 && op <= 0xB && !(opcode & (1u << 20)))
			return 0xFFFFFFFFu;
		u32 cycles = arm_shift_cycles(opcode);
		if (rd == 15 && op < 0x8)
			cycles += 2;
		return cycles;
	}
	if (kind == 2 || kind == 3)
		return arm_mem_cycles<PROCNUM>(opcode, pc);
	if (kind == 4) {
		if (opcode & (1u << 22))
			return 0xFFFFFFFFu;
		return arm_block_cycles<PROCNUM>(opcode, pc);
	}
	if (kind == 5)
		return 3;
	return 0xFFFFFFFFu;
}

template<int PROCNUM>
static u32 charge_thumb(u32 opcode, u32 pc)
{
	u32 top = opcode >> 12;
	if (top <= 1) {
		if ((opcode & 0xF800) == 0x1800)
			return 1;
		return 1;
	}
	if (top == 2 || top == 3)
		return 1;
	if ((opcode & 0xFC00) == 0x4000) {
		u32 op = (opcode >> 6) & 0xF;
		if (op == 0x2 || op == 0x3 || op == 0x4 || op == 0x7)
			return 2;
		if (op == 0xD) {
			// MUL only takes low registers. Bit 6 belongs to the opcode.
			if (PROCNUM == 1)
				return 4;
			u32 v = reg_live(PROCNUM, (opcode >> 3) & 7);
			u32 c = 1;
			v >>= 8;
			if (v == 0 || v == 0xFFFFFF) return c + 1;
			v >>= 8;
			if (v == 0 || v == 0xFFFF) return c + 2;
			v >>= 8;
			if (v == 0 || v == 0xFF) return c + 3;
			return c + 4;
		}
		return 1;
	}
	if ((opcode & 0xFC00) == 0x4400) {
		u32 op = (opcode >> 8) & 3;
		if (op == 3)
			return 3;
		return 1;
	}
	if ((opcode & 0xF800) == 0x4800) {
		u32 adr = ((pc + 4) & ~2) + ((opcode & 0xFF) << 2);
		return MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_READ>(3, adr);
	}
	if ((opcode & 0xF000) == 0x5000) {
		u32 rb = (opcode >> 3) & 7;
		u32 ro = (opcode >> 6) & 7;
		u32 adr = reg_live(PROCNUM, rb) + reg_live(PROCNUM, ro);
		u32 kind = (opcode >> 9) & 7;
		if (kind == 0) return MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(2, adr);
		if (kind == 1) return MMU_aluMemAccessCycles<PROCNUM, 16, MMU_AD_WRITE>(2, adr);
		if (kind == 2) return MMU_aluMemAccessCycles<PROCNUM, 8, MMU_AD_WRITE>(2, adr);
		if (kind == 3) return MMU_aluMemAccessCycles<PROCNUM, 8, MMU_AD_READ>(3, adr);
		if (kind == 4) {
			u32 rot = (adr & 3) * 8;
			return MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_READ>(3, rot);
		}
		if (kind == 5) return MMU_aluMemAccessCycles<PROCNUM, 16, MMU_AD_READ>(3, adr);
		if (kind == 6) return MMU_aluMemAccessCycles<PROCNUM, 8, MMU_AD_READ>(3, adr);
		return MMU_aluMemAccessCycles<PROCNUM, 16, MMU_AD_READ>(3, adr);
	}
	if ((opcode & 0xE000) == 0x6000) {
		u32 rb = (opcode >> 3) & 7;
		u32 off = (opcode >> 6) & 0x1F;
		bool load = opcode & (1u << 11);
		bool byte = opcode & (1u << 12);
		u32 adr = reg_live(PROCNUM, rb) + (byte ? off : (off << 2));
		if (byte)
			return load ? MMU_aluMemAccessCycles<PROCNUM, 8, MMU_AD_READ>(3, adr)
				    : MMU_aluMemAccessCycles<PROCNUM, 8, MMU_AD_WRITE>(2, adr);
		if (load) {
			u32 rot = (adr & 3) * 8;
			return MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_READ>(3, rot);
		}
		return MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(2, adr);
	}
	if ((opcode & 0xF000) == 0x8000) {
		u32 rb = (opcode >> 3) & 7;
		u32 off = ((opcode >> 6) & 0x1F) << 1;
		u32 adr = reg_live(PROCNUM, rb) + off;
		if (opcode & (1u << 11))
			return MMU_aluMemAccessCycles<PROCNUM, 16, MMU_AD_READ>(3, adr);
		return MMU_aluMemAccessCycles<PROCNUM, 16, MMU_AD_WRITE>(2, adr);
	}
	if ((opcode & 0xF000) == 0x9000) {
		u32 adr = reg_live(PROCNUM, 13) + ((opcode & 0xFF) << 2);
		if (opcode & (1u << 11))
			return MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_READ>(3, adr);
		return MMU_aluMemAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(2, adr);
	}
	if ((opcode & 0xF000) == 0xA000)
		return 1;
	if ((opcode & 0xFF00) == 0xB000)
		return 1;
	if ((opcode & 0xF600) == 0xB400) {
		u32 c = 0;
		u32 adr = reg_live(PROCNUM, 13);
		bool load = opcode & (1u << 11);
		bool pcbit = opcode & (1u << 8);
		if (!load) {
			adr -= 4;
			if (pcbit) {
				c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(adr);
				adr -= 4;
			}
			for (int j = 0; j < 8; j++) {
				if (opcode & (1u << (7 - j))) {
					c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(adr);
					adr -= 4;
				}
			}
			return MMU_aluMemCycles<PROCNUM>(pcbit ? 4 : 3, c);
		}
		for (int j = 0; j < 8; j++) {
			if (opcode & (1u << j)) {
				c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_READ>(adr);
				adr += 4;
			}
		}
		if (pcbit) {
			c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_READ>(adr);
			return MMU_aluMemCycles<PROCNUM>(5, c);
		}
		return MMU_aluMemCycles<PROCNUM>(2, c);
	}
	if ((opcode & 0xF000) == 0xC000) {
		u32 rb = (opcode >> 8) & 7;
		u32 adr = reg_live(PROCNUM, rb);
		u32 c = 0;
		bool load = opcode & (1u << 11);
		for (int j = 0; j < 8; j++) {
			if (opcode & (1u << j)) {
				if (load)
					c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_READ>(adr);
				else
					c += MMU_memAccessCycles<PROCNUM, 32, MMU_AD_WRITE>(adr);
				adr += 4;
			}
		}
		return MMU_aluMemCycles<PROCNUM>(load ? 3 : 2, c);
	}
	if ((opcode & 0xF000) == 0xD000) {
		u32 cond = (opcode >> 8) & 0xF;
		if (cond == 0xF)
			return 0xFFFFFFFFu;
		if (!TEST_COND(cond, 0, cpu_of(PROCNUM)->CPSR))
			return 1;
		return 3;
	}
	if ((opcode & 0xF800) == 0xE000)
		return 1;
	if ((opcode & 0xF800) == 0xE800)
		return 3;
	if ((opcode & 0xF800) == 0xF000)
		return 1;
	if ((opcode & 0xF800) == 0xF800)
		return 3;
	return 0xFFFFFFFFu;
}

void arm_jit_capture(u32 proc)
{
	(void)proc;
}

u32 arm_jit_precharge(u32 proc, u32 opcode, u32 pc, u32 thumb)
{
	u32 execute = thumb ? arm_jit_charge_thumb(proc, opcode, pc) : arm_jit_charge_arm(proc, opcode, pc);
	arm_jit_saved_execute[proc] = execute;
	return execute;
}

u32 arm_jit_postfinish(u32 proc, u32 thumb)
{
	return arm_jit_finish_cycles(proc, arm_jit_saved_execute[proc], thumb);
}

bool arm_jit_cycles_need_live(u32 opcode, u32 thumb)
{
	if (thumb) {
		if ((opcode & 0xF000) == 0xD000)
			return true;
		if ((opcode & 0xF800) == 0x4800)
			return true;
		if ((opcode & 0xF000) == 0x5000 || (opcode & 0xE000) == 0x6000
			|| (opcode & 0xF000) == 0x8000 || (opcode & 0xF000) == 0x9000)
			return true;
		if ((opcode & 0xF600) == 0xB400 || (opcode & 0xF000) == 0xC000)
			return true;
		if ((opcode & 0xFC00) == 0x4000 && ((opcode >> 6) & 0xF) == 0xD)
			return true;
		return false;
	}

	if ((opcode >> 28) != 0xE)
		return true;
	u32 kind = (opcode >> 25) & 7;
	if (kind <= 1)
		return ((opcode & 0x0FE000F0) == 0x00000090) || arm_is_half_or_signed(opcode);
	if (kind == 5)
		return false;
	return true;
}

u32 arm_jit_charge_arm(u32 proc, u32 opcode, u32 pc)
{
	return proc ? charge_arm<1>(opcode, pc) : charge_arm<0>(opcode, pc);
}

u32 arm_jit_charge_thumb(u32 proc, u32 opcode, u32 pc)
{
	return proc ? charge_thumb<1>(opcode, pc) : charge_thumb<0>(opcode, pc);
}

u32 arm_jit_finish_cycles(u32 proc, u32 execute, u32 thumb)
{
	armcpu_t *cpu = proc ? &NDS_ARM7 : &NDS_ARM9;
	u32 next = cpu->next_instruction;
	u32 fetch;
	if (thumb) {
		next &= 0xFFFFFFFE;
		fetch = proc ? MMU_codeFetchCycles<1, 16>(next) : MMU_codeFetchCycles<0, 32>(next);
	} else {
		next &= 0xFFFFFFFC;
		fetch = proc ? MMU_codeFetchCycles<1, 32>(next) : MMU_codeFetchCycles<0, 32>(next);
	}
	return proc ? MMU_fetchExecuteCycles<1>(execute, fetch) : MMU_fetchExecuteCycles<0>(execute, fetch);
}

u32 arm_jit_account(u32 proc, u32 opcode, u32 pc, u32 thumb)
{
	arm_jit_precharge(proc, opcode, pc, thumb);
	return arm_jit_postfinish(proc, thumb);
}

bool arm_jit_native_supported_arm(u32 opcode)
{
	u32 kind = (opcode >> 25) & 7;
	if (kind <= 1) {
		if ((opcode & 0x0FE000F0) == 0x00000090)
			return true;
		if (!(opcode & (1u << 25)) && (opcode & 0x90) == 0x90)
			return ((opcode >> 5) & 3) != 0;
		if ((opcode & 0x0FBF0FFF) == 0x010F0000)
			return false;
		if ((opcode & 0x0FB0FFF0) == 0x0120F000)
			return false;
		if ((opcode & 0x0FB0F000) == 0x0320F000)
			return false;
		u32 op = (opcode >> 21) & 0xF;
		if (op >= 0x8 && op <= 0xB && !(opcode & (1u << 20)))
			return false;
		return true;
	}
	if (kind == 4) {
		bool up = opcode & (1u << 23);
		bool pre = opcode & (1u << 24);
		bool sbit = opcode & (1u << 22);
		return up && !pre && !sbit;
	}
	if (kind == 2 || kind == 3 || kind == 5)
		return true;
	return false;
}

bool arm_jit_native_supported_thumb(u32 opcode)
{
	if ((opcode & 0xFF00) == 0xDF00)
		return false;
	if ((opcode & 0xFF87) == 0x4700)
		return true;
	u32 top = opcode >> 12;
	if (top <= 0xC)
		return true;
	if ((opcode & 0xF000) == 0xD000)
		return ((opcode >> 8) & 0xF) != 0xF;
	if (top == 0xE || top == 0xF)
		return true;
	return false;
}

template<int PROCNUM, int SIZE, MMU_ACCESS_DIRECTION DIR>
static u32 charge_access(u32 adr, u32 alu)
{
	return MMU_aluMemAccessCycles<PROCNUM, SIZE, DIR>(alu, adr);
}

template<int PROCNUM, int THUMB, int MOVE_PC>
static u32 finish_block(u32 execute)
{
	armcpu_t &cpu = PROCNUM ? NDS_ARM7 : NDS_ARM9;
	const u32 next = cpu.next_instruction;
	if (MOVE_PC)
		cpu.instruct_adr = next;
	const u32 fetch = (THUMB && PROCNUM == 1) ? MMU_codeFetchCycles<PROCNUM, 16>(next)
		: MMU_codeFetchCycles<PROCNUM, 32>(THUMB ? next & 0xFFFFFFFE : next);
	return MMU_fetchExecuteCycles<PROCNUM>(execute, fetch);
}

ArmJitChargeFn arm_jit_charge_fn(u32 proc, u32 bits, bool load)
{
#define SIZES(P, D) (bits == 32 ? charge_access<P, 32, D> : bits == 16 ? charge_access<P, 16, D> : charge_access<P, 8, D>)
	if (proc)
		return load ? SIZES(1, MMU_AD_READ) : SIZES(1, MMU_AD_WRITE);
	return load ? SIZES(0, MMU_AD_READ) : SIZES(0, MMU_AD_WRITE);
#undef SIZES
}

ArmJitFinishFn arm_jit_finish_fn(u32 proc, u32 thumb, bool move_pc)
{
	static const ArmJitFinishFn table[2][2][2] = {
		{ { finish_block<0, 0, 0>, finish_block<0, 0, 1> }, { finish_block<0, 1, 0>, finish_block<0, 1, 1> } },
		{ { finish_block<1, 0, 0>, finish_block<1, 0, 1> }, { finish_block<1, 1, 0>, finish_block<1, 1, 1> } },
	};
	return table[proc][thumb][move_pc];
}
