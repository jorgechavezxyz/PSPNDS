#pragma once

#include <stdint.h>
#include <stddef.h>

void vfpu_clear16(uint16_t *dst, uint16_t color, int count);
void vfpu_audio_process(int16_t *dst, const int16_t *src, int sampleCount, int muted);
void vfpu_memcpy(void *dst, const void *src, unsigned bytes);
void vfpu_copy_or16(void *dst, const void *src, unsigned bytes, uint16_t bits);
void vfpu_copy_or16_swap(void *dst, const void *src, unsigned bytes, uint16_t bits);
