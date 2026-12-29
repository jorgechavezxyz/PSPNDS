#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void op_hist_set_enabled(int enabled);
int op_hist_enabled(void);
void op_hist_arm_record(int proc, uint32_t opcode);
void op_hist_thumb_record(int proc, uint32_t opcode);
extern int op_hist_on;

// Called once per interpreted instruction, so the disabled case stays inline.
static inline void op_hist_arm(int proc, uint32_t opcode)
{
	if (__builtin_expect(op_hist_on, 0))
		op_hist_arm_record(proc, opcode);
}

static inline void op_hist_thumb(int proc, uint32_t opcode)
{
	if (__builtin_expect(op_hist_on, 0))
		op_hist_thumb_record(proc, opcode);
}
void op_hist_dump(const char *path);

#ifdef __cplusplus
}
#endif
