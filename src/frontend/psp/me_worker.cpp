#include "me_worker.h"
#include "psp_offload.h"

#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if defined(PSPNDS_USE_ME)
#include <me-core-mapper/me-core.h>
#endif

// Shared Media Engine / worker runtime. Hardware uses me-core. PPSSPP cannot
// load me-core, so a main-CPU thread is the fallback for the same jobs.
// ME and the main CPU do not share caches, so handshake fields are accessed
// through the uncached alias.

static volatile uint32_t s_jobCmd __attribute__((aligned(64))) = 0;
static volatile uint32_t s_jobDone __attribute__((aligned(64))) = 1;
static volatile int32_t s_arm7Cycles __attribute__((aligned(64))) = 0;
static volatile int32_t s_arm7Target __attribute__((aligned(64))) = 0;
static void *(*s_callFn)(void *) __attribute__((aligned(64))) = 0;
static void *s_callParam = 0;

static volatile int s_running = 0;
static int s_thread = -1;
static int s_jobSema = -1;
static int s_doneSema = -1;
static bool s_ready = false;
static bool s_usingMe = false;
static const char *s_backend = "none";
static volatile int s_jobTimedOut = 0;
// Set once a job never came back. The Media Engine may still be running it, so
// nothing else is handed over and later jobs run on the main CPU.
static bool s_meHung = false;

static volatile uint32_t *uncached_u32(volatile uint32_t *p)
{
	return (volatile uint32_t *)(((uintptr_t)p) | 0x40000000u);
}

static volatile int32_t *uncached_i32(volatile int32_t *p)
{
	return (volatile int32_t *)(((uintptr_t)p) | 0x40000000u);
}

static uint32_t load_cmd(bool uncached)
{
	return uncached ? *uncached_u32(&s_jobCmd) : s_jobCmd;
}

static uint32_t load_done(bool uncached)
{
	return uncached ? *uncached_u32(&s_jobDone) : s_jobDone;
}

static void store_cmd(uint32_t value, bool uncached)
{
	if (uncached)
		*uncached_u32(&s_jobCmd) = value;
	else
		s_jobCmd = value;
}

static void store_done(uint32_t value, bool uncached)
{
	if (uncached)
		*uncached_u32(&s_jobDone) = value;
	else
		s_jobDone = value;
}

static int32_t load_arm7_cycles(bool uncached)
{
	return uncached ? *uncached_i32(&s_arm7Cycles) : s_arm7Cycles;
}

static int32_t load_arm7_target(bool uncached)
{
	return uncached ? *uncached_i32(&s_arm7Target) : s_arm7Target;
}

static void store_arm7_cycles(int32_t value, bool uncached)
{
	if (uncached)
		*uncached_i32(&s_arm7Cycles) = value;
	else
		s_arm7Cycles = value;
}

static void store_arm7_target(int32_t value, bool uncached)
{
	if (uncached)
		*uncached_i32(&s_arm7Target) = value;
	else
		s_arm7Target = value;
}

static void run_arm7_slice(bool uncached)
{
	store_arm7_cycles(psp_arm7_run_slice(load_arm7_cycles(uncached), load_arm7_target(uncached)), uncached);
}

static void run_job(bool uncached)
{
	const uint32_t cmd = load_cmd(uncached);
	if (cmd == ME_JOB_ARM7) {
		run_arm7_slice(uncached);
	} else if (cmd == ME_JOB_RASTER || cmd == ME_JOB_CALL) {
		void *(*fn)(void *) = s_callFn;
		void *param = s_callParam;
		if (fn)
			fn(param);
	}
	store_cmd(ME_JOB_NONE, uncached);
#if defined(PSPNDS_USE_ME)
	// The main CPU reads the results as soon as it sees done, so they have to
	// be in RAM first.
	if (uncached)
		meLibDcacheWritebackInvalidateAll();
#endif
	store_done(1, uncached);
}

static void worker_loop()
{
	while (s_running) {
		sceKernelWaitSema(s_jobSema, 1, 0);
		if (!s_running)
			break;
		if (load_cmd(false) != ME_JOB_NONE && load_done(false) == 0)
			run_job(false);
		sceKernelSignalSema(s_doneSema, 1);
	}
}

static int worker_thread(SceSize, void *)
{
	worker_loop();
	return 0;
}

#if defined(PSPNDS_USE_ME)
static volatile uint32_t s_meReady __attribute__((aligned(64))) = 0;
static volatile uint32_t s_meStop __attribute__((aligned(64))) = 0;

void meLibOnProcess(void)
{
	*uncached_u32(&s_meReady) = 1;
	while (*uncached_u32(&s_meStop) == 0) {
		if (*uncached_u32(&s_jobCmd) != ME_JOB_NONE && *uncached_u32(&s_jobDone) == 0) {
			meLibDcacheInvalidateRange((u32)&s_callFn, 64);
			meLibDcacheWritebackInvalidateAll();
			meLibIcacheInvalidateAll();
			run_job(true);
		}
	}
	*uncached_u32(&s_meReady) = 2;
}

static bool try_start_me()
{
	*uncached_u32(&s_meReady) = 0;
	*uncached_u32(&s_meStop) = 0;
	if (meLibDefaultInit() < 0)
		return false;
	for (int i = 0; i < 200 && *uncached_u32(&s_meReady) == 0; i++)
		sceKernelDelayThread(1000);
	return *uncached_u32(&s_meReady) == 1;
}
#endif

static void submit_job(uint32_t cmd)
{
	if (s_meHung) {
		// run_job() would touch the handshake the hung job still owns.
		if (cmd == ME_JOB_ARM7)
			run_arm7_slice(true);
		else if (s_callFn)
			s_callFn(s_callParam);
		return;
	}
	store_done(0, s_usingMe);
	store_cmd(cmd, s_usingMe);
	if (!s_usingMe)
		sceKernelSignalSema(s_jobSema, 1);
}

static void wait_job()
{
	if (s_meHung)
		return;
	if (s_usingMe) {
		const unsigned t0 = sceKernelGetSystemTimeLow();
		while (load_done(true) == 0) {
			if (sceKernelGetSystemTimeLow() - t0 > 2000000) {
				s_jobTimedOut = 1;
				s_meHung = true;
				s_backend = "main CPU (Media Engine hung)";
				break;
			}
		}
		sceKernelDcacheWritebackInvalidateAll();
		return;
	}
	sceKernelWaitSema(s_doneSema, 1, 0);
}

bool me_worker_init()
{
	if (s_ready)
		return true;

	s_running = 1;
	store_cmd(ME_JOB_NONE, false);
	store_done(1, false);
	s_usingMe = false;
	s_jobTimedOut = 0;

#if defined(PSPNDS_USE_ME)
	SceUID host = sceIoDopen("host0:/");
	bool ppsspp = host >= 0;
	if (ppsspp)
		sceIoDclose(host);
	if (!ppsspp && try_start_me()) {
		s_usingMe = true;
		s_ready = true;
		s_backend = "MediaEngine";
		store_cmd(ME_JOB_NONE, true);
		store_done(1, true);
		printf("PSPNDS: worker on Media Engine\n");
		return true;
	}
	printf("PSPNDS: Media Engine unavailable, using worker thread\n");
#endif

	s_jobSema = sceKernelCreateSema("pspnds_job", 0, 0, 1, 0);
	s_doneSema = sceKernelCreateSema("pspnds_done", 0, 0, 1, 0);
	if (s_jobSema < 0 || s_doneSema < 0) {
		s_running = 0;
		s_backend = "none";
		return false;
	}

	s_thread = sceKernelCreateThread("pspnds_worker", worker_thread, 0x12, 0x10000,
		PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, 0);
	if (s_thread < 0) {
		s_running = 0;
		s_backend = "none";
		return false;
	}
	sceKernelStartThread(s_thread, 0, 0);
	s_ready = true;
	s_backend = "worker-thread";
	return true;
}

void me_worker_shutdown()
{
	s_running = 0;
#if defined(PSPNDS_USE_ME)
	*uncached_u32(&s_meStop) = 1;
	s_meStop = 1;
#endif
	if (s_jobSema >= 0)
		sceKernelSignalSema(s_jobSema, 1);
	if (s_thread >= 0) {
		sceKernelWaitThreadEnd(s_thread, 0);
		sceKernelDeleteThread(s_thread);
		s_thread = -1;
	}
	if (s_jobSema >= 0) {
		sceKernelDeleteSema(s_jobSema);
		s_jobSema = -1;
	}
	if (s_doneSema >= 0) {
		sceKernelDeleteSema(s_doneSema);
		s_doneSema = -1;
	}
	s_ready = false;
	s_usingMe = false;
	s_backend = "none";
}

bool me_worker_ready()
{
	return s_ready;
}

bool me_worker_using_me()
{
	return s_usingMe;
}

const char *me_worker_backend_name()
{
	return s_backend;
}

void me_worker_arm7_start(int32_t arm7, int32_t target)
{
	if (!s_ready) {
		store_arm7_cycles(arm7, false);
		store_arm7_target(target, false);
		run_arm7_slice(false);
		return;
	}
	if (s_usingMe)
		sceKernelDcacheWritebackInvalidateAll();
	store_arm7_cycles(arm7, s_usingMe);
	store_arm7_target(target, s_usingMe);
	psp_arm7_publish_progress(arm7);
	submit_job(ME_JOB_ARM7);
}

int32_t me_worker_arm7_finish()
{
	if (s_ready)
		wait_job();
	return load_arm7_cycles(s_usingMe);
}

void me_worker_raster_start(void *(*fn)(void *), void *param)
{
	me_worker_call_start(fn, param);
}

void me_worker_raster_finish()
{
	me_worker_call_finish();
}

void me_worker_call_start(void *(*fn)(void *), void *param)
{
	s_callFn = fn;
	s_callParam = param;
	if (!s_ready) {
		if (fn)
			fn(param);
		store_done(1, false);
		return;
	}
	if (s_usingMe)
		sceKernelDcacheWritebackInvalidateAll();
	submit_job(ME_JOB_CALL);
}

void me_worker_call_finish()
{
	if (s_ready)
		wait_job();
	s_callFn = 0;
	s_callParam = 0;
}

static void *ping_job(void *param)
{
	return param;
}

unsigned me_worker_ping_us(int rounds)
{
	if (rounds < 1)
		rounds = 1;
	s_jobTimedOut = 0;
	unsigned t0 = sceKernelGetSystemTimeLow();
	for (int i = 0; i < rounds; i++) {
		me_worker_call_start(ping_job, 0);
		me_worker_call_finish();
		if (s_jobTimedOut)
			return 0xFFFFFFFFu;
	}
	return sceKernelGetSystemTimeLow() - t0;
}

int me_worker_timed_out()
{
	return s_jobTimedOut;
}
