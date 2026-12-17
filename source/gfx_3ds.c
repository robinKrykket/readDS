// citro2d implementation of gfx.h.
#include <3ds.h>
#include <citro2d.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gfx.h"
#include "gfx_3ds.h"

static C2D_TextBuf text_buf;
static float text_scale = 1.0f; // system font cell -> 30 px line
static void fan_init(void);
// Drawing outside C3D_FrameBegin/End writes GPU commands with no buffer bound, which is an
// instant svcBreak crash. Every draw call checks this.
static bool in_frame;

void gfx3ds_init(void)
{
	text_buf = C2D_TextBufNew(4096);
	fan_init();
	fontEnsureMapped();
	TGLP_s* tglp = fontGetGlyphInfo(NULL);
	if (tglp && tglp->cellHeight) text_scale = 30.0f / (float)tglp->cellHeight;
}

void gfx3ds_frame(void)
{
	C2D_TextBufClear(text_buf);
	in_frame = true;
}

void gfx3ds_frame_end(void) { in_frame = false; }

void gfx3ds_exit(void) { C2D_TextBufDelete(text_buf); }

// The console is held like a book: turned a quarter turn anticlockwise, so the top screen is on
// the left. The app draws in portrait coordinates (x across the short side, y down the long
// side); this maps them onto the screen's normal landscape coordinates:
//   normal grip:       (x, y) -> (long_side - y, x)
//   left-handed grip:  (x, y) -> (y, 240 - x)       (the console turned the other way)
void gfx3ds_portrait(float long_side, bool lefty)
{
	C3D_Mtx m;
	Mtx_Identity(&m);
	if (!lefty) {
		Mtx_Translate(&m, long_side, 0, 0, true);
		Mtx_RotateZ(&m, M_PI / 2, true);
	} else {
		Mtx_Translate(&m, 0, 240, 0, true);
		Mtx_RotateZ(&m, -M_PI / 2, true);
	}
	C2D_ViewRestore(&m);
}

static inline u32 conv(Color c)
{
	return C2D_Color32((u8)(c >> 24), (u8)(c >> 16), (u8)(c >> 8), (u8)c);
}

void gfx_rect(float x, float y, float w, float h, Color c)
{
	if (!in_frame) return;
	C2D_DrawRectSolid(x, y, 0, w, h, conv(c));
}

void gfx_rect_vgrad(float x, float y, float w, float h, Color top, Color bottom)
{
	if (!in_frame) return;
	u32 t = conv(top), b = conv(bottom);
	C2D_DrawRectangle(x, y, 0, w, h, t, t, b, b);
}

// Circles are drawn as triangle fans rather than with citro2d's ellipse primitive. The ellipse
// uses a different GPU mode, and every switch between it and plain shapes ends a draw batch;
// a UI made of rounded rectangles switched hundreds of times per frame and overflowed the GPU
// command buffer. Fans keep every shape in one batch.
#define FAN_STEPS 48 // per full turn
static float fan_cos[FAN_STEPS + 1], fan_sin[FAN_STEPS + 1];

static void fan_init(void)
{
	for (int i = 0; i <= FAN_STEPS; i++) {
		float a = (float)i * (6.2831853f / FAN_STEPS);
		fan_cos[i] = cosf(a);
		fan_sin[i] = sinf(a);
	}
}

// Fan from table index `from` to `to`, using every `stride`-th point.
static void fan(float cx, float cy, float r, int from, int to, int stride, u32 col)
{
	float px = cx + fan_cos[from] * r, py = cy + fan_sin[from] * r;
	for (int i = from + stride; i <= to; i += stride) {
		float x = cx + fan_cos[i] * r, y = cy + fan_sin[i] * r;
		C2D_DrawTriangle(cx, cy, col, px, py, col, x, y, col, 0);
		px = x;
		py = y;
	}
}

void gfx_circle(float cx, float cy, float r, Color c)
{
	if (r <= 0 || !in_frame) return;
	fan(cx, cy, r, 0, FAN_STEPS, r < 5 ? 4 : (r < 16 ? 2 : 1), conv(c));
}

void gfx_quarter(float cx, float cy, float r, int q, Color c)
{
	if (r <= 0 || !in_frame) return;
	// Screen y points down, so angle 0..90 degrees is the bottom-right quadrant.
	static const int start[4] = {FAN_STEPS / 2, FAN_STEPS * 3 / 4, 0, FAN_STEPS / 4};
	fan(cx, cy, r, start[q & 3], start[q & 3] + FAN_STEPS / 4, r < 5 ? 4 : (r < 16 ? 2 : 1), conv(c));
}

void gfx_tri(float x0, float y0, float x1, float y1, float x2, float y2, Color c)
{
	if (!in_frame) return;
	u32 col = conv(c);
	C2D_DrawTriangle(x0, y0, col, x1, y1, col, x2, y2, col, 0);
}

void gfx_text(const char* utf8, float x, float y, float scale, Color c)
{
	if (!in_frame) return;
	C2D_Text t;
	if (!C2D_TextParse(&t, text_buf, utf8)) return; // out of glyph space this frame
	C2D_DrawText(&t, C2D_WithColor, x, y, 0, scale, scale, conv(c));
}

float gfx_text_width(const char* utf8, float scale)
{
	// Same arithmetic citro2d uses when laying out the system font, without touching the text buffer.
	float w = 0;
	const uint8_t* p = (const uint8_t*)utf8;
	while (*p) {
		uint32_t cp;
		ssize_t n = decode_utf8(&cp, p);
		if (n <= 0) {
			p++;
			continue;
		}
		p += n;
		charWidthInfo_s* cw = fontGetCharWidthInfo(NULL, fontGlyphIndexFromCodePoint(NULL, cp));
		if (cw) w += (float)cw->charWidth;
	}
	return w * text_scale * scale;
}

// --- images -------------------------------------------------------------------------------------

struct GfxImage {
	C3D_Tex tex;
	Tex3DS_SubTexture sub;
	int w, h;
};

static int pow2_at_least(int v)
{
	int p = 8;
	while (p < v) p <<= 1;
	return p;
}

GfxImage* gfx_image_new(int w, int h, const uint8_t* rgba)
{
	if (w < 1 || h < 1 || w > 1024 || h > 1024) return NULL;
	GfxImage* img = calloc(1, sizeof(*img));
	if (!img) return NULL;
	int tw = pow2_at_least(w), th = pow2_at_least(h);
	if (!C3D_TexInit(&img->tex, (u16)tw, (u16)th, GPU_RGBA8)) {
		free(img);
		return NULL;
	}
	C3D_TexSetFilter(&img->tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&img->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	u32* dst = (u32*)img->tex.data;
	memset(dst, 0, (size_t)tw * (size_t)th * 4);
	// The GPU wants 8x8 tiles in Z-order, each pixel as ABGR bytes. One extra column and row
	// repeat the picture's edge so smoothing doesn't pull in the empty padding.
	int ew = w < tw ? w + 1 : w, eh = h < th ? h + 1 : h;
	for (int y = 0; y < eh; y++) {
		int sy = y < h ? y : h - 1;
		for (int x = 0; x < ew; x++) {
			int sx = x < w ? x : w - 1;
			const uint8_t* s = rgba + ((size_t)sy * (size_t)w + (size_t)sx) * 4;
			u32 pos = (u32)((((y >> 3) * (tw >> 3) + (x >> 3)) << 6) +
				((x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3)));
			dst[pos] = ((u32)s[0] << 24) | ((u32)s[1] << 16) | ((u32)s[2] << 8) | (u32)s[3];
		}
	}
	C3D_TexFlush(&img->tex);
	img->w = w;
	img->h = h;
	img->sub.width = (u16)w;
	img->sub.height = (u16)h;
	img->sub.left = 0.0f;
	img->sub.top = 1.0f;
	img->sub.right = (float)w / (float)tw;
	img->sub.bottom = 1.0f - (float)h / (float)th;
	return img;
}

void gfx_image_free(GfxImage* img)
{
	if (!img) return;
	C3D_TexDelete(&img->tex);
	free(img);
}

void gfx_image_draw(const GfxImage* img, float x, float y, float w, float h, float alpha)
{
	if (!in_frame || !img || alpha <= 0) return;
	C2D_Image im = {(C3D_Tex*)&img->tex, &img->sub};
	C2D_ImageTint tint;
	C2D_AlphaImageTint(&tint, alpha > 1 ? 1 : alpha);
	C2D_DrawImageAt(im, x, y, 0, alpha < 1 ? &tint : NULL, w / (float)img->w, h / (float)img->h);
}
