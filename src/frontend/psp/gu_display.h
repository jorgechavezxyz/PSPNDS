#pragma once

#include <stdint.h>

// What is in VRAM after the two display buffers. All 256 pixels wide.
enum {
	VRAM_3D_COLOR = 0x88000,  // 8888
	VRAM_3D_DEPTH = 0xB8000,  // 16 bits
	VRAM_2D_MAIN = 0xD0000,   // 8888
	VRAM_2D_TOUCH = 0x100000, // 8888, up to 0x130000
};

void gu_display_init();
void gu_display_shutdown();
// The menus draw with the CPU: into the buffer that is not on screen, then show it.
uint16_t *gu_display_back_buffer();
void gu_display_flip();
void gu_display_begin_frame();
// Draws a 256x192 picture into a rectangle.
void gu_display_draw_screen(const uint16_t *src, int dx, int dy, int w, int h, bool smooth);
// Same for a 256x192 8888 picture in VRAM.
void gu_display_draw_vram(unsigned offset, int dx, int dy, int w, int h, bool smooth);
void gu_display_draw_sprite5551(const uint16_t *src, int texW, int texH, int dx, int dy, int w, int h);
void gu_display_end_frame();
// Waits until the GE is done with the list just finished. The total goes in pspnds-baseline.txt.
void gu_display_wait();
extern unsigned gu_wait_us;
bool gu_display_ready();
// For code that sends its own GE list: put back the state this file relies on.
void gu_display_restore_state();
