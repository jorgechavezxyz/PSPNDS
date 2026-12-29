#include "idle_skip.h"

#include <string.h>

#include "MMU.h"
#include "NDSSystem.h"
#include "instructions.h"

// How it stays exact
//
// A loop pass is a pure function of the registers and the memory it reads. When
// two passes in a row start from the same registers, cost the same, and the words
// they read have not changed since, every following pass is identical. The CPU is
// then "parked": the other CPU runs ahead, and after each of its instructions the
// watched words are compared. When one changes, the old value is put back, the
// parked CPU catches up to the cycle of that instruction, and the new value is
// restored. Interrupts and hardware events only happen between timeslices.
//
// Not covered: the other CPU rewriting the code of the loop while it is parked.

extern "C" int pspnds_jit_slice_live(void);

namespace {

const int kMaxWatch = 4;
const int kMaxSteps = 24;
const int kMaxTries = 3;
const u32 kMaxLoopBytes = 64;

struct Watch {
	u32 *ptr;
	u32 value;
};

struct Loop {
	u32 head;
	u32 branch;
	u32 pc;          // where the CPU must be if nothing else ran it
	u32 regs[15];
	u32 cpsr;
	s32 cycles;      // cost of the pass so far
	s32 cost;        // cost of the last full pass, 0 when unknown
	int steps;
	int tries;
	int watches;
	bool in_call;    // inside a function the loop calls
	bool parked;
	Watch watch[kMaxWatch];
};

struct Backoff {
	u32 pc;
	u16 wait;
	u16 next;
};

Loop s_loop[2];
Backoff s_backoff[2][64];
bool s_enabled = true;

inline armcpu_t &cpu_of(int p) { return p ? NDS_ARM7 : NDS_ARM9; }

inline Backoff &backoff_of(int p, u32 pc)
{
	Backoff &b = s_backoff[p][(pc >> 1) & 63];
	if (b.pc != pc) {
		b.pc = pc;
		b.wait = 0;
		b.next = 16;
	}
	return b;
}

inline bool flagged(int p) { return cpu_of(p).freeze & CPU_FREEZE_IDLE_LOOP; }

inline bool can_run(int p)
{
	return !(cpu_of(p).freeze & (p ? (CPU_FREEZE_WAIT_IRQ | CPU_FREEZE_OVERCLOCK_HACK) : CPU_FREEZE_WAIT_IRQ));
}

inline s32 exec(int p)
{
	return p ? (s32)(armcpu_exec<ARMCPU_ARM7, true>() << 1) : (s32)armcpu_exec<ARMCPU_ARM9, true>();
}

void drop(int p, bool reject)
{
	cpu_of(p).freeze &= ~CPU_FREEZE_IDLE_LOOP;
	if (!reject)
		return;
	idle_skip_stats.rejects++;
	Backoff &b = backoff_of(p, s_loop[p].branch);
	b.wait = b.next;
	if (b.next < 2048)
		b.next <<= 1;
}

void begin_pass(int p)
{
	Loop &l = s_loop[p];
	armcpu_t &cpu = cpu_of(p);
	memcpy(l.regs, cpu.R, sizeof(l.regs));
	l.cpsr = cpu.CPSR.val;
	l.cycles = 0;
	l.steps = 0;
	l.watches = 0;
	l.in_call = false;
	l.parked = false;
}

// Finds the storage behind a load. The ARM9 tightly coupled memories are private
// and out of reach of DMA, so they need no watch. Anything with read side effects is refused.
bool add_watch(int p, u32 adr)
{
	u32 *ptr;
	if (p == ARMCPU_ARM9 && (adr & ~0x3FFFu) == MMU.DTCMRegion)
		return true;
	if (p == ARMCPU_ARM9 && adr < 0x02000000)
		return true;
	if ((adr >> 24) == 2)
		ptr = (u32 *)(MMU.MAIN_MEM + (adr & _MMU_MAIN_MEM_MASK32));
	else if (p == ARMCPU_ARM7 && (adr >> 23) == (0x03800000 >> 23))
		ptr = (u32 *)(MMU.ARM7_ERAM + (adr & 0xFFFC));
	else if (((adr & ~3u) == 0x04000004 && !nds.ensataEmulation) || (adr & ~3u) == 0x040001A4)
		ptr = (u32 *)((p ? MMU.ARM7_REG : MMU.ARM9_REG) + (adr & 0xFFC)); // DISPSTAT, VCOUNT, card status
	else
		return false;

	Loop &l = s_loop[p];
	for (int i = 0; i < l.watches; i++)
		if (l.watch[i].ptr == ptr)
			return l.watch[i].value == *ptr;
	if (l.watches == kMaxWatch)
		return false;
	l.watch[l.watches].ptr = ptr;
	l.watch[l.watches].value = *ptr;
	l.watches++;
	return true;
}

// True if the next instruction cannot be seen from outside the CPU.
bool harmless_arm(int p, u32 op, u32 pc)
{
	const armcpu_t &cpu = cpu_of(p);
	const u32 cond = op >> 28;
	if (cond == 0xF)
		return false;
	if (cond != 0xE && !TEST_COND(cond, CODE(op), cpu.CPSR))
		return true;
	if ((op & 0x0E000000) == 0x0A000000) {
		if (op & (1u << 24))
			s_loop[p].in_call = true;
		return true;
	}
	if ((op & 0x0FFFFFFF) == 0x012FFF1E) // BX LR
		return s_loop[p].in_call;

	const u32 rd = (op >> 12) & 0xF;
	const u32 rn = (op >> 16) & 0xF;
	const u32 base = rn == 15 ? pc + 8 : cpu.R[rn];
	const bool up = op & (1u << 23);

	if ((op & 0x0E000090) == 0x00000090) {
		// LDRH with a plain offset. The multiplies and swaps share this space.
		if ((op & 0x01300060) != 0x01100020 || rd == 15)
			return false;
		const u32 off = (op & (1u << 22)) ? (((op >> 4) & 0xF0) | (op & 0xF)) : cpu.R[op & 0xF];
		return add_watch(p, (up ? base + off : base - off));
	}
	if ((op & 0x0C000000) == 0x00000000) {
		const u32 alu = (op >> 21) & 0xF;
		const bool compare = alu >= 8 && alu <= 11;
		if (compare)
			return (op & (1u << 20)) && rd != 15;
		return rd != 15;
	}
	if ((op & 0x0D300000) == 0x05100000) {
		if (rd == 15)
			return false;
		u32 off = op & 0xFFF;
		if (op & (1u << 25)) {
			if (op & 0x70) // register offsets with LSL only
				return false;
			off = cpu.R[op & 0xF] << ((op >> 7) & 0x1F);
		}
		return add_watch(p, up ? base + off : base - off);
	}
	return false;
}

bool harmless_thumb(int p, u32 op, u32 pc)
{
	const armcpu_t &cpu = cpu_of(p);
	const u32 rb = cpu.R[(op >> 3) & 7];
	const u32 imm5 = (op >> 6) & 0x1F;

	if (op < 0x4400)
		return true;
	if (op == 0x4770) // BX LR
		return s_loop[p].in_call;
	if (op < 0x4700) // high-register ADD, CMP, MOV
		return ((op >> 8) & 3) == 1 || (((op >> 4) & 8) | (op & 7)) != 15;
	switch (op >> 11) {
	case 0x09: return add_watch(p, ((pc + 4) & ~3u) + ((op & 0xFF) << 2));
	case 0x0B: { // LDR, LDRH, LDRB with a register offset
		const u32 kind = (op >> 9) & 3;
		return kind != 3 && add_watch(p, rb + cpu.R[(op >> 6) & 7]);
	}
	case 0x0D: return add_watch(p, rb + (imm5 << 2));
	case 0x0F: return add_watch(p, rb + imm5);
	case 0x11: return add_watch(p, rb + (imm5 << 1));
	case 0x13: return add_watch(p, cpu.R[13] + ((op & 0xFF) << 2));
	case 0x14: case 0x15: return true;
	case 0x1A: case 0x1B: return ((op >> 8) & 0xF) < 0xE;
	case 0x1C: return true;
	case 0x1D: case 0x1E: case 0x1F: // BL and BLX, in two halves
		s_loop[p].in_call = true;
		return true;
	}
	return false;
}

// Checks the next instruction of a flagged CPU. Clears the flag and returns
// false, without running anything, when the loop is not a plain poll.
bool check_step(int p)
{
	Loop &l = s_loop[p];
	const armcpu_t &cpu = cpu_of(p);
	const u32 pc = cpu.instruct_adr;
	if (pc != l.pc) { // an interrupt took over
		drop(p, false);
		return false;
	}
	bool ok;
	if (cpu.CPSR.bits.T)
		ok = harmless_thumb(p, p ? _MMU_read16<1, MMU_AT_CODE>(pc) : _MMU_read16<0, MMU_AT_CODE>(pc), pc);
	else
		ok = harmless_arm(p, p ? _MMU_read32<1, MMU_AT_CODE>(pc) : _MMU_read32<0, MMU_AT_CODE>(pc), pc);
	if (!ok || ++l.steps > kMaxSteps) {
		drop(p, true);
		return false;
	}
	return true;
}

// Runs one checked instruction and closes the pass when it is back at the head.
s32 checked_exec(int p)
{
	Loop &l = s_loop[p];
	armcpu_t &cpu = cpu_of(p);
	const u32 before = cpu.instruct_adr;
	const s32 c = exec(p);
	l.cycles += c;
	l.pc = cpu.instruct_adr;
	if (l.pc != l.head) {
		if (l.pc >= l.head && l.pc <= l.branch) {
			// A call that has only run its first half is still inside the loop.
			if (l.pc != before + 2)
				l.in_call = false;
		} else if (!l.in_call)
			drop(p, false); // the loop ended
		return c;
	}

	const bool same = cpu.CPSR.val == l.cpsr && !memcmp(l.regs, cpu.R, sizeof(l.regs));
	if (same && l.cost == l.cycles) {
		l.parked = true;
		l.cycles = 0;
		l.steps = 0;
		l.tries = 0;
		backoff_of(p, l.branch).next = 16;
		return c;
	}
	l.cost = same ? l.cycles : 0;
	begin_pass(p);
	if (++l.tries > kMaxTries)
		drop(p, true);
	return c;
}

inline int changed(const Loop &l)
{
	for (int i = 0; i < l.watches; i++)
		if (*l.watch[i].ptr != l.watch[i].value)
			return i;
	return -1;
}

// Still at the head, and the next pass would read what the last one did.
bool is_parked(int p)
{
	Loop &l = s_loop[p];
	if (!flagged(p) || !l.parked)
		return false;
	if (cpu_of(p).instruct_adr != l.pc) {
		drop(p, false);
		return false;
	}
	if (changed(l) < 0)
		return true;
	begin_pass(p);
	return false;
}

// Moves a parked CPU over every whole pass that ends by limit.
void skip_passes(int p, s32 &t, s32 limit)
{
	Loop &l = s_loop[p];
	if (limit - t < l.cost)
		return;
	const s32 n = (limit - t) / l.cost * l.cost;
	t += n;
	idle_skip_stats.cycles[p] += n;
	idle_skip_stats.parks++;
}

// Starts the pass after a skip. The watch list is rebuilt as it runs.
void leave_park(int p)
{
	begin_pass(p);
}

} // namespace

IdleSkipStats idle_skip_stats;

void idle_skip_set_enabled(bool enable) { s_enabled = enable; }
bool idle_skip_enabled() { return s_enabled; }

void idle_skip_reset()
{
	memset(s_loop, 0, sizeof(s_loop));
	memset(s_backoff, 0, sizeof(s_backoff));
	memset(&idle_skip_stats, 0, sizeof(idle_skip_stats));
	NDS_ARM9.freeze &= ~CPU_FREEZE_IDLE_LOOP;
	NDS_ARM7.freeze &= ~CPU_FREEZE_IDLE_LOOP;
}

bool idle_skip_is_candidate(u32 pc, u32 op, bool thumb)
{
	s32 off;
	if (thumb) {
		if ((op & 0xF000) == 0xD000 && ((op >> 8) & 0xF) < 0xE)
			off = ((s32)(s8)(op & 0xFF)) * 2 + 4;
		else if ((op & 0xF800) == 0xE000)
			off = (((s32)(op << 21)) >> 20) + 4;
		else
			return false;
	} else {
		if ((op & 0x0F000000) != 0x0A000000 || (op >> 28) == 0xF)
			return false;
		off = (((s32)(op << 8)) >> 6) + 8;
	}
	return off <= 0 && (u32)-off <= kMaxLoopBytes;
}

void *idle_skip_entry(u32 proc, u32 branch_pc)
{
	return &s_backoff[proc][(branch_pc >> 1) & 63];
}

extern "C" void idle_skip_enter_c(u32 proc, u32 branch_pc) { idle_skip_enter(proc, branch_pc); }

void idle_skip_enter(u32 proc, u32 branch_pc)
{
	armcpu_t &cpu = cpu_of(proc);
	if (cpu.freeze & CPU_FREEZE_IDLE_LOOP)
		return;
	Backoff &b = backoff_of(proc, branch_pc);
	if (b.wait) {
		b.wait--;
		return;
	}
	Loop &l = s_loop[proc];
	// Coming back to the loop seen last: one matching pass is enough again.
	if (l.head != cpu.instruct_adr || l.branch != branch_pc)
		l.cost = 0;
	l.head = l.pc = cpu.instruct_adr;
	l.branch = branch_pc;
	l.tries = 0;
	begin_pass(proc);
	cpu.freeze |= CPU_FREEZE_IDLE_LOOP;
}

bool idle_skip_run(u64 timer_base, s32 s32next, s32 &arm9, s32 &arm7)
{
	s32 t[2] = { arm9, arm7 };
	bool more = true;

	for (;;) {
		if (nds.freezeBus || !pspnds_jit_slice_live())
			break;
		if (!can_run(0) && flagged(0))
			drop(0, false);
		if (!can_run(1) && flagged(1))
			drop(1, false);
		if (!flagged(0) && !flagged(1))
			break;

		// Instructions run in order of start time, and ARM9 goes first on a tie.
		int p;
		if (!can_run(1))
			p = 0;
		else if (!can_run(0))
			p = 1;
		else
			p = t[0] <= t[1] ? 0 : 1;
		if (t[p] >= s32next) {
			more = false;
			break;
		}
		const int q = p ^ 1;

		if (is_parked(p)) {
			if (!can_run(q) || t[q] >= s32next || is_parked(q)) {
				// Nothing can end this loop before the next hardware event.
				skip_passes(p, t[p], s32next);
				leave_park(p);
				if (t[p] >= s32next)
					continue;
				if (can_run(q) && t[q] < s32next) {
					skip_passes(q, t[q], s32next);
					leave_park(q);
				}
				// Finish the partial passes. They write nothing, so the order
				// between the two CPUs does not matter.
				for (int k = 0; k < 2; k++)
					while (flagged(k) && can_run(k) && t[k] < s32next && check_step(k))
						t[k] += checked_exec(k);
				continue;
			}

			Loop &l = s_loop[p];
			s32 start;
			int hit;
			for (;;) {
				start = t[q];
				nds_timer = timer_base + start;
				if (flagged(q)) {
					if (!check_step(q))
						goto again;
					t[q] += checked_exec(q);
				} else
					t[q] += exec(q);
				hit = changed(l);
				if (hit >= 0 || !pspnds_jit_slice_live() || nds.freezeBus)
					break;
				if (!can_run(q) || t[q] >= s32next || (flagged(q) && s_loop[q].parked))
					goto again;
			}

			{
				// Catch up to the instruction that started at `start`. ARM9 also
				// runs the one that ties with it.
				u32 fresh[kMaxWatch];
				for (int i = 0; i < l.watches; i++) {
					fresh[i] = *l.watch[i].ptr;
					*l.watch[i].ptr = l.watch[i].value;
				}
				Watch saved[kMaxWatch];
				const int n = l.watches;
				memcpy(saved, l.watch, sizeof(saved));
				skip_passes(p, t[p], start);
				leave_park(p);
				while (p ? t[p] < start : t[p] <= start) {
					if (flagged(p) && check_step(p))
						t[p] += checked_exec(p);
					else
						t[p] += exec(p);
				}
				for (int i = 0; i < n; i++)
					*saved[i].ptr = fresh[i];
				if (hit >= 0 && flagged(p)) {
					// Values read earlier in this pass may be stale now.
					drop(p, false);
				}
				if (!pspnds_jit_slice_live()) {
					// The scheduler still runs a tied ARM7 instruction.
					if (p == 1 && t[1] == start && !nds.freezeBus)
						t[1] += exec(1);
					break;
				}
			}
			continue;
		}

		nds_timer = timer_base + t[p];
		if (flagged(p)) {
			if (!check_step(p))
				continue;
			t[p] += checked_exec(p);
		} else {
			const s32 start = t[p];
			t[p] += exec(p);
			if (p == 0 && !pspnds_jit_slice_live()) {
				if (t[1] == start && can_run(1) && !nds.freezeBus)
					t[1] += exec(1);
				break;
			}
		}
again:
		;
	}

	arm9 = t[0];
	arm7 = t[1];
	return more;
}
