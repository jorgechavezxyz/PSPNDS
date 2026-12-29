#pragma once

#include "types.h"

// Called with the opcode and its address, which the emitted stub holds as constants.
typedef u32 (*ArmJitHotOp)(u32 i, u32 pc);

ArmJitHotOp arm_jit_hot_op(int proc, int thumb, u32 opcode);
