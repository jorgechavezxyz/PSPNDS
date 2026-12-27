#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void op_hist_set_enabled(int enabled);
int op_hist_enabled(void);
void op_hist_arm(int proc, uint32_t opcode);
void op_hist_thumb(int proc, uint32_t opcode);
void op_hist_dump(const char *path);

#ifdef __cplusplus
}
#endif
