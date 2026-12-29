#pragma once

#include "types.h"

void arm_jit_capture(u32 proc);
u32 arm_jit_charge_arm(u32 proc, u32 opcode, u32 pc);
u32 arm_jit_charge_thumb(u32 proc, u32 opcode, u32 pc);
u32 arm_jit_finish_cycles(u32 proc, u32 execute, u32 thumb);
u32 arm_jit_precharge(u32 proc, u32 opcode, u32 pc, u32 thumb);
u32 arm_jit_postfinish(u32 proc, u32 thumb);
u32 arm_jit_account(u32 proc, u32 opcode, u32 pc, u32 thumb);
bool arm_jit_cycles_need_live(u32 opcode, u32 thumb);
extern u32 arm_jit_saved_execute[2];
bool arm_jit_native_supported_arm(u32 opcode);
bool arm_jit_native_supported_thumb(u32 opcode);

// Chosen while compiling. The first works out the cost of a memory access, the second
// ends a block: it moves the PC on and returns the cycles for the whole instruction.
typedef u32 (*ArmJitChargeFn)(u32 adr, u32 alu);
typedef u32 (*ArmJitFinishFn)(u32 execute);
ArmJitChargeFn arm_jit_charge_fn(u32 proc, u32 bits, bool load);
ArmJitFinishFn arm_jit_finish_fn(u32 proc, u32 thumb, bool move_pc);
