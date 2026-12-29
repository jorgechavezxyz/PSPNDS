#pragma once

#include <stdint.h>

bool me_audio_init();
void me_audio_shutdown();
// Stereo samples at 44100 Hz, in DS time. Only the emulator thread may call it.
void me_audio_submit(const int16_t *samples, int sampleCount);
// Silence until unmuted. Samples that come in are dropped.
void me_audio_mute(bool mute);
// 0 to 100.
void me_audio_volume(int percent);
// Fade out now and forget what is waiting. Sound returns with new samples.
void me_audio_clear();
const char *me_audio_backend_name();
bool me_audio_using_me();
