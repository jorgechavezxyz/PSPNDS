#pragma once
// Tells the GE 2D renderer which parts of video memory really changed, so it can keep
// the lines it already read. MMU.cpp calls the notes; src/core/gpu2d_lines.h reads them.


enum { GE2D_VRAM_PAGES = 64, GE2D_MAP_PAGES = 512 };

// Every stamp is the value of `clock` at the last change. The clock moves on after each
// line is read, so a line read at time t is still good while its stamps are <= t.
struct Ge2dDirty {
	unsigned int clock;
	unsigned int frame;
	unsigned int regs;                   // any 2D register of either engine
	unsigned int vram;                   // any page, or the mapping
	unsigned int palette[4];             // main BG, main OBJ, sub BG, sub OBJ
	unsigned int oam[2];
	unsigned int page[GE2D_VRAM_PAGES];  // 16 KB pages of ARM9_LCD
	unsigned int mapped[GE2D_MAP_PAGES]; // which page shows at each 16 KB of 0x06000000
	bool remapped;              // compare the mapping before the next line
};
extern Ge2dDirty g_ge2dDirty;

// Memory was replaced as a whole: reset, a loaded state, display capture.
void ge2d_note_all();

// Called before the write. Games write most registers again every frame with the value they
// already have, which changes nothing. now: the register as it stands.
static inline __attribute__((always_inline)) void ge2d_note_register(unsigned int adr, const unsigned char *regs, unsigned int size, unsigned int val)
{
	// 0x000-0x07F of both engines, and POWCNT1.
	if ((adr & 0x00FFEF80) == 0) {
		const unsigned int reg = adr & 0x7C;
		if ((reg == 0x04 || reg == 0x60) && !(adr & 0x1000))
			return; // DISPSTAT, VCOUNT and DISP3DCNT, which 2D lines do not depend on
		// A write to an affine start point (0x28, 0x2C, 0x38, 0x3C) also moves the current one,
		// and 0x64 to 0x6B are capture and the display FIFO.
		if ((reg < 0x28 || (reg >= 0x30 && reg < 0x38) || (reg >= 0x40 && reg < 0x58) || reg == 0x6C)) {
			const unsigned char *now = regs + (adr & 0x107F);
			if (size == 4 ? *(const unsigned int *)now == val : size == 2 ? *(const unsigned short *)now == val : *now == val)
				return;
		}
		g_ge2dDirty.regs = g_ge2dDirty.clock;
	} else if ((adr & 0x00FFFFFC) == 0x304)
		g_ge2dDirty.regs = g_ge2dDirty.clock;
}

// adr is what MMU_LCDmap() returned.
static inline __attribute__((always_inline)) void ge2d_note_memory(unsigned int adr, bool changed)
{
	if (!changed)
		return;
	const unsigned int bank = adr >> 24;
	if (bank == 6) {
		g_ge2dDirty.page[(adr >> 14) & (GE2D_VRAM_PAGES - 1)] = g_ge2dDirty.clock;
		g_ge2dDirty.vram = g_ge2dDirty.clock;
	} else if (bank == 5) {
		g_ge2dDirty.palette[(adr >> 9) & 3] = g_ge2dDirty.clock;
	}
}

static inline __attribute__((always_inline)) void ge2d_note_oam(unsigned int adr, bool changed)
{
	if (changed)
		g_ge2dDirty.oam[(adr >> 10) & 1] = g_ge2dDirty.clock;
}
