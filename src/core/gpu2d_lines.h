// Collects one DS scanline for the GE 2D renderer. Included by GPU.cpp, which owns
// the types used here. See src/frontend/psp/ge_render2d.h.

bool pspnds_ge2d_keep_direct = true; // off: pspnds-nokeeprows
bool pspnds_ge2d_repeat = true; // off: pspnds-norepeat

namespace {

FORCEINLINE u32 Ge2dSpread(u32 n)
{
	n = (n | (n << 8)) & 0x00FF00FF;
	return (n | (n << 4)) & 0x0F0F0F0F;
}

// Adds the palette number to four 4-bit colors, leaving color 0 see-through.
FORCEINLINE u32 Ge2dAddPalette(u32 four, u32 high)
{
	return four | ((((four + 0x0F0F0F0F) >> 4) & 0x01010101) * high);
}

FORCEINLINE u8 Ge2dMask(const u8 *enable, int count)
{
	u8 mask = 0;
	for (int i = 0; i < count; i++)
		mask |= enable[i] ? (1 << i) : 0;
	return mask;
}

CACHE_ALIGN u8 s_objIndex[GPU_FRAMEBUFFER_NATIVE_WIDTH];
CACHE_ALIGN u8 s_objInfo[GPU_FRAMEBUFFER_NATIVE_WIDTH]; // priority * 2 + see-through

// What a kept background row shows, and when it was read. See gpu2d_dirty.h.
struct Ge2dRowKey {
	u32 map, tiles, control;
	u32 clock;
	u32 frame; // the last one that uses it
};
Ge2dRowKey s_rowKey[2][4][256];

// The newest change among the video memory a background can use.
struct Ge2dSource {
	u32 map, tiles, control;
	u32 clock; // when it was worked out
	u32 stamp;
};
Ge2dSource s_bgSource[2][4];

// Which sprites touch each line, and the lines already read.
struct Ge2dSprites {
	u32 attr[128][2];
	u32 onLine[GPU_FRAMEBUFFER_NATIVE_HEIGHT][4];
	u32 changed[GPU_FRAMEBUFFER_NATIVE_HEIGHT];
	u32 read[GPU_FRAMEBUFFER_NATIVE_HEIGHT]; // 0: not kept
	u8 used[GPU_FRAMEBUFFER_NATIVE_HEIGHT];
	bool ready;
	u32 oamClock;
	u32 control, controlClock;
	u32 source, sourceClock;
};
Ge2dSprites s_sprites[2];

// The last line handed to the GE, so the next one can start from it.
struct Ge2dLine {
	bool ok;
	size_t line;
	u32 frame;
	u32 clock;
	Ge2dState state;
	Ge2dLayer background[4];
	u8 shown;
	bool uses3d;
	int picture3d; // Ge2dPicture3d()
	u32 objUsed;
	bool objDirect;
	int palette[2]; // BG, OBJ
	u32 paletteClock[2];
	bool plain;    // only text backgrounds and 3D: nothing moves on from line to line
	u32 before;    // when this line was read in the frame before, 0 if it was not
};
Ge2dLine s_lineState[2];

// When each line was read, and whether it was the same as the one above it. See GeRepeatLine().
struct Ge2dSteady {
	u32 clock; // 0: the CPU drew it
	bool repeat;
};
Ge2dSteady s_steady[2][GPU_FRAMEBUFFER_NATIVE_HEIGHT];

// The same for rows of final colors (extended palettes), which are kept by screen line.
struct Ge2dDirectKey {
	u32 map, tiles, control;
	const u16 *palette;
	u32 clock; // 0: not kept
};
Ge2dDirectKey s_directKey[2][4][GPU_FRAMEBUFFER_NATIVE_HEIGHT];

u8 s_seenMap[GE2D_MAP_PAGES];

// Games remap banks to fill them, and usually map them back the same way.
void Ge2dCheckMapping()
{
	Ge2dDirty &d = g_ge2dDirty;
	d.remapped = false;
	if (!memcmp(s_seenMap, vram_arm9_map, sizeof(s_seenMap)))
		return;
	for (int i = 0; i < GE2D_MAP_PAGES; i++) {
		if (s_seenMap[i] != vram_arm9_map[i]) {
			s_seenMap[i] = vram_arm9_map[i];
			d.mapped[i] = d.clock;
		}
	}
	d.vram = d.clock;
}

u32 Ge2dNewest(u32 address, u32 bytes)
{
	const Ge2dDirty &d = g_ge2dDirty;
	u32 newest = 0;
	for (u32 p = address >> 14; p <= (address + bytes - 1) >> 14; p++) {
		const u32 i = p & (GE2D_MAP_PAGES - 1);
		newest = std::max(newest, std::max(d.mapped[i], d.page[vram_arm9_map[i] & (GE2D_VRAM_PAGES - 1)]));
	}
	return newest;
}

// 0: no 3D picture for the GE, 1: opaque, 2: partly see-through.
int Ge2dPicture3d()
{
	bool seeThrough;
	return ge3d_in_vram(&seeThrough) ? 1 + seeThrough : 0;
}

// The palette in use, compared again only after a write. -1 when a frame uses too many.
int Ge2dPalette(Ge2dLine &c, int engine, int sprites, const u16 *colors)
{
	const u32 changed = g_ge2dDirty.palette[engine * 2 + sprites];
	if (c.palette[sprites] < 0 || changed > c.paletteClock[sprites]) {
		c.palette[sprites] = ge2d_palette(engine, sprites != 0, colors);
		c.paletteClock[sprites] = g_ge2dDirty.clock;
	}
	return c.palette[sprites];
}

} // namespace

void GPUEngineBase::GeResetLine(const size_t l)
{
	memset(this->_renderLineLayerIDNative[l], GPULayerID_Backdrop, GPU_FRAMEBUFFER_NATIVE_WIDTH);
	memset(this->_sprAlpha[l], 0, GPU_FRAMEBUFFER_NATIVE_WIDTH);
	memset(this->_sprType[l], OBJMode_Normal, GPU_FRAMEBUFFER_NATIVE_WIDTH);
	memset(this->_sprPrio[l], 0x7F, GPU_FRAMEBUFFER_NATIVE_WIDTH);
	memset(this->_sprWin[l], 0, GPU_FRAMEBUFFER_NATIVE_WIDTH);
}

// A text background, 33 whole tiles from the one that covers x = 0.
void GPUEngineBase::_GeLineText(const BGLayerInfo &bg, const size_t l, u8 *row8, u16 *row16)
{
	const u32 y = (l + bg.yOffset) & (bg.size.height - 1);
	const u32 tileRow = y >> 3;
	u32 map = bg.tileMapAddress + (tileRow & 31) * 64;
	if (tileRow > 31)
		map += ADDRESS_STEP_512B << bg.BGnCNT.ScreenSize;
	const u16 *half[2];
	half[0] = (const u16 *)MMU_gpu_map(map);
	half[1] = (bg.size.width > 256) ? (const u16 *)MMU_gpu_map(map + ADDRESS_STEP_2KB) : half[0];
	u32 column = bg.xOffset >> 3;
	const u32 fine = y & 7;

	if (bg.BGnCNT.PaletteMode == PaletteMode_16x16) {
		u32 *out = (u32 *)row8;
		for (int i = 0; i < 33; i++, column++, out += 2) {
			const u32 entry = LE_TO_LOCAL_16(half[(column >> 5) & 1][column & 31]);
			u32 w = *(const u32 *)MMU_gpu_map(bg.tileEntryAddress + (entry & 0x3FF) * 0x20 + (((entry & 0x800) ? 7 - fine : fine) << 2));
			if (w == 0) {
				out[0] = out[1] = 0;
				continue;
			}
			if (entry & 0x400) {
				w = __builtin_bswap32(w);
				w = ((w & 0x0F0F0F0F) << 4) | ((w >> 4) & 0x0F0F0F0F);
			}
			const u32 high = (entry >> 12) << 4;
			out[0] = Ge2dAddPalette(Ge2dSpread(w & 0xFFFF), high);
			out[1] = Ge2dAddPalette(Ge2dSpread(w >> 16), high);
		}
		return;
	}

	const u16 *extended = row16 ? *bg.extPalette : NULL;
	u32 *out = (u32 *)row8;
	for (int i = 0; i < 33; i++, column++) {
		const u32 entry = LE_TO_LOCAL_16(half[(column >> 5) & 1][column & 31]);
		const u32 *src = (const u32 *)MMU_gpu_map(bg.tileEntryAddress + (entry & 0x3FF) * 0x40 + (((entry & 0x800) ? 7 - fine : fine) << 3));
		u32 a = src[0], b = src[1];
		if (entry & 0x400) {
			const u32 swapped = __builtin_bswap32(b);
			b = __builtin_bswap32(a);
			a = swapped;
		}
		if (!row16) {
			*out++ = a;
			*out++ = b;
			continue;
		}
		const u16 *palette = extended + ((entry >> 12) << 8);
		for (int x = 0; x < 4; x++, a >>= 8, b >>= 8) {
			row16[x] = (a & 0xFF) ? (LE_TO_LOCAL_16(palette[a & 0xFF]) | 0x8000) : 0;
			row16[x + 4] = (b & 0xFF) ? (LE_TO_LOCAL_16(palette[b & 0xFF]) | 0x8000) : 0;
		}
		row16 += 8;
	}
}

// A text background that uses the plain palette. Its rows are kept by map line, so a
// picture that only scrolls up or down is not read again.
bool GPUEngineBase::_GeTextRow(const int i, const size_t l)
{
	const Ge2dDirty &d = g_ge2dDirty;
	const BGLayerInfo &bg = this->_BGLayer[i];
	const int engine = this->_engineID;
	Ge2dLayer &layer = s_lineState[engine].background[i];
	const u32 y = (l + bg.yOffset) & (bg.size.height - 1);
	const u32 control = bg.BGnCNT.value;

	Ge2dSource &source = s_bgSource[engine][i];
	if (d.vram > source.clock || source.map != bg.tileMapAddress || source.tiles != bg.tileEntryAddress || source.control != control) {
		source.map = bg.tileMapAddress;
		source.tiles = bg.tileEntryAddress;
		source.control = control;
		source.clock = d.clock;
		source.stamp = std::max(Ge2dNewest(bg.tileMapAddress, 0x2000), Ge2dNewest(bg.tileEntryAddress, 0x10000));
	}

	// Both bases are aligned, so the low bits are free for the column and the line.
	const u32 map = bg.tileMapAddress | (bg.xOffset >> 3);
	const u32 tiles = bg.tileEntryAddress | y;
	Ge2dRowKey &key = s_rowKey[engine][i][y & 255];
	layer.scroll = 1;
	layer.up = y - l;
	if (key.map == map && key.tiles == tiles && key.control == control && source.stamp <= key.clock) {
		key.frame = d.frame;
		return true;
	}
	// Drawing happens after the last line, so a row in use has to stay as it is.
	u8 *row = (key.frame == d.frame) ? NULL : ge2d_scroll_row(engine, i, y & 255);
	if (row) {
		key.map = map;
		key.tiles = tiles;
		key.control = control;
		key.clock = d.clock;
		key.frame = d.frame;
		// Padding, never drawn. PPSSPP keeps its copy of a texture when only a pixel
		// or two change; this makes every new row look new.
		*(u32 *)(row + GE2D_STRIDE - 4) = d.clock * 2654435761u;
	} else {
		layer.scroll = layer.up = 0;
		row = ge2d_row8(engine, i, l);
		if (!row)
			return false;
	}
	this->_GeLineText(bg, l, row, NULL);
	return true;
}

// Sprites. Returns false when the CPU has to draw the line. direct: the rows hold
// colors instead of palette indices. used: one bit per priority * 2 + see-through.
bool GPUEngineBase::_GeLineSprites(GPUEngineCompositorInfo &compInfo, u32 &used, bool &direct)
{
	const GPUEngineRenderState &rs = compInfo.renderState;
	const IOREG_DISPCNT &DISPCNT = this->_IORegisterMap->DISPCNT;
	const size_t l = compInfo.line.indexNative;
	const int engine = this->_engineID;
	const Ge2dDirty &d = g_ge2dDirty;
	Ge2dSprites &sprites = s_sprites[engine];
	used = 0;
	direct = false;

	if (!sprites.ready || d.oam[engine] > sprites.oamClock) {
		sprites.oamClock = d.clock;
		const u32 *oam = (const u32 *)this->_oamList;
		for (int i = 0; i < 128; i++, oam += 2) {
			const u32 now[2] = { oam[0], oam[1] & 0xFFFF };
			u32 *old = sprites.attr[i];
			if (sprites.ready && now[0] == old[0] && now[1] == old[1])
				continue;
			const u32 bit = 1u << (i & 31);
			for (int pass = sprites.ready ? 0 : 1; pass < 2; pass++) {
				const u32 a = pass ? now[0] : old[0];
				if ((a & 0x300) == 0x200)
					continue;
				const SpriteSize size = GPUEngineBase::_sprSizeTab[a >> 30][(a >> 14) & 3];
				const u32 rows = ((a & 0x300) == 0x300) ? size.height * 2 : size.height;
				for (u32 k = 0; k < rows; k++) {
					const u32 line = (a + k) & 0xFF;
					if (line >= GPU_FRAMEBUFFER_NATIVE_HEIGHT)
						continue;
					sprites.changed[line] = d.clock;
					if (pass)
						sprites.onLine[line][i >> 5] |= bit;
					else
						sprites.onLine[line][i >> 5] &= ~bit;
				}
			}
			old[0] = now[0];
			old[1] = now[1];
		}
		sprites.ready = true;
	}
	const u32 *onLine = sprites.onLine[l];
	if (!(onLine[0] | onLine[1] | onLine[2] | onLine[3]))
		return true;
	if (sprites.control != DISPCNT.value) {
		sprites.control = DISPCNT.value;
		sprites.controlClock = d.clock;
	}
	if (d.vram > sprites.sourceClock) {
		sprites.sourceClock = d.clock;
		sprites.source = Ge2dNewest(this->_sprMem, 17 << 14);
	}
	const u32 newest = std::max(sprites.changed[l], std::max(sprites.controlClock, sprites.source));
	if (sprites.read[l] && newest <= sprites.read[l] && !rs.isOBJMosaicSet) {
		used = sprites.used[l];
		return true;
	}
	sprites.read[l] = 0;

	const bool flat = rs.spriteRenderMode == SpriteRenderMode_Sprite2D;
	bool cleared = false;
	for (int w = 0; w < 4 && !direct; w++) {
		for (u32 left = onLine[w]; left; left &= left - 1) {
			const int i = w * 32 + __builtin_ctz(left);
			const u32 a0 = sprites.attr[i][0] & 0xFFFF;
			const u32 mode = (a0 >> 10) & 3;
			if (mode == OBJMode_Window)
				continue; // the caller does not come here while sprite windows are on
			if (mode == OBJMode_Bitmap || ((a0 & 0x1000) && rs.isOBJMosaicSet))
				return false;
			const bool wide = (a0 & 0x2000) != 0;
			if ((a0 & 0x100) || (wide && DISPCNT.ExOBJPalette_Enable)) {
				direct = true;
				break;
			}

			OAMAttributes info = this->_oamList[i];
			info.attr[1] = LOCAL_TO_LE_16(info.attr[1]);
			info.attr[2] = LOCAL_TO_LE_16(info.attr[2]);
			SpriteSize sprSize;
			s32 frameX, frameY, x, y, length, step;
			if (!this->_ComputeSpriteVars(compInfo, info, sprSize, frameX, frameY, x, y, length, step))
				continue;
			if (!cleared) {
				cleared = true;
				memset(s_objIndex, 0, sizeof(s_objIndex));
				memset(s_objInfo, 0xFF, sizeof(s_objInfo));
			}
			const u32 rank = info.Priority * 2;
			const u8 tag = rank | (mode == OBJMode_Transparent ? 1 : 0);
			const u32 shift = wide ? 3 : 2; // bytes in a tile row
			const u32 high = wide ? 0 : info.PaletteIndex << 4;
			const u32 base = this->_sprMem + ((y & 7) << shift) +
				(flat ? (info.TileIndex << 5) + ((y >> 3) << 10)
				      : (info.TileIndex << rs.spriteBoundary) + (((y >> 3) * sprSize.width) << shift));
			u8 *index = s_objIndex + frameX;
			u8 *seen = s_objInfo + frameX;
			used |= 1 << tag;

			while (length > 0) {
				const u32 *src = (const u32 *)MMU_gpu_map(base + ((x & ~7) << shift));
				s32 inTile = x & 7;
				const s32 n = std::min<s32>(length, (step > 0) ? 8 - inTile : inTile + 1);
				if (src[0] | (wide ? src[1] : 0)) {
					for (s32 k = 0; k < n; k++, inTile += step) {
						const u32 color = wide ? ((const u8 *)src)[inTile] : (src[0] >> (inTile * 4)) & 0xF;
						if (color && rank < (seen[k] & 0xFEu)) {
							index[k] = high | color;
							seen[k] = tag;
						}
					}
				}
				index += n;
				seen += n;
				x += (step > 0) ? n : -n;
				length -= n;
			}
		}
	}

	if (direct) {
		// Rotated sprites and extended palettes go through the core's sprite code.
		this->GeResetLine(l);
		memset_u16_fast<GPU_FRAMEBUFFER_NATIVE_WIDTH>(this->_sprColor, rs.backdropColor16);
		this->_vramBlockOBJAddress = 0;
		this->_SpriteRender<false>(compInfo, this->_sprColor, this->_sprAlpha[l], this->_sprType[l], this->_sprPrio[l]);
		used = 0;
		for (size_t x = 0; x < GPU_FRAMEBUFFER_NATIVE_WIDTH; x++) {
			const u8 prio = this->_sprPrio[l][x];
			if (prio >= NB_PRIORITIES) {
				s_objInfo[x] = 0xFF;
				continue;
			}
			if (this->_sprType[l][x] == OBJMode_Bitmap)
				return false;
			s_objInfo[x] = prio * 2 + (this->_sprType[l][x] == OBJMode_Transparent ? 1 : 0);
			used |= 1 << s_objInfo[x];
		}
	}

	for (u32 tag = 0; tag < 8; tag++) {
		if (!(used & (1 << tag)))
			continue;
		const int plane = ((tag & 1) ? GE2D_PLANE_OBJ_BLEND : GE2D_PLANE_OBJ) + (tag >> 1);
		if (direct) {
			u16 *out = ge2d_row16(engine, plane, l);
			if (!out)
				return false;
			for (size_t x = 0; x < GPU_FRAMEBUFFER_NATIVE_WIDTH; x++)
				out[x] = (s_objInfo[x] == tag) ? (this->_sprColor[x] | 0x8000) : 0;
			continue;
		}
		u8 *out = ge2d_row8(engine, plane, l);
		if (!out)
			return false;
		*(u32 *)(out + GE2D_STRIDE - 4) = d.clock * 2654435761u; // see _GeTextRow()
		if (used == (1u << tag)) {
			memcpy(out, s_objIndex, GPU_FRAMEBUFFER_NATIVE_WIDTH);
		} else {
			for (size_t x = 0; x < GPU_FRAMEBUFFER_NATIVE_WIDTH; x++)
				out[x] = (s_objInfo[x] == tag) ? s_objIndex[x] : 0;
		}
	}
	if (!direct) {
		sprites.read[l] = d.clock;
		sprites.used[l] = used;
	}
	return true;
}

// Works out everything that follows from the registers. False: the CPU draws the line.
bool GPUEngineBase::_GeSetupLayers(const size_t l)
{
	GPUEngineCompositorInfo &compInfo = this->_currentCompositorInfo[l];
	const GPUEngineRenderState &rs = compInfo.renderState;
	const int engine = this->_engineID;
	Ge2dLine &c = s_lineState[engine];
	if (this->IsForceBlankSet() || rs.displayOutputMode != GPUDisplayMode_Normal)
		return false;
	if (rs.isAnyWindowEnabled && rs.windowState.WINOBJ_ENABLED)
		return false;

	memset(c.background, 0, sizeof(c.background));
	c.shown = 0;
	c.uses3d = false;
	c.plain = true;
	for (int i = 0; i < 4; i++) {
		const BGLayerInfo &bg = this->_BGLayer[i];
		if (!this->_isBGLayerShown[i] || !bg.isVisible)
			continue;
		Ge2dLayer &layer = c.background[i];
		layer.id = layer.plane = i;
		if (i == 0 && engine == GPUEngineID_Main && ((GPUEngineA *)this)->WillRender3DLayer()) {
			if (CurrentRenderer->GetRenderID() == RENDERID_NULL)
				continue;
			if (CurrentRenderer->GetRenderID() != PSPNDS_3D_GE)
				return false;
			c.uses3d = true;
			c.picture3d = Ge2dPicture3d();
			if (!c.picture3d)
				continue;
			layer.kind = Ge2dLayer::LAYER_3D;
			layer.blend = c.picture3d > 1;
			layer.shift = (bg.xOffset < 256) ? bg.xOffset : bg.xOffset - 512;
			c.shown |= 1 << i;
			continue;
		}
		if (bg.isMosaic && rs.isBGMosaicSet)
			return false;
		switch (bg.baseType) {
		case BGType_Text:
			layer.kind = (bg.BGnCNT.PaletteMode != PaletteMode_16x16 && this->_IORegisterMap->DISPCNT.ExBGxPalette_Enable) ? Ge2dLayer::DIRECT : Ge2dLayer::PALETTE;
			layer.shift = bg.xOffset & 7;
			break;
		case BGType_Affine:
		case BGType_Large8bpp:
			c.plain = false;
			layer.kind = Ge2dLayer::PALETTE;
			break;
		case BGType_AffineExt:
			c.plain = false;
			layer.kind = (bg.type == BGType_AffineExt_256x1) ? Ge2dLayer::PALETTE : Ge2dLayer::DIRECT;
			break;
		default:
			continue;
		}
		c.shown |= 1 << i;
	}

	Ge2dState &state = c.state;
	memset(&state, 0, sizeof(state));
	state.display = this->_targetDisplay->GetDisplayID();
	state.target1 = Ge2dMask(rs.srcEffectEnable, 6);
	state.target2 = Ge2dMask(rs.dstBlendEnable, 6);
	state.effect = rs.colorEffect;
	state.eva = rs.blendEVA;
	state.evb = rs.blendEVB;
	state.evy = rs.blendEVY;
	if (rs.masterBrightnessIntensity && (rs.masterBrightnessMode == GPUMasterBrightMode_Up || rs.masterBrightnessMode == GPUMasterBrightMode_Down)) {
		state.masterMode = rs.masterBrightnessMode;
		state.master = std::min<int>(rs.masterBrightnessIntensity, 16);
	}
	if (rs.isAnyWindowEnabled) {
		state.windows = 1 | (this->_IsWindowInsideVerticalRange<0>(compInfo) ? 2 : 0) | (this->_IsWindowInsideVerticalRange<1>(compInfo) ? 4 : 0);
		state.winMask[0] = Ge2dMask(rs.WIN0_enable, 6);
		state.winMask[1] = Ge2dMask(rs.WIN1_enable, 6);
		state.winMask[2] = Ge2dMask(rs.WINOUT_enable, 6);
		if (state.windows & 2) {
			state.winLeft[0] = this->_IORegisterMap->WIN0H.Left;
			state.winRight[0] = this->_IORegisterMap->WIN0H.Right;
		}
		if (state.windows & 4) {
			state.winLeft[1] = this->_IORegisterMap->WIN1H.Left;
			state.winRight[1] = this->_IORegisterMap->WIN1H.Right;
		}
	}
	return true;
}

// Most lines of most frames show just what they showed in the frame before. When nothing
// that this engine draws from was written since this line and the one above were read then,
// and it was the same as the one above, it is the same again. Its rows are still in place.
bool GPUEngineBase::GeRepeatLine(const size_t l)
{
	const Ge2dDirty &d = g_ge2dDirty;
	const int engine = this->_engineID;
	Ge2dLine &c = s_lineState[engine];
	const Ge2dSteady &steady = s_steady[engine][l];
	if (!l || !c.ok || c.frame != d.frame || c.line + 1 != l || !steady.repeat || !steady.clock || !c.plain || d.remapped || !pspnds_ge2d_repeat)
		return false;
	const u32 newest = std::max(std::max(std::max(d.regs, d.vram), d.oam[engine]), std::max(d.palette[engine * 2], d.palette[engine * 2 + 1]));
	if (newest > c.before || newest > steady.clock || (c.uses3d && c.picture3d != Ge2dPicture3d()))
		return false;
	for (int i = 0; i < 4; i++) {
		const Ge2dLayer &layer = c.background[i];
		if (!(c.shown & (1 << i)) || !layer.scroll)
			continue;
		const BGLayerInfo &bg = this->_BGLayer[i];
		const u32 y = l + layer.up;
		Ge2dRowKey &key = s_rowKey[engine][i][y & 255];
		if (key.map != (bg.tileMapAddress | (bg.xOffset >> 3)) || key.tiles != (bg.tileEntryAddress | y))
			return false;
		key.frame = d.frame; // still in use
	}
	c.line = l;
	c.before = steady.clock;
	ge2d_repeat_line(engine, l);
	return true;
}

// Stores a line for the GE. False means the CPU has to draw it; nothing the CPU
// path depends on has changed then.
bool GPUEngineBase::GeGatherLine(const size_t l)
{
	Ge2dDirty &d = g_ge2dDirty;
	GPUEngineCompositorInfo &compInfo = this->_currentCompositorInfo[l];
	GPUEngineRenderState &rs = compInfo.renderState;
	const int engine = this->_engineID;
	Ge2dLine &c = s_lineState[engine];
	if (d.remapped)
		Ge2dCheckMapping();
	Ge2dSteady &steady = s_steady[engine][l];
	const u32 before = steady.clock;
	steady.clock = 0;
	if (c.frame != d.frame) {
		c.frame = d.frame;
		c.ok = false;
		c.palette[0] = c.palette[1] = -1;
	}

	// Without register writes, a line is set up like the one before. Windows start and
	// stop at given lines, and the 3D picture can be taken away during the frame.
	bool same = c.ok && c.line + 1 == l && d.regs <= c.clock && !c.state.windows &&
		(!c.uses3d || c.picture3d == Ge2dPicture3d());
	c.ok = false;
	if (engine == GPUEngineID_Main && ((GPUEngineA *)this)->WillDisplayCapture(l))
		return false;
	if (!same) {
		if (!this->_GeSetupLayers(l))
			return false;
		c.clock = d.clock;
	}
	const u16 backdrop = rs.workingBackdropColor16 & 0x7FFF;
	if (c.state.backdrop != backdrop) {
		c.state.backdrop = backdrop;
		same = false;
	}

	void *rows[4] = {};
	for (int i = 0; i < 4; i++) {
		Ge2dLayer &layer = c.background[i];
		if (!(c.shown & (1 << i)) || layer.kind == Ge2dLayer::LAYER_3D)
			continue;
		if (layer.kind == Ge2dLayer::DIRECT) {
			rows[i] = ge2d_row16(engine, i, l);
			if (!rows[i])
				return false;
			continue;
		}
		const Ge2dLayer before = layer;
		layer.palette = Ge2dPalette(c, engine, 0, this->_paletteBG);
		if (layer.palette < 0)
			return false;
		if (this->_BGLayer[i].baseType == BGType_Text) {
			if (!this->_GeTextRow(i, l))
				return false;
		} else {
			rows[i] = ge2d_row8(engine, i, l);
			if (!rows[i])
				return false;
		}
		if (before.palette != layer.palette || before.scroll != layer.scroll || before.up != layer.up)
			same = false;
	}

	u32 objUsed = 0;
	bool objDirect = false;
	const int oldObjPalette = c.palette[1];
	if (this->_isBGLayerShown[GPULayerID_OBJ]) {
		if (!this->_GeLineSprites(compInfo, objUsed, objDirect))
			return false;
		if (objUsed && !objDirect && Ge2dPalette(c, engine, 1, this->_paletteOBJ) < 0)
			return false;
	}
	if (objUsed != c.objUsed || objDirect != c.objDirect || c.palette[1] != oldObjPalette)
		same = false;
	c.objUsed = objUsed;
	c.objDirect = objDirect;

	// From here on the line belongs to the GE.
	for (int i = 0; i < 4; i++) {
		if (!rows[i])
			continue;
		BGLayerInfo &bg = this->_BGLayer[i];
		Ge2dDirectKey &key = s_directKey[engine][i][l];
		if (bg.baseType == BGType_Text) {
			const u32 y = (l + bg.yOffset) & (bg.size.height - 1);
			const u16 *palette = *bg.extPalette;
			const u32 at = (u32)((const u8 *)palette - MMU.ARM9_LCD);
			const u32 map = bg.tileMapAddress | bg.xOffset;
			const u32 tiles = bg.tileEntryAddress | y;
			const u32 stamp = std::max(std::max(Ge2dNewest(bg.tileMapAddress, 0x2000), Ge2dNewest(bg.tileEntryAddress, 0x10000)),
				(at < sizeof(MMU.ARM9_LCD)) ? d.page[(at >> 14) & (GE2D_VRAM_PAGES - 1)] : 0);
			if (pspnds_ge2d_keep_direct && key.map == map && key.tiles == tiles && key.control == bg.BGnCNT.value && key.palette == palette && key.clock && stamp <= key.clock)
				continue;
			key.map = map; key.tiles = tiles; key.control = bg.BGnCNT.value; key.palette = palette; key.clock = d.clock;
			this->_GeLineText(bg, l, NULL, (u16 *)rows[i]);
			*(u32 *)((u16 *)rows[i] + GE2D_STRIDE - 2) = d.clock * 2654435761u; // see _GeTextRow()
			continue;
		}
		key.clock = 0;
		rs.selectedLayerID = (GPULayerID)i;
		rs.selectedBGLayer = &bg;
		memset(this->_deferredIndexNative, 0, GPU_FRAMEBUFFER_NATIVE_WIDTH);
		bool customVRAM = false;
		if (bg.baseType == BGType_Affine)
			this->_LineRot<GPUCompositorMode_Copy, NDSColorFormat_BGR555_Rev, false, false, true>(compInfo);
		else
			this->_LineExtRot<GPUCompositorMode_Copy, NDSColorFormat_BGR555_Rev, false, false, true>(compInfo, customVRAM);
		if (c.background[i].kind == Ge2dLayer::DIRECT) {
			u16 *out = (u16 *)rows[i];
			for (size_t x = 0; x < GPU_FRAMEBUFFER_NATIVE_WIDTH; x++)
				out[x] = this->_deferredIndexNative[x] ? (this->_deferredColorNative[x] | 0x8000) : 0;
		} else {
			memcpy(rows[i], this->_deferredIndexNative, GPU_FRAMEBUFFER_NATIVE_WIDTH);
		}
	}

	c.ok = true;
	c.line = l;
	c.before = before;
	steady.clock = d.clock;
	steady.repeat = same;
	if (same) {
		ge2d_repeat_line(engine, l);
		return true;
	}
	Ge2dState &state = c.state;
	state.layerCount = 0;
	memset(state.layer, 0, sizeof(state.layer));
	for (int prio = NB_PRIORITIES - 1; prio >= 0; prio--) {
		const itemsForPriority_t &item = this->_itemsForPriority[prio];
		for (int i = 0; i < item.nbBGs; i++) {
			if (c.shown & (1 << item.BGs[i]))
				state.layer[state.layerCount++] = c.background[item.BGs[i]];
		}
		for (int blend = 0; blend < 2; blend++) {
			if (!(objUsed & (1 << (prio * 2 + blend))))
				continue;
			Ge2dLayer &layer = state.layer[state.layerCount++];
			layer.kind = objDirect ? Ge2dLayer::DIRECT : Ge2dLayer::PALETTE;
			layer.plane = (blend ? GE2D_PLANE_OBJ_BLEND : GE2D_PLANE_OBJ) + prio;
			layer.id = GE2D_ID_OBJ;
			layer.blend = blend;
			layer.palette = objDirect ? 0 : c.palette[1];
		}
	}
	ge2d_line(engine, l, state);
	return true;
}
