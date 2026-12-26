#pragma once

#include "types.h"

typedef u32 (*ArmJitHotOp)();

ArmJitHotOp arm_jit_hot_op(int proc, int thumb, u32 opcode);
