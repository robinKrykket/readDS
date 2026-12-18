#include "art.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "plat.h"
#include "player.h"
#include "store.h"
#include "util.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_FAILURE_STRINGS
#include "stb_image.h"
#pragma GCC diagnostic pop

// Decoding needs several bytes of memory per pixel and the console has little to spare, so
// bigger pictures than this are treated as "no cover".
#define MAX_SRC_PIXELS (1700 * 1700)
#define KEEP_SCREENS 3 // full-screen images held at once (each is half a megabyte of texture)

enum { ST_IDLE, ST_QUEUED, ST_BUSY, ST_PIXELS, ST_LIVE, ST_FAILED };

typedef struct {
	int st;
	uint8_t* px; // delivered by the worker, consumed by art_update
	GfxImage* img;
	int w, h;
	unsigned used; // frame it was last asked for
} Slot;

static Slot thumbs[MAX_BOOKS], screens[MAX_BOOKS];
static PlatMutex lock;
static PlatThread thread;
static volatile bool quit;
static bool running;
static unsigned frame_no;

// --- picture processing (worker thread) ---------------------------------------------------------

// Average the source box behind each destination pixel: a clean downscale. Writes RGBA.
static void scale_box(const uint8_t* src, int sw, int cx, int cy, int cw, int ch, uint8_t* dst, int dstride, int dw, int dh)
{
	for (int dy = 0; dy < dh; dy++) {
		int y0 = cy + (int)((long long)dy * ch / dh), y1 = cy + (int)((long long)(dy + 1) * ch / dh);
		if (y1 <= y0) y1 = y0 + 1;
		for (int dx = 0; dx < dw; dx++) {
			int x0 = cx + (int)((long long)dx * cw / dw), x1 = cx + (int)((long long)(dx + 1) * cw / dw);
			if (x1 <= x0) x1 = x0 + 1;
			unsigned r = 0, g = 0, b = 0, n = (unsigned)((x1 - x0) * (y1 - y0));
			for (int y = y0; y < y1; y++) {
				const uint8_t* p = src + ((size_t)y * (size_t)sw + (size_t)x0) * 3;
				for (int x = x0; x < x1; x++, p += 3) {
					r += p[0];
					g += p[1];
					b += p[2];
				}
			}
			uint8_t* o = dst + ((size_t)dy * (size_t)dstride + (size_t)dx) * 4;
			o[0] = (uint8_t)(r / n);
			o[1] = (uint8_t)(g / n);
			o[2] = (uint8_t)(b / n);
			o[3] = 255;
		}
	}
}

#define BG_W 30
#define BG_H 50

static void blur_pass(uint8_t* img, uint8_t* tmp, int w, int h, int rad)
{
	for (int pass = 0; pass < 2; pass++) { // horizontal, then vertical
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				unsigned s[3] = {0, 0, 0}, n = 0;
				for (int k = -rad; k <= rad; k++) {
					int xx = pass == 0 ? x + k : x, yy = pass == 0 ? y : y + k;
					if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
					const uint8_t* p = img + (yy * w + xx) * 4;
					s[0] += p[0];
					s[1] += p[1];
					s[2] += p[2];
					n++;
				}
				uint8_t* o = tmp + (y * w + x) * 4;
				o[0] = (uint8_t)(s[0] / n);
				o[1] = (uint8_t)(s[1] / n);
				o[2] = (uint8_t)(s[2] / n);
				o[3] = 255;
			}
		memcpy(img, tmp, (size_t)w * (size_t)h * 4);
	}
}

// The left-screen picture: a darkened, blurred, zoomed copy of the cover filling the screen,
// with the whole cover on top at full width.
static void compose_screen(const uint8_t* src, int sw, int sh, uint8_t* out)
{
	// Background: crop the cover to the screen's shape, shrink it to almost nothing, blur.
	int cw = sw, ch = sh;
	if ((long long)sw * ART_H > (long long)sh * SCR_W) cw = (int)((long long)sh * SCR_W / ART_H);
	else ch = (int)((long long)sw * ART_H / SCR_W);
	if (cw < 1) cw = 1;
	if (ch < 1) ch = 1;
	static uint8_t small[BG_W * BG_H * 4], tmp[BG_W * BG_H * 4]; // worker thread only
	scale_box(src, sw, (sw - cw) / 2, (sh - ch) / 2, cw, ch, small, BG_W, BG_W, BG_H);
	blur_pass(small, tmp, BG_W, BG_H, 2);
	blur_pass(small, tmp, BG_W, BG_H, 2);
	for (int y = 0; y < ART_H; y++) {
		float fy = ((float)y + 0.5f) * BG_H / ART_H - 0.5f;
		if (fy < 0) fy = 0;
		int y0 = (int)fy, y1 = y0 + 1 < BG_H ? y0 + 1 : y0;
		float ty = fy - (float)y0;
		// Darker towards the top and bottom edges, where the caption sits.
		float edge = (float)y / (ART_H - 1) * 2 - 1;
		float dark = 0.50f * (1.0f - 0.35f * edge * edge);
		for (int x = 0; x < SCR_W; x++) {
			float fx = ((float)x + 0.5f) * BG_W / SCR_W - 0.5f;
			if (fx < 0) fx = 0;
			int x0 = (int)fx, x1 = x0 + 1 < BG_W ? x0 + 1 : x0;
			float tx = fx - (float)x0;
			const uint8_t *a = small + (y0 * BG_W + x0) * 4, *b = small + (y0 * BG_W + x1) * 4;
			const uint8_t *c = small + (y1 * BG_W + x0) * 4, *d = small + (y1 * BG_W + x1) * 4;
			uint8_t* o = out + (y * SCR_W + x) * 4;
			for (int k = 0; k < 3; k++) {
				float top = (float)a[k] + ((float)b[k] - (float)a[k]) * tx;
				float bot = (float)c[k] + ((float)d[k] - (float)c[k]) * tx;
				o[k] = (uint8_t)((top + (bot - top) * ty) * dark);
			}
			o[3] = 255;
		}
	}
	// Foreground: the whole cover, as wide as the screen (or as tall, for a very tall picture).
	int fw = SCR_W, fh = (int)((long long)sh * SCR_W / sw);
	if (fh > ART_H) {
		fh = ART_H;
		fw = (int)((long long)sw * ART_H / sh);
	}
	if (fw < 1) fw = 1;
	if (fh < 1) fh = 1;
	int ox = (SCR_W - fw) / 2, oy = (ART_H - fh) / 2;
	// A soft shadow so the cover lifts off its own blur.
	for (int i = 1; i <= 6; i++) {
		int rows[2] = {oy - i, oy + fh - 1 + i};
		for (int r = 0; r < 2; r++) {
			if (rows[r] < 0 || rows[r] >= ART_H) continue;
			uint8_t* o = out + (rows[r] * SCR_W + ox) * 4;
			int keep = 150 + i * 17; // of 256
			for (int x = 0; x < fw * 4; x++)
				if ((x & 3) != 3) o[x] = (uint8_t)(o[x] * keep >> 8);
		}
	}
	scale_box(src, sw, 0, 0, sw, sh, out + (oy * SCR_W + ox) * 4, SCR_W, fw, fh);
}

// Cache file: header, thumbnail pixels, screen pixels.
typedef struct {
	char magic[4];
	int32_t src_size, tw, th;
} CacheHead;
#define CACHE_MAGIC "RDA2"

static void cache_path(const Book* b, char* out, int cap)
{
	char key[700], hex[17];
	snprintf(key, sizeof(key), "%s/%s", b->dir, b->cover);
	hash_hex(key, hex);
	snprintf(out, (size_t)cap, "%s/covers/%s.bin", APP_DIR, hex);
}

// Load one of the two pictures of a book's cover, building the cache file first if needed.
static uint8_t* load_art(const Book* b, bool want_screen, int* w, int* h)
{
	char src_path[900], cpath[300];
	cover_path(b, src_path, sizeof(src_path));
	cache_path(b, cpath, sizeof(cpath));
	struct stat st;
	if (stat(src_path, &st) != 0) return NULL;
	const size_t screen_bytes = (size_t)SCR_W * ART_H * 4;

	FILE* f = fopen(cpath, "rb");
	if (f) {
		CacheHead hd;
		uint8_t* px = NULL;
		if (fread(&hd, sizeof(hd), 1, f) == 1 && !memcmp(hd.magic, CACHE_MAGIC, 4) && hd.src_size == (int32_t)st.st_size &&
			hd.tw >= 1 && hd.th >= 1 && hd.tw <= THUMB_MAX && hd.th <= THUMB_MAX) {
			size_t tbytes = (size_t)hd.tw * (size_t)hd.th * 4;
			size_t need = want_screen ? screen_bytes : tbytes;
			if (!want_screen || fseek(f, (long)tbytes, SEEK_CUR) == 0) {
				px = malloc(need);
				// In modest bites, so the audio thread's own reads can slip in between.
				for (size_t got = 0; px && got < need;) {
					size_t bite = need - got < 32768 ? need - got : 32768;
					if (fread(px + got, 1, bite, f) != bite) {
						free(px);
						px = NULL;
					}
					got += bite;
				}
			}
			*w = want_screen ? SCR_W : hd.tw;
			*h = want_screen ? ART_H : hd.th;
		}
		fclose(f);
		if (px) return px;
	}

	int sw = 0, sh = 0, comp = 0;
	if (!stbi_info(src_path, &sw, &sh, &comp) || sw < 1 || sh < 1 || (long long)sw * sh > MAX_SRC_PIXELS) return NULL;
	uint8_t* src = stbi_load(src_path, &sw, &sh, &comp, 3);
	if (!src) return NULL;

	CacheHead hd;
	memcpy(hd.magic, CACHE_MAGIC, 4);
	hd.src_size = (int32_t)st.st_size;
	hd.tw = THUMB_MAX;
	hd.th = (int32_t)((long long)sh * THUMB_MAX / sw);
	if (hd.th > THUMB_MAX) {
		hd.th = THUMB_MAX;
		hd.tw = (int32_t)((long long)sw * THUMB_MAX / sh);
	}
	if (hd.tw < 1) hd.tw = 1;
	if (hd.th < 1) hd.th = 1;
	size_t tbytes = (size_t)hd.tw * (size_t)hd.th * 4;
	uint8_t* thumb = malloc(tbytes);
	uint8_t* screen = malloc(screen_bytes);
	if (thumb && screen) {
		scale_box(src, sw, 0, 0, sw, sh, thumb, hd.tw, hd.tw, hd.th);
		compose_screen(src, sw, sh, screen);
		f = fopen(cpath, "wb");
		if (f) {
			bool ok = fwrite(&hd, sizeof(hd), 1, f) == 1 && fwrite(thumb, 1, tbytes, f) == tbytes && fwrite(screen, 1, screen_bytes, f) == screen_bytes;
			ok = fclose(f) == 0 && ok;
			if (!ok) remove(cpath);
		}
	}
	stbi_image_free(src);
	if (!thumb || !screen) {
		free(thumb);
		free(screen);
		return NULL;
	}
	*w = want_screen ? SCR_W : hd.tw;
	*h = want_screen ? ART_H : hd.th;
	free(want_screen ? thumb : screen);
	return want_screen ? screen : thumb;
}

// --- worker -------------------------------------------------------------------------------------

static void worker(void* arg)
{
	(void)arg;
	while (!quit) {
		// The big left-screen picture first: it is what the user is looking at.
		Slot* s = NULL;
		int book = -1;
		bool want_screen = false;
		plat_lock(&lock);
		for (int pass = 0; pass < 2 && !s; pass++) {
			Slot* arr = pass == 0 ? screens : thumbs;
			for (int i = 0; i < nbooks; i++)
				if (arr[i].st == ST_QUEUED) {
					s = &arr[i];
					book = i;
					want_screen = pass == 0;
					s->st = ST_BUSY;
					break;
				}
		}
		plat_unlock(&lock);
		if (s) {
			int w = 0, h = 0;
			uint8_t* px = load_art(&books[book], want_screen, &w, &h);
			plat_lock(&lock);
			s->px = px;
			s->w = w;
			s->h = h;
			s->st = px ? ST_PIXELS : ST_FAILED;
			plat_unlock(&lock);
			continue;
		}
		// Nothing to draw: use the quiet time to measure chapters.
		if (!store_probe_step()) {
			plat_sleep_ms(60);
		} else {
			// While a book is playing the SD card belongs to the audio: measure slowly.
			for (int i = 0; i < 20 && !quit && player_active(); i++) plat_sleep_ms(100);
			plat_sleep_ms(5);
		}
	}
}

void art_init(void)
{
	plat_mutex_init(&lock);
	for (int i = 0; i < nbooks; i++)
		if (!books[i].cover) thumbs[i].st = screens[i].st = ST_FAILED;
	// Below the UI thread: covers and chapter lengths fill in whenever drawing is idle.
	running = plat_thread_start(&thread, worker, NULL, 64 * 1024, 1);
}

bool art_exit(void)
{
	if (running) {
		quit = true;
		if (!plat_thread_join_timeout(&thread, 4000)) return false;
		running = false;
	}
	for (int i = 0; i < MAX_BOOKS; i++) {
		Slot* arr[2] = {&thumbs[i], &screens[i]};
		for (int k = 0; k < 2; k++) {
			if (arr[k]->img) gfx_image_free(arr[k]->img);
			free(arr[k]->px);
			memset(arr[k], 0, sizeof(Slot));
		}
	}
	return true;
}

void art_update(void)
{
	frame_no++;
	plat_lock(&lock);
	int live = 0;
	for (int i = 0; i < nbooks; i++) {
		Slot* arr[2] = {&thumbs[i], &screens[i]};
		for (int k = 0; k < 2; k++) {
			Slot* s = arr[k];
			if (s->st == ST_PIXELS) {
				s->img = gfx_image_new(s->w, s->h, s->px);
				free(s->px);
				s->px = NULL;
				s->st = s->img ? ST_LIVE : ST_FAILED;
				s->used = frame_no;
			}
		}
		if (screens[i].st == ST_LIVE) live++;
	}
	// Keep only the few most recently shown full-screen pictures in memory.
	while (live > KEEP_SCREENS) {
		int old = -1;
		for (int i = 0; i < nbooks; i++)
			if (screens[i].st == ST_LIVE && (old < 0 || screens[i].used < screens[old].used)) old = i;
		if (old < 0 || frame_no - screens[old].used < 4) break; // on screen right now
		gfx_image_free(screens[old].img);
		screens[old].img = NULL;
		screens[old].st = ST_IDLE;
		live--;
	}
	plat_unlock(&lock);
}

static const GfxImage* ask(Slot* s)
{
	const GfxImage* img = NULL;
	plat_lock(&lock);
	if (s->st == ST_IDLE && running) s->st = ST_QUEUED;
	if (s->st == ST_LIVE) {
		s->used = frame_no;
		img = s->img;
	}
	plat_unlock(&lock);
	return img;
}

const GfxImage* art_screen(int book)
{
	if (book < 0 || book >= nbooks) return NULL;
	return ask(&screens[book]);
}

const GfxImage* art_thumb(int book, int* w, int* h)
{
	if (book < 0 || book >= nbooks) return NULL;
	const GfxImage* img = ask(&thumbs[book]);
	if (img) {
		*w = thumbs[book].w;
		*h = thumbs[book].h;
	}
	return img;
}

bool art_screen_pending(int book)
{
	if (book < 0 || book >= nbooks || !running) return false;
	plat_lock(&lock);
	int st = screens[book].st;
	plat_unlock(&lock);
	return st == ST_IDLE || st == ST_QUEUED || st == ST_BUSY || st == ST_PIXELS;
}
