#include "vfpu_ops.h"

#include <stdint.h>
#include <string.h>

// Minor VFPU helpers. The Allegrex VFPU is happiest on 16-byte blocks, so
// these paths handle the aligned bulk and leave the tail to the CPU.

static int vfpu_uncached(const void *p)
{
	return p && (((uintptr_t)p) & 0x40000000u);
}

void vfpu_clear16(uint16_t *dst, uint16_t color, int count)
{
	if (!dst || count <= 0)
		return;

	if (vfpu_uncached(dst)) {
		while (count-- > 0)
			*dst++ = color;
		return;
	}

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

	if ((((uintptr_t)dst) ^ ((uintptr_t)src)) & 15) {
		memcpy(dst, src, words * sizeof(int16_t));
		return;
	}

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

void vfpu_memcpy(void *dst, const void *src, unsigned bytes)
{
	if (!dst || !src || bytes == 0 || dst == src)
		return;

	// VFPU quad loads fault on the uncached alias. ARM7-on-ME uses that alias
	// for MMU RAM, and Tetris DMA copies main memory through this helper.
	if (vfpu_uncached(dst) || vfpu_uncached(src)) {
		memcpy(dst, src, bytes);
		return;
	}

	// Quad loads need both pointers on the same 16-byte phase. Otherwise the
	// head loop below would copy the whole block one byte at a time.
	if ((((uintptr_t)dst) ^ ((uintptr_t)src)) & 15) {
		memcpy(dst, src, bytes);
		return;
	}

	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;

	while (bytes > 0 && ((((uintptr_t)d) | ((uintptr_t)s)) & 15)) {
		*d++ = *s++;
		bytes--;
	}

	unsigned blocks = bytes / 64;
	if (blocks > 0) {
		unsigned n = blocks;
		__asm__ volatile (
			"1:\n"
			"lv.q     C000, 0(%1)\n"
			"lv.q     C010, 16(%1)\n"
			"lv.q     C020, 32(%1)\n"
			"lv.q     C030, 48(%1)\n"
			"sv.q     C000, 0(%0)\n"
			"sv.q     C010, 16(%0)\n"
			"sv.q     C020, 32(%0)\n"
			"sv.q     C030, 48(%0)\n"
			"addiu    %0, %0, 64\n"
			"addiu    %1, %1, 64\n"
			"addiu    %2, %2, -1\n"
			"bgtz     %2, 1b\n"
			"nop\n"
			: "+r"(d), "+r"(s), "+r"(n)
			:
			: "memory"
		);
		bytes -= blocks * 64;
	}

	blocks = bytes / 16;
	if (blocks > 0) {
		unsigned n = blocks;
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
		bytes -= blocks * 16;
	}

	while (bytes-- > 0)
		*d++ = *s++;
}

void vfpu_copy_or16(void *dst, const void *src, unsigned bytes, uint16_t bits)
{
	if (!dst || !src || bytes < 2)
		return;

	vfpu_memcpy(dst, src, bytes);
	if (bits == 0)
		return;

	uint8_t *d = (uint8_t *)dst;
	if (!vfpu_uncached(dst)) {
		uint32_t packed = ((uint32_t)bits << 16) | bits;
		while (bytes >= 4 && (((uintptr_t)d) & 3) == 0) {
			*(uint32_t *)d |= packed;
			d += 4;
			bytes -= 4;
		}
	}
	uint16_t *h = (uint16_t *)d;
	while (bytes >= 2) {
		*h++ |= bits;
		bytes -= 2;
	}
}

void vfpu_copy_or16_swap(void *dst, const void *src, unsigned bytes, uint16_t bits)
{
	if (!dst || !src || bytes < 2)
		return;

	vfpu_memcpy(dst, src, bytes);

	uint8_t *d = (uint8_t *)dst;
	if (!vfpu_uncached(dst)) {
		uint32_t packed = ((uint32_t)bits << 16) | bits;
		while (bytes >= 4 && (((uintptr_t)d) & 3) == 0) {
			uint32_t v = *(uint32_t *)d;
			v = ((v & 0x00FF00FFu) << 8) | ((v & 0xFF00FF00u) >> 8);
			*(uint32_t *)d = v | packed;
			d += 4;
			bytes -= 4;
		}
	}
	uint16_t *h = (uint16_t *)d;
	while (bytes >= 2) {
		uint16_t v = *h;
		*h++ = (uint16_t)(((v & 0xFF) << 8) | (v >> 8) | bits);
		bytes -= 2;
	}
}
