#pragma once

#include <stdint.h>

bool me_audio_init();
void me_audio_shutdown();
bool me_audio_submit(const int16_t *samples, int sampleCount);
int me_audio_space();
const char *me_audio_backend_name();
bool me_audio_using_me();
