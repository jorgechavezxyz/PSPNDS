#pragma once

#include <stdint.h>

enum {
	ME_JOB_NONE = 0,
	ME_JOB_ARM7 = 1,
	ME_JOB_RASTER = 2,
	ME_JOB_CALL = 3
};

bool me_worker_init();
void me_worker_shutdown();
bool me_worker_ready();
bool me_worker_using_me();
const char *me_worker_backend_name();

void me_worker_audio_poll();

// ARM7 slice. target/arm7 use the same doubled ARM7 cycle units as NDS_exec.
void me_worker_arm7_start(int32_t arm7, int32_t target);
int32_t me_worker_arm7_finish();

void me_worker_raster_start(void *(*fn)(void *), void *param);
void me_worker_raster_finish();

void me_worker_call_start(void *(*fn)(void *), void *param);
void me_worker_call_finish();
unsigned me_worker_ping_us(int rounds);
int me_worker_timed_out();
