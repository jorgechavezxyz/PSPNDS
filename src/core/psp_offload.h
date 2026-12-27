#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool psp_offload_ready(void);
bool psp_offload_using_me(void);
bool psp_offload_arm7_parallel(void);
bool psp_offload_enabled(void);
void psp_offload_set_enabled(int enable);
void psp_offload_set_arm7_parallel(int enable);

void psp_offload_arm7_start(int32_t arm7, int32_t target);
int32_t psp_offload_arm7_finish(void);
int32_t psp_offload_arm7_progress(void);
void psp_arm7_publish_progress(int32_t arm7);
int32_t psp_arm7_run_slice(int32_t arm7, int32_t target);

void psp_offload_call_start(void *(*fn)(void *), void *param);
void psp_offload_call_finish(void);

#ifdef __cplusplus
}
#endif
