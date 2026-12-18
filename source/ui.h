// Look-and-feel helpers: dark rounded surfaces, the neon blue glow, text layout, icons.
#pragma once
#include "gfx.h"

#define C_BG     0x0E0E12FFu
#define C_BG2    0x15151BFFu
#define C_CARD   0x1D1D25FFu
#define C_CARD2  0x2A2A35FFu
#define C_TEXT   0xFFFFFFFFu
#define C_TEXT2  0x9C9CABFFu
#define C_DIM    0x5E5E6DFFu
#define C_TRACK  0x33333FFFu
#define C_ACC    0x1FA9FFFFu // the neon blue
#define C_ACC_HI 0x8FDBFFFFu // its bright core

#define TS_TITLE 0.66f
#define TS_BIG   0.56f
#define TS_BODY  0.48f
#define TS_SMALL 0.40f

extern int ui_frame; // frame counter driving animations

Color ui_mix(Color a, Color b, float t);
Color ui_alpha(Color c, float a); // scale a colour's alpha
float ui_pulse(void);             // 0..1, slow breathing
float ui_ease(float t);           // 0..1 ease-out

void ui_rrect(float x, float y, float w, float h, float r, Color c);
// A soft halo around a rounded rectangle; draw the shape itself on top afterwards.
void ui_glow(float x, float y, float w, float h, float r, Color c, float strength);
void ui_line(float x0, float y0, float x1, float y1, float th, Color c);

void ui_text(const char* s, float x, float y, float scale, Color c);
void ui_text_center(const char* s, float cx, float y, float scale, Color c);
void ui_text_right(const char* s, float xr, float y, float scale, Color c);
// One line, shortened with "..." to fit maxw. align: 0 left, 1 centre, 2 right (x is the anchor).
void ui_text_fit(const char* s, float x, float y, float maxw, float scale, Color c, int align);
// Word-wrapped block; returns the number of lines drawn.
int ui_text_wrap(const char* s, float x, float y, float w, float scale, Color c, int max_lines, float line_h, bool center);

void ui_bar(float x, float y, float w, float h, float frac, Color fg, Color track);
// A progress ring starting at 12 o'clock, clockwise, with a glow on the filled part.
void ui_ring(float cx, float cy, float r, float th, float frac, Color fg, Color track);
// The waveform scrubber: thin bars whose heights come from `seed`.
void ui_wave(float x, float y, float w, float h, float frac, unsigned seed, Color fg, Color track);
void ui_switch(float x, float y, bool on); // 34 x 20 toggle

typedef enum {
	IC_PLAY, IC_PAUSE, IC_BACK, IC_PREV, IC_NEXT, IC_RW, IC_FF, IC_LIST, IC_BOOKS, IC_GEAR, IC_CHECK, IC_POWER, IC_BARS, IC_VOLUME,
} Icon;
void ui_icon(Icon ic, float cx, float cy, float size, Color c, Color under);
unsigned ui_hash(const char* s);
