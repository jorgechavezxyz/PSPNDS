typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

#define REG32(a) (*(volatile u32 *)(a))
#define REG16(a) (*(volatile u16 *)(a))
#define REG8(a)  (*(volatile u8 *)(a))

int main(void)
{
	REG16(0x04000304) = 0x820F;

	/* VRAM A in LCDC for the top screen VRAM display. */
	REG8(0x04000240) = 0x80;
	/* VRAM C mapped as Engine B BG so the bottom screen can use a 16-bit bitmap. */
	REG8(0x04000242) = 0x84;

	REG32(0x04000000) = 2u << 16;

	/* Engine B has no VRAM-display mode. Use mode 5 + BG2 16-bit bitmap. */
	REG32(0x04001000) = (1u << 16) | 5u | (1u << 10);
	/* Bit 7 = bitmap, bit 2 = 16-bit direct color, bit 14 = 256x256. */
	REG16(0x0400100C) = (1u << 7) | (1u << 2) | (1u << 14);
	REG16(0x04001020) = 256;
	REG16(0x04001022) = 0;
	REG16(0x04001024) = 0;
	REG16(0x04001026) = 256;
	REG32(0x04001028) = 0;
	REG32(0x0400102C) = 0;

	volatile u16 *top = (volatile u16 *)0x06800000;
	volatile u16 *bot = (volatile u16 *)0x06200000;
	for (int y = 0; y < 192; y++) {
		for (int x = 0; x < 256; x++) {
			u16 t = (u16)(0x8000 | 0x001F);
			u16 b = (u16)(0x8000 | 0x7C00);
			if (x < 32 && y < 32)
				t = (u16)(0x8000 | 0x03E0);
			if (x >= 224 && y >= 160)
				b = (u16)(0x8000 | 0x7FFF);
			top[y * 256 + x] = t;
			bot[y * 256 + x] = b;
		}
	}

	for (;;) {
		while (REG16(0x04000006) >= 192) {
		}
		while (REG16(0x04000006) < 192) {
		}
	}
}
