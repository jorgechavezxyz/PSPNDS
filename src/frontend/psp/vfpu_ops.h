#pragma once

#include <stdint.h>
#include <stddef.h>

void vfpu_clear16(uint16_t *dst, uint16_t color, int count);
void vfpu_audio_process(int16_t *dst, const int16_t *src, int sampleCount, int muted);
