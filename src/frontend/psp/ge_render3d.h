#pragma once

#include "render3D.h"

// Draws the DS 3D layer on the PSP graphics chip. Not pixel exact: see
// docs/compat.md for what differs from SoftRasterizer.
extern GPU3DInterface gpu3DPspGe;

// The last picture is in VRAM at VRAM_3D_COLOR. False if there
// is none. seeThrough: some pixels may have an alpha below 31.
bool ge3d_in_vram(bool *seeThrough);
// Bring the copy in main RAM up to date, for the CPU compositor.
void ge3d_fetch();
