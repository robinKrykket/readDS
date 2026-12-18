#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

int ui_frame;

Color ui_mix(Color a, Color b, float t)
{
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	Color out = 0;
	for (int sh = 0; sh < 32; sh += 8) {
		float ca = (float)((a >> sh) & 0xFF), cb = (float)((b >> sh) & 0xFF);
		out |= (Color)(ca + (cb - ca) * t + 0.5f) << sh;
	}
	return out;
}

Color ui_alpha(Color c, float a)
{
	if (a < 0) a = 0;
	if (a > 1) a = 1;
	return (c & 0xFFFFFF00u) | (Color)((float)(c & 0xFF) * a + 0.5f);
}

float ui_pulse(void) { return 0.5f + 0.5f * sinf((float)ui_frame * 0.07f); }

float ui_ease(float t)
{
	if (t <= 0) return 0;
	if (t >= 1) return 1;
	float u = 1 - t;
	return 1 - u * u * u;
}

unsigned ui_hash(const char* s)
{
	unsigned h = 2166136261u;
	for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
	return h;
}

void ui_rrect(float x, float y, float w, float h, float r, Color c)
{
	if (w <= 0 || h <= 0 || !(c & 0xFF)) return;
	if (r > h / 2) r = h / 2;
	if (r > w / 2) r = w / 2;
	if (r < 0.5f) {
		gfx_rect(x, y, w, h, c);
		return;
	}
	// No two pieces overlap, so translucent colours stay even.
	gfx_rect(x + r, y, w - 2 * r, h, c);
	gfx_rect(x, y + r, r, h - 2 * r, c);
	gfx_rect(x + w - r, y + r, r, h - 2 * r, c);
	gfx_quarter(x + r, y + r, r, 0, c);
	gfx_quarter(x + w - r, y + r, r, 1, c);
	gfx_quarter(x + w - r, y + h - r, r, 2, c);
	gfx_quarter(x + r, y + h - r, r, 3, c);
}

void ui_glow(float x, float y, float w, float h, float r, Color c, float strength)
{
	// Stacked translucent layers, widest first: the overlap makes it brightest at the shape.
	for (int i = 4; i >= 1; i--) {
		float g = (float)i * 2.0f;
		ui_rrect(x - g, y - g, w + 2 * g, h + 2 * g, r + g, ui_alpha(c, 0.085f * strength));
	}
}

void ui_line(float x0, float y0, float x1, float y1, float th, Color c)
{
	float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
	if (len < 0.01f) return;
	float nx = -dy / len * th / 2, ny = dx / len * th / 2;
	gfx_tri(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, c);
	gfx_tri(x0 + nx, y0 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, c);
}

// --- text ---------------------------------------------------------------------------------------

void ui_text(const char* s, float x, float y, float scale, Color c)
{
	if (s && s[0] && (c & 0xFF)) gfx_text(s, floorf(x), floorf(y), scale, c);
}

void ui_text_center(const char* s, float cx, float y, float scale, Color c)
{
	if (s && s[0]) ui_text(s, cx - gfx_text_width(s, scale) / 2, y, scale, c);
}

void ui_text_right(const char* s, float xr, float y, float scale, Color c)
{
	if (s && s[0]) ui_text(s, xr - gfx_text_width(s, scale), y, scale, c);
}

// Copy s into out, cut (on a UTF-8 boundary) and ended with "..." if it is wider than maxw.
static void fit_string(const char* s, float maxw, float scale, char* out, size_t cap)
{
	size_t len = strlen(s);
	if (len >= cap) len = cap - 1;
	memcpy(out, s, len);
	out[len] = 0;
	while (len > 0 && ((unsigned char)out[len] & 0xC0) == 0x80) out[--len] = 0; // cap cut a sequence
	if (gfx_text_width(out, scale) <= maxw) return;
	while (len > 0) {
		len--;
		while (len > 0 && ((unsigned char)out[len] & 0xC0) == 0x80) len--;
		while (len > 0 && out[len - 1] == ' ') len--;
		if (len + 4 > cap) continue;
		memcpy(out + len, "...", 4);
		if (gfx_text_width(out, scale) <= maxw) return;
	}
	out[0] = 0;
}

void ui_text_fit(const char* s, float x, float y, float maxw, float scale, Color c, int align)
{
	if (!s || !s[0]) return;
	char buf[320];
	fit_string(s, maxw, scale, buf, sizeof(buf));
	if (align == 1) ui_text_center(buf, x, y, scale, c);
	else if (align == 2) ui_text_right(buf, x, y, scale, c);
	else ui_text(buf, x, y, scale, c);
}

int ui_text_wrap(const char* s, float x, float y, float w, float scale, Color c, int max_lines, float line_h, bool center)
{
	if (!s) return 0;
	char line[320] = "";
	int lines = 0;
	const char* p = s;
	while (*p == ' ') p++;
	while (*p && lines < max_lines) {
		const char* e = p;
		while (*e && *e != ' ') e++;
		size_t cur = strlen(line), wl = (size_t)(e - p);
		if (cur + wl + 2 >= sizeof(line)) wl = sizeof(line) - cur - 2;
		char cand[320];
		memcpy(cand, line, cur);
		size_t o = cur;
		if (cur) cand[o++] = ' ';
		memcpy(cand + o, p, wl);
		cand[o + wl] = 0;
		bool last = lines == max_lines - 1;
		if (gfx_text_width(cand, scale) <= w || !cur) {
			// The word fits (or is alone on the line and will be cut when drawn).
			strcpy(line, cand);
			p = e;
			while (*p == ' ') p++;
			continue;
		}
		if (last) {
			// No room for another line: put the rest here and let it be shortened.
			snprintf(cand, sizeof(cand), "%s %s", line, p);
			strcpy(line, cand);
			p += strlen(p);
			break;
		}
		ui_text_fit(line, center ? x + w / 2 : x, y + (float)lines * line_h, w, scale, c, center ? 1 : 0);
		lines++;
		line[0] = 0;
	}
	if (line[0] && lines < max_lines) {
		ui_text_fit(line, center ? x + w / 2 : x, y + (float)lines * line_h, w, scale, c, center ? 1 : 0);
		lines++;
	}
	return lines;
}

// --- widgets ------------------------------------------------------------------------------------

void ui_bar(float x, float y, float w, float h, float frac, Color fg, Color track)
{
	if (frac < 0) frac = 0;
	if (frac > 1) frac = 1;
	ui_rrect(x, y, w, h, h / 2, track);
	float fw = w * frac;
	if (fw >= h) ui_rrect(x, y, fw, h, h / 2, fg);
	else if (frac > 0) ui_rrect(x, y, h, h, h / 2, fg);
}

#define RING_STEPS 72
static void arc(float cx, float cy, float r0, float r1, int from, int to, Color c)
{
	for (int i = from; i < to; i++) {
		float a0 = ((float)i / RING_STEPS) * 6.2831853f - 1.5707963f, a1 = ((float)(i + 1) / RING_STEPS) * 6.2831853f - 1.5707963f;
		float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
		gfx_tri(cx + c0 * r0, cy + s0 * r0, cx + c0 * r1, cy + s0 * r1, cx + c1 * r1, cy + s1 * r1, c);
		gfx_tri(cx + c0 * r0, cy + s0 * r0, cx + c1 * r1, cy + s1 * r1, cx + c1 * r0, cy + s1 * r0, c);
	}
}

void ui_ring(float cx, float cy, float r, float th, float frac, Color fg, Color track)
{
	if (frac < 0) frac = 0;
	if (frac > 1) frac = 1;
	int n = (int)(frac * RING_STEPS + 0.5f);
	if (frac > 0 && n < 1) n = 1;
	arc(cx, cy, r - th / 2, r + th / 2, n, RING_STEPS, track);
	if (n > 0) {
		arc(cx, cy, r - th / 2 - 5, r + th / 2 + 5, 0, n, ui_alpha(fg, 0.10f));
		arc(cx, cy, r - th / 2 - 2.5f, r + th / 2 + 2.5f, 0, n, ui_alpha(fg, 0.16f));
		arc(cx, cy, r - th / 2, r + th / 2, 0, n, fg);
		// Round ends.
		float a = ((float)n / RING_STEPS) * 6.2831853f - 1.5707963f;
		gfx_circle(cx, cy - r, th / 2, fg);
		gfx_circle(cx + cosf(a) * r, cy + sinf(a) * r, th / 2 + 2.5f, ui_alpha(fg, 0.25f));
		gfx_circle(cx + cosf(a) * r, cy + sinf(a) * r, th / 2, C_ACC_HI);
	}
}

void ui_wave(float x, float y, float w, float h, float frac, unsigned seed, Color fg, Color track)
{
	const float pitch = 4.0f, bw = 2.0f;
	int n = (int)(w / pitch);
	if (n < 1) return;
	float s1 = (float)(seed % 628) / 100.0f, s2 = (float)((seed >> 8) % 628) / 100.0f;
	unsigned rnd = seed | 1;
	for (int i = 0; i < n; i++) {
		rnd = rnd * 1664525u + 1013904223u;
		float noise = (float)((rnd >> 16) & 0xFF) / 255.0f;
		float env = fabsf(sinf((float)i * 0.21f + s1)) * 0.55f + fabsf(sinf((float)i * 0.057f + s2)) * 0.25f;
		float a = 0.14f + env * (0.45f + 0.55f * noise);
		if (a > 1) a = 1;
		float bh = floorf(h * a);
		if (bh < 2) bh = 2;
		float bx = x + (float)i * pitch, by = y + (h - bh) / 2;
		bool played = ((float)i + 0.5f) / (float)n <= frac;
		if (played) gfx_rect(bx - 1, by - 1, bw + 2, bh + 2, ui_alpha(fg, 0.22f));
		gfx_rect(bx, by, bw, bh, played ? fg : track);
	}
}

void ui_switch(float x, float y, bool on)
{
	if (on) ui_glow(x, y, 34, 20, 10, C_ACC, 0.7f);
	ui_rrect(x, y, 34, 20, 10, on ? C_ACC : C_TRACK);
	gfx_circle(on ? x + 24 : x + 10, y + 10, 7, on ? 0xFFFFFFFFu : C_TEXT2);
}

void ui_icon(Icon ic, float cx, float cy, float s, Color c, Color under)
{
	float h = s / 2;
	switch (ic) {
	case IC_PLAY:
		gfx_tri(cx - h * 0.62f, cy - h, cx - h * 0.62f, cy + h, cx + h * 0.95f, cy, c);
		break;
	case IC_PAUSE:
		ui_rrect(cx - h * 0.78f, cy - h, h * 0.55f, s, h * 0.2f, c);
		ui_rrect(cx + h * 0.23f, cy - h, h * 0.55f, s, h * 0.2f, c);
		break;
	case IC_BACK:
		ui_line(cx + h * 0.4f, cy - h, cx - h * 0.5f, cy, s * 0.2f, c);
		ui_line(cx - h * 0.5f, cy, cx + h * 0.4f, cy + h, s * 0.2f, c);
		gfx_circle(cx - h * 0.5f, cy, s * 0.1f, c);
		break;
	case IC_PREV:
		gfx_rect(cx - h, cy - h * 0.85f, s * 0.14f, s * 0.85f, c);
		gfx_tri(cx + h, cy - h * 0.85f, cx + h, cy + h * 0.85f, cx - h * 0.55f, cy, c);
		break;
	case IC_NEXT:
		gfx_rect(cx + h - s * 0.14f, cy - h * 0.85f, s * 0.14f, s * 0.85f, c);
		gfx_tri(cx - h, cy - h * 0.85f, cx - h, cy + h * 0.85f, cx + h * 0.55f, cy, c);
		break;
	case IC_RW:
		gfx_tri(cx, cy - h * 0.8f, cx, cy + h * 0.8f, cx - h, cy, c);
		gfx_tri(cx + h, cy - h * 0.8f, cx + h, cy + h * 0.8f, cx, cy, c);
		break;
	case IC_FF:
		gfx_tri(cx, cy - h * 0.8f, cx, cy + h * 0.8f, cx + h, cy, c);
		gfx_tri(cx - h, cy - h * 0.8f, cx - h, cy + h * 0.8f, cx, cy, c);
		break;
	case IC_LIST:
		for (int i = -1; i <= 1; i++) {
			float y = cy + (float)i * h * 0.72f;
			gfx_circle(cx - h * 0.85f, y, s * 0.085f, c);
			ui_rrect(cx - h * 0.5f, y - s * 0.075f, s * 0.75f, s * 0.15f, s * 0.075f, c);
		}
		break;
	case IC_BOOKS:
		ui_rrect(cx - h, cy - h, s * 0.26f, s, s * 0.06f, c);
		ui_rrect(cx - h + s * 0.34f, cy - h * 0.7f, s * 0.24f, s * 0.85f, s * 0.06f, c);
		ui_line(cx + h * 0.42f, cy - h * 0.86f, cx + h * 0.86f, cy + h * 0.9f, s * 0.24f, c);
		break;
	case IC_GEAR:
		for (int i = 0; i < 8; i++) {
			float a = (float)i * 0.7853982f, ca = cosf(a), sa = sinf(a);
			ui_line(cx + ca * h * 0.5f, cy + sa * h * 0.5f, cx + ca * h, cy + sa * h, s * 0.2f, c);
		}
		gfx_circle(cx, cy, h * 0.72f, c);
		gfx_circle(cx, cy, h * 0.32f, under);
		break;
	case IC_CHECK:
		ui_line(cx - h, cy + h * 0.05f, cx - h * 0.3f, cy + h * 0.7f, s * 0.2f, c);
		ui_line(cx - h * 0.3f, cy + h * 0.7f, cx + h, cy - h * 0.65f, s * 0.2f, c);
		gfx_circle(cx - h * 0.3f, cy + h * 0.7f, s * 0.1f, c);
		break;
	case IC_POWER:
		gfx_circle(cx, cy + h * 0.1f, h * 0.9f, c);
		gfx_circle(cx, cy + h * 0.1f, h * 0.62f, under);
		gfx_rect(cx - s * 0.17f, cy - h * 1.1f, s * 0.34f, h * 0.9f, under);
		ui_rrect(cx - s * 0.07f, cy - h * 1.05f, s * 0.14f, h * 1.05f, s * 0.07f, c);
		break;
	case IC_VOLUME: // a speaker with two sound waves
		gfx_rect(cx - h, cy - h * 0.38f, h * 0.5f, h * 0.76f, c);
		gfx_tri(cx - h * 0.75f, cy, cx - h * 0.05f, cy - h * 0.95f, cx - h * 0.05f, cy + h * 0.95f, c);
		for (int i = 0; i < 2; i++) {
			float x = cx + h * (0.28f + 0.36f * (float)i), r = h * (0.4f + 0.3f * (float)i);
			ui_line(x, cy - r, x + h * 0.14f, cy, s * 0.13f, c);
			ui_line(x + h * 0.14f, cy, x, cy + r, s * 0.13f, c);
		}
		break;
	case IC_BARS: { // a little equaliser that moves while playing
		for (int i = 0; i < 3; i++) {
			float ph = (float)ui_frame * (0.13f + 0.04f * (float)i) + (float)i * 1.9f;
			float bh = s * (0.35f + 0.65f * (0.5f + 0.5f * sinf(ph)));
			if (under == 1) bh = s * (0.4f + 0.2f * (float)i); // "under == 1": frozen (paused)
			gfx_rect(cx - h + (float)i * s * 0.38f, cy + h - bh, s * 0.24f, bh, c);
		}
		break;
	}
	}
}
