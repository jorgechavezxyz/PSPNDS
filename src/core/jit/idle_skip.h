#pragma once

#include "types.h"
#include "armcpu.h"

// Skips loops that only poll memory. Set in armcpu_t::freeze while a CPU sits in
// a loop that is being checked or skipped, so the scheduler can hand it over.
#define CPU_FREEZE_IDLE_LOOP 0x100

struct IdleSkipStats {
	u32 parks;       // times a loop was skipped
	u32 rejects;     // loops that turned out to do real work
	u64 cycles[2];   // skipped time, in ARM9 cycles, for ARM9 and ARM7
};

extern IdleSkipStats idle_skip_stats;

void idle_skip_set_enabled(bool enable);
bool idle_skip_enabled();
void idle_skip_reset();

// Returns true when the branch at pc closes a loop short enough to check.
bool idle_skip_is_candidate(u32 pc, u32 opcode, bool thumb);
// Called with the CPU at the loop head, right after its backward branch.
void idle_skip_enter(u32 proc, u32 branch_pc);
// Its table entry for a branch, for arm_jit_idle().
void *idle_skip_entry(u32 proc, u32 branch_pc);
// Runs both CPUs in the exact interpreter order until no loop is being watched
// or the timeslice ends. Times are the scheduler's arm9/arm7 values. Returns false
// when every running CPU has reached the end of the slice.
bool idle_skip_run(u64 timer_base, s32 s32next, s32 &arm9, s32 &arm7);
