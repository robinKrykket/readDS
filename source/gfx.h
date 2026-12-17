// Minimal drawing + input layer. The app draws only through this, in portrait coordinates (the
// console is held sideways like a book), so the same UI code runs on the 3DS (citro2d,
// gfx_3ds.c) and in the host preview harness (tests/).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef uint32_t Color; // 0xRRGGBBAA

#define SCR_W 240   // both screens
#define ART_H 400   // the top screen: artwork
#define MENU_H 320  // the touch screen: menu

void gfx_rect(float x, float y, float w, float h, Color c);
void gfx_rect_vgrad(float x, float y, float w, float h, Color top, Color bottom);
void gfx_circle(float cx, float cy, float r, Color c);
// Quarter disc for rounded corners. q: 0 top-left, 1 top-right, 2 bottom-right, 3 bottom-left.
void gfx_quarter(float cx, float cy, float r, int q, Color c);
void gfx_tri(float x0, float y0, float x1, float y1, float x2, float y2, Color c);
// Text uses the system font: scale 1.0 is a 30 px line. y is the top of the line.
void gfx_text(const char* utf8, float x, float y, float scale, Color c);
float gfx_text_width(const char* utf8, float scale);

// Images. Create and free on the main thread, never while a frame is being drawn.
typedef struct GfxImage GfxImage;
GfxImage* gfx_image_new(int w, int h, const uint8_t* rgba); // NULL if out of memory
void gfx_image_free(GfxImage* img);
void gfx_image_draw(const GfxImage* img, float x, float y, float w, float h, float alpha);

enum { K_L = 1 << 0, K_R = 1 << 1, K_START = 1 << 2, K_SELECT = 1 << 3, K_TOUCH = 1 << 4 };

typedef struct {
	unsigned down, held, up;
	int tx, ty; // touch position on the menu screen while K_TOUCH is held
} Input;
