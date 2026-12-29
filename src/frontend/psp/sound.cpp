#include "sound.h"
#include "me_audio.h"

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

// The samples go out through psp_sound_fetch(), so there is never room for more here.
static void psp_sound_update(s16 *buffer, u32 num_samples)
{
	(void)buffer;
	(void)num_samples;
}

static u32 psp_sound_space()
{
	return 0;
}

static void psp_sound_mute()
{
	psp_sound_set_mute(true);
}

static void psp_sound_unmute()
{
	psp_sound_set_mute(false);
}

static void psp_sound_volume(int volume)
{
	(void)volume;
}

static void psp_sound_clear()
{
	me_audio_clear();
}

// Called for each DS line with the samples the core mixed for it.
static void psp_sound_fetch(s16 *sampleBuffer, size_t sampleCount, ESynchMode synchMode, ISynchronizingAudioBuffer *theSynchronizer)
{
	(void)synchMode;
	(void)theSynchronizer;
	if (s_ready)
		me_audio_submit(sampleBuffer, (int)sampleCount);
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
	me_audio_mute(mute);
}

bool psp_sound_muted()
{
	return s_mute;
}
