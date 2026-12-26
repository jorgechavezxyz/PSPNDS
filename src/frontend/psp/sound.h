#pragma once

#include "SPU.h"

extern SoundInterface_struct SNDPSP;
void psp_sound_set_mute(bool mute);
bool psp_sound_muted();
