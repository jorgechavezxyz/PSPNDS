// DS 3D on the PSP graphics chip (GE).
//
// The core has already transformed, clipped, culled and sorted the polygons, so
// the GE only fills them. The picture stays in VRAM, where ge_render2d reads it.
// ge3d_fetch() copies it to main RAM for lines the CPU composites.
//
// Color: 8 bits per channel in VRAM. The CPU compositor wants 6-bit color and
// 5-bit alpha (RGBA6665), so the copy is converted.
//
// Alpha: the GE never writes a fragment's alpha. The alpha byte of the target is
// its stencil buffer, so stencil "replace" writes the DS alpha into bits 3-7.
// Bit 0 says the pixel holds something and bit 1 marks DS shadow volumes.
//
// Perspective: vertices are sent in screen space, which keeps depth linear on
// screen like the DS. Textures still need perspective, so the vertex normal
// carries (s/w, t/w, 1/w) and the GE's projective texture mapping divides.

// The PSP SDK and DeSmuME both define u32 and friends, with different types.
#define u8 psp_u8
#define u16 psp_u16
#define u32 psp_u32
#define u64 psp_u64
#define s8 psp_s8
#define s16 psp_s16
#define s32 psp_s32
#define s64 psp_s64
#include <pspgu.h>
#include <pspkernel.h>
#undef u8
#undef u16
#undef u32
#undef u64
#undef s8
#undef s16
#undef s32
#undef s64

#include "ge_render3d.h"
#include "gu_display.h"
#include "MMU.h"
#include "rasterize.h"

#include <algorithm>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {

const int kWidth = GPU_FRAMEBUFFER_NATIVE_WIDTH;
const int kHeight = GPU_FRAMEBUFFER_NATIVE_HEIGHT;

const unsigned kColorOffset = VRAM_3D_COLOR;
const unsigned kDepthOffset = VRAM_3D_DEPTH;
const unsigned kVramUncached = 0x44000000;

const int kUsedBit = 0x01;
const int kShadowBit = 0x02;
// What a pixel of this 5-bit alpha holds in the alpha byte.
inline int StencilAlpha(int alpha) { return (alpha << 3) | 4 | kUsedBit; }

const size_t kListWords = 32 * 1024;
const size_t kListReserve = 1024;

// Every pixel must be nearer than the clear depth, so stay inside the range.
const float kDepthNear = 0.002f;
const float kDepthFar = 0.996f;

const size_t kTextureCacheBytes = 3 * 1024 * 1024;

struct GeVertex {
	float u, v;
	u32 color;
	float nx, ny, nz;
	float x, y, z;
};
const int kVertexFormat = GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_NORMAL_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_3D;

struct ClearVertex {
	u32 color;
	s16 x, y, z, pad;
};

struct ImageVertex {
	u16 u, v;
	s16 x, y, z;
};

u32 __attribute__((aligned(64))) s_list[kListWords];

inline u32 alpha5to8(u32 a) { return (a << 3) | (a >> 2); }
// 6-bit channels to 8 bits, all three at once. Drops the alpha.
inline u32 Widen6(u32 c)
{
	c &= 0x003F3F3F;
	return (c << 2) | ((c >> 4) & 0x00030303);
}
inline u32 Color555To888(u16 c) { return Widen6(COLOR555TO6665(c & 0x7FFF, 0)); }

// The last picture: what it holds and where its copy goes.
u32 *s_ramCopy = NULL;
bool s_inVram = false;
bool s_copyStale = false;
bool s_seeThrough = false;

// SoftRasterizer rounds edges up to the next whole pixel. Flat rectangles do the
// same here. Other shapes only round up to the GE's 1/16 pixel.
inline float SnapUp(s32 fixed16, bool wholePixel)
{
	if (wholePixel)
		return (float)((fixed16 + 65535) >> 16);
	return (float)((fixed16 + 4095) >> 12) * (1.0f / 16.0f);
}

bool IsFlatRectangle(const CPoly &poly)
{
	if ((int)poly.type != 4)
		return false;
	const NDSVertex *v = poly.vtx;
	const bool a = v[0].position.x == v[1].position.x && v[2].position.x == v[3].position.x &&
		v[1].position.y == v[2].position.y && v[3].position.y == v[0].position.y;
	const bool b = v[0].position.y == v[1].position.y && v[2].position.y == v[3].position.y &&
		v[1].position.x == v[2].position.x && v[3].position.x == v[0].position.x;
	return a || b;
}

// The DS computes ((t + 1) * (c + 1) - 1) / 64, which rounds higher than the GE
// does. The extra 2 makes up for most of that on brighter colors.
inline u32 color6to8(u32 c) { return c ? std::min<u32>(c * 4 + 3 + (c >= 32 ? 2 : 0), 255) : 0; }

// Moves texture coordinates by as much as SnapUp moved the corners.
void FollowSnap(const CPoly &poly, GeVertex *corner)
{
	const NDSVertex *in = poly.vtx;
	const float k = 1.0f / 65536.0f;
	const float ax = (in[1].position.x - in[0].position.x) * k, ay = (in[1].position.y - in[0].position.y) * k;
	const float bx = (in[2].position.x - in[0].position.x) * k, by = (in[2].position.y - in[0].position.y) * k;
	const float area = ax * by - bx * ay;
	if (area == 0.0f)
		return;
	const float au = corner[1].u - corner[0].u, av = corner[1].v - corner[0].v;
	const float bu = corner[2].u - corner[0].u, bv = corner[2].v - corner[0].v;
	const float ux = (au * by - bu * ay) / area, uy = (bu * ax - au * bx) / area;
	const float vx = (av * by - bv * ay) / area, vy = (bv * ax - av * bx) / area;
	for (int j = 0; j < 4; j++) {
		const float dx = corner[j].x - in[j].position.x * k;
		const float dy = corner[j].y - in[j].position.y * k;
		corner[j].u += ux * dx + uy * dy;
		corner[j].v += vx * dx + vy * dy;
	}
}

class GeTexture : public Render3DTexture
{
public:
	GeTexture(TEXIMAGE_PARAM attributes, u32 palette);
	virtual ~GeTexture();

	void LoadImage();
	// Uploads the image for this wrap mode. False if there is nothing to sample.
	bool Bind(const TEXIMAGE_PARAM &param);

private:
	struct Image {
		u8 *data;
		int width, height, stride; // stride in texels
	};

	void FreeImages();
	bool Build(Image &image, bool mirrorS, bool mirrorT);

	Image _images[4]; // bit 0: mirrored across S, bit 1: mirrored across T
	u32 *_direct;     // decoded texels, for the formats without a palette
	u32 *_clut;
	int _clutSize;
};

GeTexture::GeTexture(TEXIMAGE_PARAM attributes, u32 palette)
	: Render3DTexture(attributes, palette), _direct(NULL), _clut(NULL), _clutSize(0)
{
	memset(_images, 0, sizeof(_images));
	_cacheSize = GetUnpackSizeUsingFormat(TexFormat_15bpp);
	if (_packFormat != TEXMODE_4X4 && _packFormat != TEXMODE_16BPP)
		_cacheSize /= 4;
}

GeTexture::~GeTexture()
{
	FreeImages();
	free_aligned(_clut);
}

void GeTexture::FreeImages()
{
	for (int i = 0; i < 4; i++)
		free_aligned(_images[i].data);
	memset(_images, 0, sizeof(_images));
	free_aligned(_direct);
	_direct = NULL;
}

void GeTexture::LoadImage()
{
	FreeImages();
	_isLoadNeeded = false;

	int entries = 0;
	switch (_packFormat) {
	case TEXMODE_I2: entries = 4; break;
	case TEXMODE_I4: entries = 16; break;
	case TEXMODE_I8:
	case TEXMODE_A3I5:
	case TEXMODE_A5I3: entries = 256; break;
	default: break;
	}

	if (entries == 0) {
		_direct = (u32 *)malloc_alignedCacheLine(_sizeS * _sizeT * sizeof(u32));
		if (!_direct)
			return;
		Unpack<TexFormat_15bpp>(_direct);
		for (u32 i = 0; i < _sizeS * _sizeT; i++)
			_direct[i] = Widen6(_direct[i]) | (alpha5to8(_direct[i] >> 24) << 24);
		return;
	}

	if (!_clut)
		_clut = (u32 *)malloc_alignedCacheLine(256 * sizeof(u32));
	if (!_clut)
		return;
	memset(_clut, 0, 256 * sizeof(u32));
	_clutSize = std::max(entries, 8);
	for (int i = 0; i < entries; i++) {
		int index = i;
		u32 alpha = 0xFF;
		if (_packFormat == TEXMODE_A3I5) {
			const u32 a = i >> 5;
			index = i & 0x1F;
			alpha = alpha5to8((a << 2) + (a >> 1));
		} else if (_packFormat == TEXMODE_A5I3) {
			index = i & 7;
			alpha = alpha5to8(i >> 3);
		} else if (i == 0 && _isPalZeroTransparent) {
			alpha = 0;
		}
		_clut[i] = Color555To888(_paletteColorTable[index]) | (alpha << 24);
	}
	sceKernelDcacheWritebackRange(_clut, 256 * sizeof(u32));
}

// Writes the image in the GE's swizzled order: 16-byte by 8-row tiles.
bool GeTexture::Build(Image &image, bool mirrorS, bool mirrorT)
{
	const int texelBytes = _direct ? 4 : 1;
	// The GE stops at 512 texels, so larger textures lose every other texel.
	const int skipS = (_sizeS > 512) ? 2 : 1;
	const int skipT = (_sizeT > 512) ? 2 : 1;
	const int baseW = _sizeS / skipS;
	const int baseH = _sizeT / skipT;
	const int width = (mirrorS && baseW <= 256) ? baseW * 2 : baseW;
	const int height = (mirrorT && baseH <= 256) ? baseH * 2 : baseH;
	const int strideBytes = std::max(16, width * texelBytes);
	const size_t size = (size_t)strideBytes * height;

	u8 *out = (u8 *)malloc_alignedCacheLine(size);
	if (!out)
		return false;

	u8 line[512 * 4] __attribute__((aligned(16)));
	memset(line, 0, sizeof(line));
	for (int y = 0; y < height; y++) {
		const int row = ((y < baseH) ? y : height - 1 - y) * skipT;
		if (_direct) {
			const u32 *src = _direct + row * _sizeS;
			u32 *dst = (u32 *)line;
			for (int x = 0; x < baseW; x++)
				dst[x] = src[x * skipS];
			for (int x = baseW; x < width; x++)
				dst[x] = dst[width - 1 - x];
		} else {
			const u32 first = row * _sizeS;
			for (int x = 0; x < baseW; x++) {
				const u32 i = first + x * skipS;
				if (_packFormat == TEXMODE_I2)
					line[x] = (_packData[i >> 2] >> ((i & 3) * 2)) & 3;
				else if (_packFormat == TEXMODE_I4)
					line[x] = (_packData[i >> 1] >> ((i & 1) * 4)) & 0xF;
				else
					line[x] = _packData[i];
			}
			for (int x = baseW; x < width; x++)
				line[x] = line[width - 1 - x];
		}
		const u32 *from = (const u32 *)line;
		u8 *tile = out + (size_t)(y & ~7) * strideBytes + (y & 7) * 16;
		for (int b = 0; b < strideBytes; b += 16, tile += 128, from += 4) {
			u32 *to = (u32 *)tile;
			to[0] = from[0];
			to[1] = from[1];
			to[2] = from[2];
			to[3] = from[3];
		}
	}
	sceKernelDcacheWritebackRange(out, size);

	image.data = out;
	image.width = width;
	image.height = height;
	image.stride = strideBytes / texelBytes;
	return true;
}

bool GeTexture::Bind(const TEXIMAGE_PARAM &param)
{
	if (!_direct && !_clut)
		return false;
	const bool mirrorS = param.RepeatS_Enable && param.MirroredRepeatS_Enable;
	const bool mirrorT = param.RepeatT_Enable && param.MirroredRepeatT_Enable;
	Image &image = _images[(mirrorS ? 1 : 0) | (mirrorT ? 2 : 0)];
	if (!image.data && !Build(image, mirrorS, mirrorT))
		return false;

	if (_direct) {
		sceGuTexMode(GU_PSM_8888, 0, 0, GU_TRUE);
	} else {
		sceGuClutMode(GU_PSM_8888, 0, 0xFF, 0);
		sceGuClutLoad(_clutSize / 8, _clut);
		sceGuTexMode(GU_PSM_T8, 0, 0, GU_TRUE);
	}
	sceGuTexImage(0, image.width, image.height, image.stride, image.data);
	sceGuTexWrap(param.RepeatS_Enable ? GU_REPEAT : GU_CLAMP, param.RepeatT_Enable ? GU_REPEAT : GU_CLAMP);
	// Coordinates are in units of the DS texture. A mirrored image is two wide.
	const float scaleS = (mirrorS && _sizeS <= 256) ? 0.5f : 1.0f;
	const float scaleT = (mirrorT && _sizeT <= 256) ? 0.5f : 1.0f;
	sceGuTexScale(scaleS, scaleT);
	ScePspFMatrix4 matrix;
	memset(&matrix, 0, sizeof(matrix));
	matrix.x.x = scaleS;
	matrix.y.y = scaleT;
	matrix.z.z = 1.0f;
	matrix.w.w = 1.0f;
	sceGuSetMatrix(GU_TEXTURE, &matrix);
	return true;
}

class GeRenderer : public Render3D
{
public:
	GeRenderer();
	virtual ~GeRenderer();

	virtual ClipperMode GetPreferredPolygonClippingMode() const { return ClipperMode_Full; }
	virtual Render3DError Render(const GFX3D_State &state, const GFX3D_GeometryList &list);
	virtual Render3DError Reset();
	virtual Render3DError RenderPowerOff();

private:
	struct Batch {
		POLYGON_ATTR attr;
		TEXIMAGE_PARAM tex;
		GeTexture *texture; // NULL when untextured
		bool perspective;
		int count;
	};

	void SetDepthRange(const GFX3D_State &state, const GFX3D_GeometryList &list);
	float VertexDepth(const NDSVertex &vtx) const;
	float MapDepth(float depth) const;
	GeTexture *FindTexture(const POLY &poly);
	void BeginList();
	void EndList(void *copyTo);
	void FindSamplePoint(const GFX3D_State &state, u32 *target);
	void SetupTarget();
	void Clear(const GFX3D_State &state, u32 *staging);
	void DrawBatch(const GFX3D_State &state, const Batch &batch, const GeVertex *vertices);
	void DrawPass(const Batch &batch, const GeVertex *vertices);

	GeVertex *_vertices;
	size_t _vertexCapacity;
	bool _wDepth;
	float _depthMin, _depthScale;
	bool _emptyPixels; // the clear color is see-through
	int _usedBit;      // kUsedBit in those frames, else 0
	float _shift; // from the DS sample point (a pixel corner) to the GE one
	bool _shiftKnown;
};

GeRenderer::GeRenderer()
	: _vertices(NULL), _vertexCapacity(0), _wDepth(false), _depthMin(0.0f), _depthScale(1.0f), _emptyPixels(false), _usedBit(0), _shift(0.0f), _shiftKnown(false)
{
	_deviceInfo.renderID = (RendererID)2;
	_deviceInfo.renderName = "PSP GE";
	_deviceInfo.isTexturingSupported = true;
	_colorOut = new SoftRasterizerColorOut(_framebufferWidth, _framebufferHeight);
	_colorOut->SetRenderer(this);
	Reset();
	texCache.SetCacheSizeThreshold(kTextureCacheBytes);
}

GeRenderer::~GeRenderer()
{
	s_inVram = s_copyStale = false;
	s_ramCopy = NULL;
	texCache.Reset();
	texCache.SetCacheSizeThreshold(TEXCACHE_DEFAULT_THRESHOLD);
	delete _colorOut;
	_colorOut = NULL;
	free_aligned(_vertices);
}

Render3DError GeRenderer::Reset()
{
	s_inVram = s_copyStale = false;
	return Render3D::Reset();
}

Render3DError GeRenderer::RenderPowerOff()
{
	s_inVram = s_copyStale = false;
	return Render3D::RenderPowerOff();
}

// Bigger means farther. Both choices are linear across the screen.
float GeRenderer::VertexDepth(const NDSVertex &vtx) const
{
	if (_wDepth)
		return -1.0f / (float)std::max<s32>(vtx.position.w, 1);
	return (float)vtx.position.z;
}

float GeRenderer::MapDepth(float depth) const
{
	const float d = kDepthNear + (depth - _depthMin) * _depthScale;
	return std::max(0.0f, std::min(1.0f, d));
}

// The GE has 16 bits of depth and the DS has 24, so spend them all on the range
// this frame uses.
void GeRenderer::SetDepthRange(const GFX3D_State &state, const GFX3D_GeometryList &list)
{
	_wDepth = state.SWAP_BUFFERS.DepthMode != 0;
	float lo = 0.0f, hi = 0.0f;
	bool any = false;
	for (size_t i = 0; i < list.clippedPolyCount; i++) {
		const CPoly &poly = list.clippedPolyList[i];
		for (int j = 0; j < (int)poly.type; j++) {
			const float d = VertexDepth(poly.vtx[j]);
			if (!any || d < lo)
				lo = d;
			if (!any || d > hi)
				hi = d;
			any = true;
		}
	}
	_depthMin = lo;
	_depthScale = (hi > lo) ? (kDepthFar - kDepthNear) / (hi - lo) : 0.0f;
}

GeTexture *GeRenderer::FindTexture(const POLY &poly)
{
	if (!_enableTextureSampling || poly.texParam.PackedFormat == TEXMODE_NONE || poly.attribute.Mode == POLYGON_MODE_SHADOW)
		return NULL;
	GeTexture *texture = (GeTexture *)texCache.GetTexture(poly.texParam, poly.texPalette);
	if (!texture) {
		texture = new GeTexture(poly.texParam, poly.texPalette);
		texCache.Add(texture);
	}
	if (texture->IsLoadNeeded())
		texture->LoadImage();
	texture->ResetCacheAge();
	texture->IncreaseCacheUsageCount(1);
	return texture;
}

void GeRenderer::BeginList()
{
	sceGuStart(GU_DIRECT, s_list);
	SetupTarget();
}

void GeRenderer::SetupTarget()
{
	sceGuDrawBufferList(GU_PSM_8888, (void *)kColorOffset, kWidth);
	sceGuDepthBuffer((void *)kDepthOffset, kWidth);
	sceGuOffset(2048 - kWidth / 2, 2048 - kHeight / 2);
	sceGuViewport(2048, 2048, kWidth, kHeight);
	sceGuScissor(0, 0, kWidth, kHeight);
	sceGuDepthRange(0, 65535);
	sceGuDisable(GU_DITHER);
	sceGuDisable(GU_CLIP_PLANES);
	sceGuDisable(GU_LIGHTING);
	sceGuDisable(GU_CULL_FACE);
	sceGuShadeModel(GU_SMOOTH);
	sceGuTexFilter(GU_NEAREST, GU_NEAREST);
	sceGuTexOffset(0.0f, 0.0f);

	ScePspFMatrix4 identity;
	memset(&identity, 0, sizeof(identity));
	identity.x.x = identity.y.y = identity.z.z = identity.w.w = 1.0f;
	sceGuSetMatrix(GU_VIEW, &identity);
	sceGuSetMatrix(GU_MODEL, &identity);
	// Screen pixels to clip space.
	ScePspFMatrix4 screen;
	memset(&screen, 0, sizeof(screen));
	screen.x.x = 2.0f / kWidth;
	screen.y.y = -2.0f / kHeight;
	screen.z.z = 2.0f;
	screen.w.x = -1.0f + _shift * 2.0f / kWidth;
	screen.w.y = 1.0f - _shift * 2.0f / kHeight;
	screen.w.z = -1.0f;
	screen.w.w = 1.0f;
	sceGuSetMatrix(GU_PROJECTION, &screen);
}

// Leaves the GE the way gu_display expects it.
void GeRenderer::EndList(void *copyTo)
{
	if (copyTo) {
		sceGuCopyImage(GU_PSM_8888, 0, 0, kWidth, kHeight, kWidth, (void *)(kVramUncached + kColorOffset), 0, 0, kWidth, copyTo);
		sceGuTexSync();
	}
	gu_display_restore_state();
	sceGuFinish();
	gu_display_wait();
}

void GeRenderer::Clear(const GFX3D_State &state, u32 *staging)
{
	const bool image = state.DISP3DCNT.RearPlaneMode != 0;
	_emptyPixels = image || _clearColor6665.a == 0;
	_usedBit = _emptyPixels ? kUsedBit : 0;
	const float clearDepth = _wDepth ? -1.0f / (float)std::max<u32>(state.clearDepth, 1) : (float)state.clearDepth * 128.0f;
	const float far = MapDepth(clearDepth);
	// With no depth spread every polygon sits at kDepthNear.
	const u16 depth = (_depthScale == 0.0f || far >= kDepthFar) ? 65535 : (u16)(far * 65535.0f);

	ClearVertex *v = (ClearVertex *)sceGuGetMemory(2 * sizeof(ClearVertex));
	v[0].color = v[1].color = Widen6(_clearColor6665.value) | (_clearColor6665.a ? (u32)StencilAlpha(_clearColor6665.a) << 24 : 0);
	v[0].x = v[0].y = 0;
	v[1].x = kWidth;
	v[1].y = kHeight;
	v[0].z = v[1].z = (s16)depth;
	v[0].pad = v[1].pad = 0;
	sceGuDisable(GU_TEXTURE_2D);
	// Clear mode writes color, alpha/stencil and depth with no tests.
	sceGuSendCommandi(211, ((GU_COLOR_BUFFER_BIT | GU_STENCIL_BUFFER_BIT | GU_DEPTH_BUFFER_BIT) << 8) | 1);
	sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
	sceGuSendCommandi(211, 0);

	if (image) {
		// Clear image: only its color. Its depth plane is not used.
		const u16 *src = (const u16 *)MMU.texInfo.textureSlotAddr[2];
		for (int y = 0; y < kHeight; y++) {
			const u16 *line = src + (((y + state.clearImageOffset.YOffset) & 0xFF) << 8);
			for (int x = 0; x < kWidth; x++) {
				const u16 c = line[(x + state.clearImageOffset.XOffset) & 0xFF];
				staging[y * kWidth + x] = Color555To888(c) | ((c & 0x8000) ? (u32)StencilAlpha(31) << 24 : 0);
			}
		}
		sceKernelDcacheWritebackInvalidateRange(staging, kWidth * kHeight * sizeof(u32));
		sceGuCopyImage(GU_PSM_8888, 0, 0, kWidth, kHeight, kWidth, staging, 0, 0, kWidth, (void *)(kVramUncached + kColorOffset));
		sceGuTexSync();
	}
}

// The DS core samples pixel corners and the GE samples near the center. PPSSPP's
// software renderer uses 7/16 of a pixel and its hardware backends 8/16. A wrong
// guess shows as stray texel rows, so draw a rectangle that starts at 8/16 and
// see whether that pixel gets filled.
void GeRenderer::FindSamplePoint(const GFX3D_State &state, u32 *target)
{
	const u32 color = Widen6(_clearColor6665.value) ^ 0x00808080;
	BeginList();
	Clear(state, target);
	GeVertex *v = (GeVertex *)sceGuGetMemory(6 * sizeof(GeVertex));
	memset(v, 0, 6 * sizeof(GeVertex));
	static const u8 cornerX[6] = { 0, 1, 1, 0, 1, 0 };
	static const u8 cornerY[6] = { 0, 0, 1, 0, 1, 1 };
	for (int i = 0; i < 6; i++) {
		v[i].color = color;
		v[i].x = 8.5f + cornerX[i] * 8;
		v[i].y = 8.5f + cornerY[i] * 8;
		v[i].z = 0.5f;
	}
	sceKernelDcacheWritebackRange(v, 6 * sizeof(GeVertex));
	sceGuDisable(GU_DEPTH_TEST);
	sceGuDisable(GU_STENCIL_TEST);
	sceGuDisable(GU_ALPHA_TEST);
	sceGuDisable(GU_BLEND);
	sceGuDrawArray(GU_TRIANGLES, kVertexFormat, 6, 0, v);
	EndList(target);
	sceKernelDcacheInvalidateRange(target, kWidth * kHeight * sizeof(u32));
	const bool filled = (target[12 * kWidth + 8] & 0x00FFFFFF) == color;
	_shift = filled ? 8.0f / 16.0f : 7.0f / 16.0f;
	_shiftKnown = true;
	sceKernelDcacheWritebackInvalidateRange(target, kWidth * kHeight * sizeof(u32));
}

void GeRenderer::DrawPass(const Batch &batch, const GeVertex *vertices)
{
	// One PRIM command holds 65535 vertices.
	for (int done = 0; done < batch.count; ) {
		const int n = std::min(batch.count - done, 65535 / 3 * 3);
		sceGuDrawArray(GU_TRIANGLES, kVertexFormat, n, 0, vertices + done);
		done += n;
	}
}

void GeRenderer::DrawBatch(const GFX3D_State &state, const Batch &batch, const GeVertex *vertices)
{
	const POLYGON_ATTR attr = batch.attr;
	const bool shadow = attr.Mode == POLYGON_MODE_SHADOW;

	if (batch.texture && batch.texture->Bind(batch.tex)) {
		sceGuEnable(GU_TEXTURE_2D);
		sceGuTexFunc((attr.Mode == POLYGON_MODE_DECAL) ? GU_TFX_DECAL : GU_TFX_MODULATE, GU_TCC_RGBA);
		if (batch.perspective) {
			sceGuTexMapMode(GU_TEXTURE_MATRIX, 0, 0);
			sceGuTexProjMapMode(GU_NORMAL);
		} else {
			sceGuTexMapMode(GU_TEXTURE_COORDS, 0, 0);
		}
	} else {
		sceGuDisable(GU_TEXTURE_2D);
	}

	sceGuEnable(GU_DEPTH_TEST);
	sceGuEnable(GU_STENCIL_TEST);
	sceGuEnable(GU_ALPHA_TEST);
	sceGuPixelMask(0);

	if (attr.DepthEqualTest_Enable) {
		// The DS accepts a small difference here. The GE can only test "nearer or
		// equal" with a nudge toward the viewer.
		sceGuDepthFunc(GU_LEQUAL);
		sceGuDepthOffset((unsigned)-2);
	} else {
		sceGuDepthFunc(GU_LESS);
		sceGuDepthOffset(0);
	}

	if (shadow && attr.PolygonID == 0) {
		// Shadow volume: mark the pixels where it is behind something.
		sceGuDisable(GU_ALPHA_TEST);
		sceGuDisable(GU_BLEND);
		sceGuDepthMask(GU_TRUE);
		sceGuPixelMask(~((u32)kShadowBit << 24));
		sceGuStencilFunc(GU_ALWAYS, kShadowBit, 0xFF);
		sceGuStencilOp(GU_KEEP, GU_REPLACE, GU_KEEP);
		DrawPass(batch, vertices);
		return;
	}

	const int alpha = attr.Alpha;
	const NDSTextureFormat format = (NDSTextureFormat)batch.tex.PackedFormat;
	const bool texelAlpha = batch.texture && attr.Mode != POLYGON_MODE_DECAL && (format == TEXMODE_A3I5 || format == TEXMODE_A5I3);
	const int ref = state.DISP3DCNT.EnableAlphaTest ? std::max<int>(state.alphaTestRef, 1) : 1;
	const int ref8 = alpha5to8(ref);
	const bool blend = state.DISP3DCNT.EnableAlphaBlending != 0;

	if (alpha == 31 && !shadow) {
		// Opaque pixels, which always write depth.
		sceGuDisable(GU_BLEND);
		sceGuDepthMask(GU_FALSE);
		sceGuAlphaFunc(GU_GEQUAL, texelAlpha ? 0xFF : ref8, 0xFF);
		sceGuStencilFunc(GU_ALWAYS, StencilAlpha(31), 0xFF);
		sceGuStencilOp(GU_KEEP, GU_KEEP, GU_REPLACE);
		DrawPass(batch, vertices);
		if (!texelAlpha)
			return;
	}

	// See-through pixels. Opaque texels from the pass above are now at the same
	// depth, so the LESS test leaves them alone.
	sceGuDepthMask(attr.TranslucentDepthWrite_Enable ? GU_FALSE : GU_TRUE);
	sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);

	if (shadow) {
		// Shade the marked pixels once each.
		if (blend)
			sceGuEnable(GU_BLEND);
		else
			sceGuDisable(GU_BLEND);
		sceGuAlphaFunc(GU_GEQUAL, ref8, 0xFF);
		sceGuPixelMask((u32)(0xFF & ~kShadowBit) << 24);
		sceGuStencilFunc(GU_EQUAL, kShadowBit, kShadowBit);
		sceGuStencilOp(GU_KEEP, GU_KEEP, GU_ZERO);
		DrawPass(batch, vertices);
		return;
	}

	// Over something: blend, and keep the alpha that is there.
	if (blend)
		sceGuEnable(GU_BLEND);
	else
		sceGuDisable(GU_BLEND);
	sceGuAlphaFunc(GU_GEQUAL, ref8, 0xFF);
	sceGuStencilFunc(GU_EQUAL, _usedBit, _usedBit);
	sceGuStencilOp(GU_KEEP, GU_KEEP, GU_KEEP);
	DrawPass(batch, vertices);
	if (!_emptyPixels)
		return;

	// Over nothing: the DS stores the color as is, with its alpha. Stencil can
	// only store a constant, so textures with their own alpha take a few steps.
	sceGuDisable(GU_BLEND);
	sceGuStencilOp(GU_KEEP, GU_KEEP, GU_REPLACE);
	const int steps = texelAlpha ? 4 : 1;
	for (int i = steps; i >= 1; i--) {
		const int level = std::max(alpha * i / steps, 1);
		const int floor = texelAlpha ? std::max(alpha * (2 * i - 1) / (2 * steps), ref) : ref;
		sceGuAlphaFunc(GU_GEQUAL, alpha5to8(floor), 0xFF);
		// Passes where the used bit is clear, then writes it with the alpha.
		sceGuStencilFunc(GU_NOTEQUAL, StencilAlpha(level), kUsedBit);
		DrawPass(batch, vertices);
	}
}

Render3DError GeRenderer::Render(const GFX3D_State &state, const GFX3D_GeometryList &list)
{
	_isPoweredOn = true;
	_lastBoundColorOut = _colorOut->BindRenderer();
	u32 *target = (u32 *)_colorOut->GetInUseFramebuffer32();
	if (!gu_display_ready() || !target) {
		_colorOut->UnbindRenderer(_lastBoundColorOut);
		return RENDER3DERROR_NOERR;
	}

	_clearColor6665.value = COLOR555TO6665(state.clearColor & 0x7FFF, (state.clearColor >> 16) & 0x1F);
	SetDepthRange(state, list);

	size_t needed = 0;
	for (size_t i = 0; i < list.clippedPolyCount; i++)
		needed += ((int)list.clippedPolyList[i].type - 2) * 3;
	if (needed > _vertexCapacity) {
		free_aligned(_vertices);
		_vertexCapacity = needed + needed / 4;
		_vertices = (GeVertex *)malloc_alignedCacheLine(_vertexCapacity * sizeof(GeVertex));
		if (!_vertices)
			_vertexCapacity = needed = 0;
	}

	if (!_shiftKnown || state.DISP3DCNT.RearPlaneMode)
		sceKernelDcacheWritebackInvalidateRange(target, kWidth * kHeight * sizeof(u32));
	if (!_shiftKnown)
		FindSamplePoint(state, target);
	BeginList();
	Clear(state, target);

	Batch batch;
	memset(&batch, 0, sizeof(batch));
	GeVertex *out = _vertices;
	GeVertex *batchStart = out;
	u32 batchPalette = 0;

	const size_t polyCount = needed ? list.clippedPolyCount : 0;
	for (size_t i = 0; i < polyCount; i++) {
		const CPoly &poly = list.clippedPolyList[i];
		const POLY &raw = list.rawPolyList[poly.index];
		const int count = (int)poly.type;
		// SoftRasterizer draws no wireframe polygons either.
		if (raw.attribute.Alpha == 0)
			continue;

		bool perspective = false;
		for (int j = 1; j < count; j++)
			perspective |= poly.vtx[j].position.w != poly.vtx[0].position.w;

		if (batch.count == 0 || raw.attribute.value != batch.attr.value || raw.texParam.value != batch.tex.value ||
		    raw.texPalette != batchPalette || perspective != batch.perspective) {
			if (batch.count) {
				sceKernelDcacheWritebackRange(batchStart, batch.count * sizeof(GeVertex));
				DrawBatch(state, batch, batchStart);
				if ((size_t)sceGuCheckList() > (kListWords - kListReserve) * sizeof(u32)) {
					EndList(NULL);
					BeginList();
				}
			}
			batch.attr = raw.attribute;
			batch.tex = raw.texParam;
			batch.texture = FindTexture(raw);
			batch.perspective = perspective;
			batch.count = 0;
			batchPalette = raw.texPalette;
			batchStart = out;
		}

		const bool toon = raw.attribute.Mode == POLYGON_MODE_TOONHIGHLIGHT;
		const bool wide = batch.texture && raw.attribute.Mode != POLYGON_MODE_DECAL;
		const u32 alpha = alpha5to8(raw.attribute.Alpha);
		const float sizeS = 1.0f / (16.0f * (8 << raw.texParam.SizeShiftS));
		const float sizeT = 1.0f / (16.0f * (8 << raw.texParam.SizeShiftT));
		s32 minW = poly.vtx[0].position.w;
		for (int j = 1; j < count; j++)
			minW = std::min(minW, poly.vtx[j].position.w);
		minW = std::max<s32>(minW, 1);

		const bool rectangle = !perspective && IsFlatRectangle(poly);
		GeVertex corner[MAX_CLIPPED_VERTS];
		for (int j = 0; j < count; j++) {
			const NDSVertex &in = poly.vtx[j];
			GeVertex &v = corner[j];
			u32 r = in.color.r, g = in.color.g, b = in.color.b;
			if (toon) {
				// The DS looks the toon color up per pixel. This is per vertex.
				const u32 c = COLOR555TO6665(state.toonTable16[r >> 1] & 0x7FFF, 0);
				if (state.DISP3DCNT.PolygonShading == PolygonShadingMode_Highlight) {
					g = std::min<u32>(63, r + ((c >> 8) & 0x3F));
					b = std::min<u32>(63, r + ((c >> 16) & 0x3F));
					r = std::min<u32>(63, r + (c & 0x3F));
				} else {
					r = c & 0x3F;
					g = (c >> 8) & 0x3F;
					b = (c >> 16) & 0x3F;
				}
			}
			if (wide)
				v.color = color6to8(r) | (color6to8(g) << 8) | (color6to8(b) << 16) | (alpha << 24);
			else
				v.color = Widen6(r | (g << 8) | (b << 16)) | (alpha << 24);
			v.x = SnapUp(in.position.x, rectangle);
			v.y = SnapUp(in.position.y, rectangle);
			v.z = MapDepth(VertexDepth(in));
			// 1/256 texel more, so exact coordinates do not round down.
			v.u = (in.texCoord.s + 1.0f / 16.0f) * sizeS;
			v.v = (in.texCoord.t + 1.0f / 16.0f) * sizeT;
			const float q = (float)minW / (float)std::max<s32>(in.position.w, 1);
			v.nx = v.u * q;
			v.ny = v.v * q;
			v.nz = q;
		}
		if (rectangle)
			FollowSnap(poly, corner);
		for (int j = 2; j < count; j++) {
			*out++ = corner[0];
			*out++ = corner[j - 1];
			*out++ = corner[j];
			batch.count += 3;
		}
	}
	if (batch.count) {
		sceKernelDcacheWritebackRange(batchStart, batch.count * sizeof(GeVertex));
		DrawBatch(state, batch, batchStart);
	}
	EndList(NULL);
	s_ramCopy = target;
	s_inVram = s_copyStale = true;
	s_seeThrough = _emptyPixels || _clearColor6665.a != 31;

	_colorOut->UnbindRenderer(_lastBoundColorOut);
	_lastBoundColorOut = RENDER3D_RESOURCE_INDEX_NONE;
	texCache.Evict();
	return RENDER3DERROR_NOERR;
}

Render3D *GeRendererCreate()
{
	return new GeRenderer;
}

void GeRendererDestroy()
{
	if (CurrentRenderer != BaseRenderer) {
		GeRenderer *old = (GeRenderer *)CurrentRenderer;
		CurrentRenderer = BaseRenderer;
		delete old;
	}
}

} // namespace

bool ge3d_in_vram(bool *seeThrough)
{
	*seeThrough = s_seeThrough;
	return s_inVram;
}

void ge3d_fetch()
{
	if (!s_copyStale || !s_ramCopy || !gu_display_ready())
		return;
	s_copyStale = false;
	const size_t bytes = kWidth * kHeight * sizeof(u32);
	sceKernelDcacheWritebackInvalidateRange(s_ramCopy, bytes);
	sceGuStart(GU_DIRECT, s_list);
	sceGuCopyImage(GU_PSM_8888, 0, 0, kWidth, kHeight, kWidth, (void *)(kVramUncached + kColorOffset), 0, 0, kWidth, s_ramCopy);
	sceGuTexSync();
	sceGuFinish();
	sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
	sceKernelDcacheInvalidateRange(s_ramCopy, bytes);
	for (int i = 0; i < kWidth * kHeight; i++)
		s_ramCopy[i] = ((s_ramCopy[i] >> 2) & 0x003F3F3F) | ((s_ramCopy[i] >> 27) << 24);
}

GPU3DInterface gpu3DPspGe = {
	"PSP GE",
	GeRendererCreate,
	GeRendererDestroy
};
