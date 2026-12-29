#pragma once

#include <stdint.h>

// DS 2D on the PSP graphics chip (GE).
//
// While the DS draws a line, the core stores each layer's pixels for that line
// (src/core/gpu2d_lines.h). After line 191 the GE composites both screens in VRAM:
// palettes, priority, blending, brightness and windows. A line the GE cannot
// reproduce is drawn by the CPU as before and only copied in.

enum { GE2D_WIDTH = 256, GE2D_HEIGHT = 192, GE2D_STRIDE = 272 };
// Rows of a layer: four backgrounds, then sprites by priority, then see-through
// sprites by priority.
enum { GE2D_PLANE_OBJ = 4, GE2D_PLANE_OBJ_BLEND = 8, GE2D_PLANES = 12 };
enum { GE2D_ID_OBJ = 4, GE2D_ID_BACKDROP = 5 };

struct Ge2dLayer {
	enum { PALETTE, DIRECT, LAYER_3D };
	uint8_t kind;
	uint8_t plane;
	uint8_t id;      // DS layer: BG0-3, OBJ
	uint8_t blend;   // a see-through sprite, which blends without being a target
	int16_t shift;   // screen x 0 shows this column
	int16_t palette; // from ge2d_palette()
	uint8_t scroll;  // PALETTE only: use the rows kept by map position
	uint8_t up;      // scroll: screen line 0 shows this row, wrapping at 256
};

// Everything that decides how a line is composited. Lines with equal state are
// drawn together. Clear it with memset first: it is compared as bytes.
struct Ge2dState {
	uint8_t cpu;     // the finished line is in the CPU's framebuffer
	uint8_t display; // 0 main, 1 touch
	uint8_t effect;  // BLDCNT effect: 0 none, 1 blend, 2 brighter, 3 darker
	uint8_t eva, evb, evy;
	uint8_t target1, target2; // one bit per DS layer
	uint8_t masterMode, master; // 1 brighter, 2 darker
	uint16_t backdrop;
	uint8_t windows; // bit 0: any enabled, bits 1 and 2: this window covers the line
	uint8_t winMask[3]; // window 0, window 1, outside: bits 0-4 layers, 5 effects
	uint8_t winLeft[2], winRight[2];
	uint8_t layerCount;
	uint8_t pad[3];
	Ge2dLayer layer[GE2D_PLANES];
};

void ge2d_set_enabled(bool enable);
bool ge2d_enabled();
// Forget the last frame. Call before the core frees its framebuffers.
void ge2d_reset();

void ge2d_begin_frame();
// Row buffers for one engine's layer. NULL when out of memory.
uint8_t *ge2d_row8(int engine, int plane, int line);
uint16_t *ge2d_row16(int engine, int plane, int line);
// A background row that stays from frame to frame: row is the map line, modulo 256.
uint8_t *ge2d_scroll_row(int engine, int plane, int row);
// Finds or stores a 256-color palette. -1 when a frame uses too many.
int ge2d_palette(int engine, bool sprites, const uint16_t *colors);
void ge2d_line(int engine, int line, const Ge2dState &state);
// Same, for a line with exactly the state of the one before.
void ge2d_repeat_line(int engine, int line);
// True when the CPU drew none of this display's lines.
bool ge2d_display_complete(int display);
// native: the CPU's framebuffer for each display.
void ge2d_end_frame(uint16_t *const native[2]);

// VRAM offset of a finished screen (8888, 256 wide), or 0.
unsigned ge2d_screen(int display);
// Copies the finished screens into the CPU's framebuffers.
void ge2d_read_back();
