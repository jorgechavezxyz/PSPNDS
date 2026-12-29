#pragma once

// Xiro's MIPS dynarec lives in third_party/desmume-psp-xiro and targets the
// 2015 DeSmuME CPU loop. Current DeSmuME changed ARM dispatch, MMU timing,
// and interpreter entry points, so PSPNDS keeps the interpreter as the
// accuracy backend and only enables the dynarec after a compatibility pass.
// Until that port is complete, requesting JIT falls back to the interpreter.

bool mips_jit_available();
// Takes effect at the next arm_jit_reset(). Sizes above 1 are experimental.
void mips_jit_set_block_size(int ops);
bool mips_jit_init();
void mips_jit_shutdown();
const char *mips_jit_status();
