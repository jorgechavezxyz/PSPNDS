#include "me_audio.h"
#include "audio_stretch.h"
#include "me_worker.h"

#include <pspkernel.h>
#include <pspaudio.h>
#include <stdio.h>

// Audio stays on its own thread so the Media Engine / worker can run ARM7
// and raster jobs without blocking on sceAudio. The thread hands over one grain
// after another, and AudioStretch makes the DS sound last that long.

static const int kGrain = 512;

static AudioStretch s_stretch __attribute__((aligned(64)));
// sceAudio still reads the last grain while the next one is made.
static int16_t s_grain[2][kGrain * 2] __attribute__((aligned(64)));
static volatile int s_running = 0;
static volatile int s_mute = 0;
static volatile int s_clear = 0;
static volatile int s_volume = PSP_AUDIO_VOLUME_MAX;
static int s_channel = -1;
static int s_thread = -1;
static bool s_usingMe = false;
static const char *s_backend = "sceAudio";

static int audio_thread(SceSize, void *)
{
	int next = 0;
	while (s_running || s_stretch.playing()) {
		s_stretch.read(s_grain[next], kGrain, !s_running || s_mute || s_clear);
		if (!s_stretch.playing())
			s_clear = 0;
		sceAudioOutputBlocking(s_channel, s_volume, s_grain[next]);
		next ^= 1;
	}
	return 0;
}

void me_worker_audio_poll()
{
}

static void release_channel()
{
	// A channel that still plays cannot be released.
	for (int i = 0; i < 100 && sceAudioGetChannelRestLength(s_channel) > 0; i++)
		sceKernelDelayThread(1000);
	sceAudioChRelease(s_channel);
	s_channel = -1;
}

bool me_audio_init()
{
	if (s_thread >= 0 && s_running)
		return true;
	s_stretch.reset();
	s_clear = 0;
	s_usingMe = me_worker_using_me();
	s_channel = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, kGrain, PSP_AUDIO_FORMAT_STEREO);
	if (s_channel < 0) {
		s_backend = "muted";
		return false;
	}

	// Ahead of the emulator and the worker: it needs little time, but needs it on time.
	s_running = 1;
	s_thread = sceKernelCreateThread("pspnds_audio", audio_thread, 0x10, 0x4000, PSP_THREAD_ATTR_USER, 0);
	if (s_thread < 0) {
		s_running = 0;
		release_channel();
		s_backend = "muted";
		return false;
	}
	sceKernelStartThread(s_thread, 0, 0);
	s_backend = "sceAudio-thread";
	printf("PSPNDS: audio output on %s, worker=%s\n", s_backend, me_worker_backend_name());
	return true;
}

void me_audio_shutdown()
{
	s_running = 0;
	if (s_thread >= 0) {
		sceKernelWaitThreadEnd(s_thread, 0);
		sceKernelDeleteThread(s_thread);
		s_thread = -1;
	}
	if (s_channel >= 0)
		release_channel();
}

void me_audio_submit(const int16_t *samples, int sampleCount)
{
	s_stretch.write(samples, sampleCount);
}

void me_audio_mute(bool mute)
{
	s_mute = mute;
}

void me_audio_volume(int percent)
{
	s_volume = PSP_AUDIO_VOLUME_MAX * percent / 100;
}

void me_audio_clear()
{
	s_clear = 1;
}

const char *me_audio_backend_name()
{
	return s_backend;
}

bool me_audio_using_me()
{
	return s_usingMe;
}
