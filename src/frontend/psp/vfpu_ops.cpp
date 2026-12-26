#include "vfpu_ops.h"

#include <string.h>

// Minor VFPU helpers. The Allegrex VFPU is happiest on 16-byte blocks, so
// these paths handle the aligned bulk and leave the tail to the CPU.

void vfpu_clear16(uint16_t *dst, uint16_t color, int count)
{
	if (!dst || count <= 0)
		return;

	uint32_t packed = ((uint32_t)color << 16) | color;
	while (count > 0 && (((uintptr_t)dst) & 15)) {
		*dst++ = color;
		count--;
	}

	int blocks = count / 8;
	if (blocks > 0) {
		uint16_t *out = dst;
		int n = blocks;
		__asm__ volatile (
			"mtv      %2, S000\n"
			"mtv      %2, S001\n"
			"mtv      %2, S002\n"
			"mtv      %2, S003\n"
			"1:\n"
			"sv.q     C000, 0(%0)\n"
			"addiu    %0, %0, 16\n"
			"addiu    %1, %1, -1\n"
			"bgtz     %1, 1b\n"
			"nop\n"
			: "+r"(out), "+r"(n)
			: "r"(packed)
			: "memory"
		);
		dst += blocks * 8;
		count -= blocks * 8;
	}

	while (count-- > 0)
		*dst++ = color;
}

void vfpu_audio_process(int16_t *dst, const int16_t *src, int sampleCount, int muted)
{
	if (!dst || sampleCount <= 0)
		return;

	int words = sampleCount * 2; // stereo
	if (muted || !src) {
		vfpu_clear16((uint16_t *)dst, 0, words);
		return;
	}

	if (dst == src)
		return;

	while (words > 0 && ((((uintptr_t)dst) | ((uintptr_t)src)) & 15)) {
		*dst++ = *src++;
		words--;
	}

	int blocks = words / 8;
	if (blocks > 0) {
		int16_t *d = dst;
		const int16_t *s = src;
		int n = blocks;
		__asm__ volatile (
			"1:\n"
			"lv.q     C000, 0(%1)\n"
			"sv.q     C000, 0(%0)\n"
			"addiu    %0, %0, 16\n"
			"addiu    %1, %1, 16\n"
			"addiu    %2, %2, -1\n"
			"bgtz     %2, 1b\n"
			"nop\n"
			: "+r"(d), "+r"(s), "+r"(n)
			:
			: "memory"
		);
		dst += blocks * 8;
		src += blocks * 8;
		words -= blocks * 8;
	}

	while (words-- > 0)
		*dst++ = *src++;
}
