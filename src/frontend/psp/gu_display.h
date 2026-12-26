#pragma once

#include <stdint.h>

void gu_display_init();
void gu_display_shutdown();
uint16_t *gu_display_framebuffer();
void gu_display_begin_frame();
void gu_display_draw_screen(const uint16_t *src, int dx, int dy);
void gu_display_draw_sprite5551(const uint16_t *src, int texW, int texH, int dx, int dy, int w, int h);
void gu_display_end_frame();
bool gu_display_ready();
