#include "sound.h"
#include "me_audio.h"
#include "vfpu_ops.h"

#include <string.h>

static bool s_mute = false;
static bool s_ready = false;

static int psp_sound_init(int buffersize)
{
	(void)buffersize;
	s_ready = me_audio_init();
	return s_ready ? 0 : -1;
}

static void psp_sound_deinit()
{
	me_audio_shutdown();
	s_ready = false;
}

static void psp_sound_update(s16 *buffer, u32 num_samples)
{
	if (!s_ready || !buffer || num_samples == 0)
		return;
	int16_t processed[1024 * 2] __attribute__((aligned(16)));
	u32 remaining = num_samples;
	s16 *cursor = buffer;
	while (remaining > 0) {
		int chunk = remaining > 1024 ? 1024 : (int)remaining;
		vfpu_audio_process(processed, cursor, chunk, s_mute ? 1 : 0);
		me_audio_submit(processed, chunk);
		cursor += chunk * 2;
		remaining -= (u32)chunk;
	}
}

static u32 psp_sound_space()
{
	int space = me_audio_space();
	return space > 0 ? (u32)space : 0;
}

static void psp_sound_mute()
{
	s_mute = true;
}

static void psp_sound_unmute()
{
	s_mute = false;
}

static void psp_sound_volume(int volume)
{
	(void)volume;
}

static void psp_sound_clear()
{
}

static void psp_sound_fetch(s16 *sampleBuffer, size_t sampleCount, ESynchMode synchMode, ISynchronizingAudioBuffer *theSynchronizer)
{
	(void)sampleBuffer;
	(void)sampleCount;
	(void)synchMode;
	(void)theSynchronizer;
}

static size_t psp_sound_post(s16 *postProcessBuffer, size_t requestedSampleCount, ESynchMode synchMode, ISynchronizingAudioBuffer *theSynchronizer)
{
	(void)postProcessBuffer;
	(void)requestedSampleCount;
	(void)synchMode;
	(void)theSynchronizer;
	return 0;
}

SoundInterface_struct SNDPSP = {
	1,
	"PSP sceAudio",
	psp_sound_init,
	psp_sound_deinit,
	psp_sound_update,
	psp_sound_space,
	psp_sound_mute,
	psp_sound_unmute,
	psp_sound_volume,
	psp_sound_clear,
	psp_sound_fetch,
	psp_sound_post
};

void psp_sound_set_mute(bool mute)
{
	s_mute = mute;
}

bool psp_sound_muted()
{
	return s_mute;
}
