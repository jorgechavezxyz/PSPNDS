#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Crash breadcrumbs for the hardware benchmark. Every mark appends to a log and
// syncs the Memory Stick, so they stay off unless the benchmark enables them.
void pspnds_hw_mark_enable(int enable);
int pspnds_hw_mark_enabled(void);
void pspnds_hw_mark(const char *step);

#ifdef __cplusplus
}
#endif
