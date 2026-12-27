#include "me_audio.h"
#include "me_worker.h"
#include "vfpu_ops.h"

#include <pspkernel.h>
#include <pspaudio.h>
#include <string.h>
#include <stdio.h>

// Audio stays on its own thread so the Media Engine / worker can run ARM7
// and raster jobs without blocking on sceAudio.

static const int kGrain = 512;
static const int kRingSamples = 4096;

static int16_t s_ring[kRingSamples * 2] __attribute__((aligned(64)));
static volatile int s_read = 0;
static volatile int s_write = 0;
static volatile int s_running = 0;
static int s_channel = -1;
static int s_thread = -1;
static bool s_usingMe = false;
static const char *s_backend = "sceAudio";

static int ring_count()
{
	int w = s_write;
	int r = s_read;
	if (w >= r)
		return w - r;
	return kRingSamples - r + w;
}

static int ring_space()
{
	return kRingSamples - 1 - ring_count();
}

static void output_grain(const int16_t *src, int samples)
{
	if (s_channel < 0 || samples <= 0)
		return;
	int16_t grain[kGrain * 2] __attribute__((aligned(16)));
	vfpu_audio_process(grain, src, samples, 0);
	if (samples < kGrain)
		memset(grain + samples * 2, 0, (kGrain - samples) * 2 * sizeof(int16_t));
	sceAudioOutputBlocking(s_channel, PSP_AUDIO_VOLUME_MAX, grain);
}

static void drain_one_grain()
{
	int available = ring_count();
	if (available <= 0)
		return;
	int take = available > kGrain ? kGrain : available;
	int16_t tmp[kGrain * 2] __attribute__((aligned(16)));
	int r = s_read;
	for (int i = 0; i < take; i++) {
		tmp[i * 2] = s_ring[r * 2];
		tmp[i * 2 + 1] = s_ring[r * 2 + 1];
		r++;
		if (r >= kRingSamples)
			r = 0;
	}
	s_read = r;
	output_grain(tmp, take);
}

static int audio_thread(SceSize, void *)
{
	while (s_running) {
		if (ring_count() >= kGrain)
			drain_one_grain();
		else
			sceKernelDelayThread(500);
	}
	while (ring_count() > 0)
		drain_one_grain();
	return 0;
}

void me_worker_audio_poll()
{
}

bool me_audio_init()
{
	if (s_thread >= 0 && s_running)
		return true;
	s_read = 0;
	s_write = 0;
	s_running = 1;
	s_usingMe = me_worker_using_me();
	s_channel = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, kGrain, PSP_AUDIO_FORMAT_STEREO);
	if (s_channel < 0) {
		s_running = 0;
		s_backend = "muted";
		return false;
	}

	s_thread = sceKernelCreateThread("pspnds_audio", audio_thread, 0x12, 0x4000, 0, 0);
	if (s_thread >= 0)
		sceKernelStartThread(s_thread, 0, 0);
	s_backend = "sceAudio-thread";
	printf("PSPNDS: audio output on %s, worker=%s\n", s_backend, me_worker_backend_name());
	return s_thread >= 0;
}

void me_audio_shutdown()
{
	s_running = 0;
	if (s_thread >= 0) {
		sceKernelWaitThreadEnd(s_thread, 0);
		sceKernelDeleteThread(s_thread);
		s_thread = -1;
	}
	if (s_channel >= 0) {
		sceAudioChRelease(s_channel);
		s_channel = -1;
	}
}

bool me_audio_submit(const int16_t *samples, int sampleCount)
{
	if (!samples || sampleCount <= 0)
		return false;
	if (sampleCount > ring_space())
		sampleCount = ring_space();
	int w = s_write;
	for (int i = 0; i < sampleCount; i++) {
		s_ring[w * 2] = samples[i * 2];
		s_ring[w * 2 + 1] = samples[i * 2 + 1];
		w++;
		if (w >= kRingSamples)
			w = 0;
	}
	s_write = w;
	return true;
}

int me_audio_space()
{
	int space = ring_space();
	if (space > 740)
		space = 740;
	return space;
}

const char *me_audio_backend_name()
{
	return s_backend;
}

bool me_audio_using_me()
{
	return s_usingMe;
}
