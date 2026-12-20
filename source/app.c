#include "app.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "art.h"
#include "plat.h"
#include "player.h"
#include "store.h"
#include "ui.h"
#include "util.h"

typedef enum { SC_HOME, SC_BOOKS, SC_PLAYER, SC_CHAPTERS, SC_SETTINGS } Screen;

#define HOLD_L_MS 3000       // hold L this long: back to the chapter start / previous chapter
#define HOLD_R_MS 5000       // hold R this long: next chapter
#define SAVE_EVERY_MS 15000  // position is written this often while playing
#define REWIND_AFTER_MS 300000
#define REWIND_SEC 10
#define CAROUSEL_HOLD 180    // frames a cover stays up (3 s)
#define FADE_FRAMES 36       // cover crossfade (0.6 s)
#define LONG_PRESS 36        // frames (0.6 s)
#define C_ON_ACC 0x04121EFFu // text and icons on top of the accent colour

static Screen screen = SC_HOME, player_back = SC_HOME;
static float trans = 1; // 0..1 fade-in of the current screen
static uint64_t now_ms;
static PlInfo pi;
static int loaded = -1; // book in the player, -1 = none
static uint64_t paused_since, last_save_ms;
static bool err_shown, quit_requested;
static bool lid_was_open = true;
static bool hold_awake; // see app_hold_awake

static int order[MAX_BOOKS];  // shelf order
static int recent[MAX_BOOKS]; // most recently played first
static int sel_book = -1;     // selected on the shelf
static int sheet_book = -1;   // book whose options sheet is open
enum { SL_NONE, SL_SPEED, SL_BOOST };
static int slider_mode;  // which slider sheet is open in the player
static bool slider_drag;

static char toast_msg[160];
static int toast_t;

static void toast(const char* msg)
{
	str_copy(toast_msg, sizeof(toast_msg), msg);
	toast_t = 150;
}

// --- touch gestures -----------------------------------------------------------------------------

static struct {
	bool active, moved, longed;
	bool tap, longpress; // events, true for one frame
	int x0, y0, x, y, px, py, frames;
} T;

static void touch_update(const Input* in)
{
	T.tap = T.longpress = false;
	if (in->down & K_TOUCH) {
		T.active = true;
		T.moved = T.longed = false;
		T.x0 = T.x = T.px = in->tx;
		T.y0 = T.y = T.py = in->ty;
		T.frames = 0;
	} else if (T.active && (in->held & K_TOUCH)) {
		T.px = T.x;
		T.py = T.y;
		T.x = in->tx;
		T.y = in->ty;
		T.frames++;
		if (abs(T.x - T.x0) > 8 || abs(T.y - T.y0) > 8) T.moved = true;
		if (!T.moved && !T.longed && T.frames >= LONG_PRESS) T.longed = T.longpress = true;
	} else if (T.active) {
		T.active = false;
		if (!T.moved && !T.longed) T.tap = true;
	}
}

static bool in_rect(int px, int py, float x, float y, float w, float h)
{
	return (float)px >= x && (float)px < x + w && (float)py >= y && (float)py < y + h;
}
static bool hit(float x, float y, float w, float h) { return T.tap && in_rect(T.x0, T.y0, x, y, w, h); }
static bool pressing(float x, float y, float w, float h) { return T.active && !T.moved && in_rect(T.x0, T.y0, x, y, w, h); }

typedef struct {
	float y, vel, max;
	bool grab;
} Scroll;

static void scroll_update(Scroll* s, float top, float content_h)
{
	s->max = content_h - ((float)MENU_H - top);
	if (s->max < 0) s->max = 0;
	if (T.active && T.frames == 0 && (float)T.y0 >= top) s->grab = true;
	if (!T.active) s->grab = false;
	if (s->grab && T.moved) {
		float d = (float)(T.py - T.y);
		s->y += d;
		s->vel = d;
	} else if (!T.active) {
		s->y += s->vel;
		s->vel *= 0.93f;
		if (fabsf(s->vel) < 0.15f) s->vel = 0;
	} else {
		s->vel = 0;
	}
	if (s->y < 0) { s->y = 0; s->vel = 0; }
	if (s->y > s->max) { s->y = s->max; s->vel = 0; }
}

static Scroll sc_books, sc_chapters, sc_settings;

// --- library helpers ----------------------------------------------------------------------------

static bool started(const Book* b) { return b->last_played > 0 || b->cur > 0 || b->ch[b->cur].pos > 0 || b->finished; }

// How much of the book has been listened to, 0..1: everything before the current chapter plus
// the position in it, by time when every chapter's length is known, else by chapter count.
static float book_frac(const Book* b)
{
	if (b->finished) return 1;
	double total = 0, done = 0;
	bool all = true;
	for (int i = 0; i < b->nch; i++) {
		int d = b->ch[i].dur;
		if (d <= 0) { all = false; break; }
		total += d;
		if (i < b->cur) done += d;
		else if (i == b->cur) done += b->ch[i].pos < d ? b->ch[i].pos : d;
	}
	if (all && total > 0) return (float)(done / total);
	const Chapter* c = &b->ch[b->cur];
	float f = (float)b->cur;
	if (c->dur > 0) f += (float)(c->pos < c->dur ? c->pos : c->dur) / (float)c->dur;
	return f / (float)b->nch;
}

static int pct(float f)
{
	int p = (int)(f * 100 + 0.5f);
	if (p == 100 && f < 0.9995f) p = 99; // only a finished book reads 100
	return p;
}

static int cmp_az(const void* a, const void* b) { return str_natcmp(books[*(const int*)a].dir, books[*(const int*)b].dir); }
static int cmp_recent(const void* a, const void* b)
{
	long long la = books[*(const int*)a].last_played, lb = books[*(const int*)b].last_played;
	if (la != lb) return la > lb ? -1 : 1;
	return cmp_az(a, b);
}

static void rebuild_orders(void)
{
	for (int i = 0; i < nbooks; i++) order[i] = recent[i] = i;
	qsort(recent, (size_t)nbooks, sizeof(int), cmp_recent);
	qsort(order, (size_t)nbooks, sizeof(int), settings.sort == SORT_AZ ? cmp_az : cmp_recent);
}

// --- playback -----------------------------------------------------------------------------------

static bool pl_live(void) { return pi.state == PL_PLAYING || pi.state == PL_PAUSED || pi.state == PL_LOADING; }

static void save_now(void)
{
	if (loaded >= 0 && pi.state == PL_PLAYING) books[loaded].last_played = (long long)time(NULL);
	store_touch();
	store_flush();
	last_save_ms = now_ms;
}

static void start_chapter(int bi, int ci, int pos, bool play)
{
	Book* b = &books[bi];
	if (ci < 0 || ci >= b->nch) return;
	Chapter* c = &b->ch[ci];
	if (pos < 0 || (c->dur > 0 && pos > c->dur - 5)) pos = 0; // saved at the very end: start it again
	char path[900];
	chapter_path(b, ci, path, sizeof(path));
	player_play(path, pos, !play);
	player_get(&pi);
	loaded = bi;
	b->cur = ci;
	c->pos = pos;
	b->finished = false;
	b->last_played = (long long)time(NULL);
	paused_since = play ? 0 : now_ms;
	err_shown = false;
	save_now();
}

static void resume_play(void)
{
	if (settings.rewind && paused_since && now_ms - paused_since >= REWIND_AFTER_MS)
		player_seek(pi.pos > REWIND_SEC ? pi.pos - REWIND_SEC : 0);
	player_set_paused(false);
	paused_since = 0;
	books[loaded].last_played = (long long)time(NULL);
}

static void restart_loaded(void)
{
	Book* b = &books[loaded];
	if (b->finished) start_chapter(loaded, 0, 0, true);
	else start_chapter(loaded, b->cur, b->ch[b->cur].pos, true);
}

static void toggle_pause(void)
{
	if (loaded < 0) return;
	if (pi.state == PL_PLAYING || pi.state == PL_LOADING) {
		player_set_paused(true);
		paused_since = now_ms;
		save_now();
	} else if (pi.state == PL_PAUSED) {
		resume_play();
	} else {
		restart_loaded();
	}
	player_get(&pi);
}

// Open a book in the player and start (or carry on) playing it.
static void open_book(int bi)
{
	Book* b = &books[bi];
	if (loaded == bi && pl_live()) {
		if (pi.state == PL_PAUSED) resume_play();
	} else {
		int ci = b->finished ? 0 : b->cur, pos = b->finished ? 0 : b->ch[ci].pos;
		if (b->finished)
			for (int i = 0; i < b->nch; i++) b->ch[i].pos = 0;
		if (settings.rewind && pos > 0 && b->last_played > 0 && (long long)time(NULL) - b->last_played >= REWIND_AFTER_MS / 1000)
			pos = pos > REWIND_SEC ? pos - REWIND_SEC : 0;
		start_chapter(bi, ci, pos, true);
	}
	player_back = screen == SC_PLAYER || screen == SC_CHAPTERS ? player_back : screen;
	screen = SC_PLAYER;
	trans = 0;
}

static void next_chapter(void)
{
	if (loaded < 0) return;
	Book* b = &books[loaded];
	if (b->cur + 1 >= b->nch) {
		toast("This is the last chapter");
		return;
	}
	b->ch[b->cur].pos = 0;
	start_chapter(loaded, b->cur + 1, 0, pi.state != PL_PAUSED);
}

// Back to the start of this chapter, or to the previous one when already near its start.
static void chapter_back(void)
{
	if (loaded < 0) return;
	Book* b = &books[loaded];
	if (pl_live() && pi.pos > 5) {
		player_seek(0);
	} else if (b->cur > 0) {
		b->ch[b->cur].pos = 0;
		start_chapter(loaded, b->cur - 1, 0, pi.state != PL_PAUSED);
	} else if (pl_live()) {
		player_seek(0);
	}
}

static void seek_rel(int delta)
{
	if (loaded < 0 || !pl_live()) return;
	double np = pi.pos + delta;
	if (np < 0) np = 0;
	if (pi.dur > 0 && np >= pi.dur - 1) {
		next_chapter(); // skipping past the end carries on into the next chapter
		return;
	}
	player_seek(np);
	player_get(&pi);
}

static void chapter_ended(void)
{
	Book* b = &books[loaded];
	b->ch[b->cur].pos = 0;
	if (b->cur + 1 < b->nch) {
		bool stop = settings.stop_eoc;
		if (stop) {
			settings.stop_eoc = false; // one shot
			settings_touch();
			toast("Stopped at the end of the chapter");
		}
		start_chapter(loaded, b->cur + 1, 0, !stop);
	} else {
		b->finished = true;
		player_stop();
		player_get(&pi);
		toast("Book finished");
		save_now();
	}
}

// Once per frame: copy the player's position into the library and react to what it did.
static void player_sync(void)
{
	player_get(&pi);
	if (loaded < 0) return;
	Book* b = &books[loaded];
	Chapter* c = &b->ch[b->cur];
	if (pi.state == PL_PLAYING || pi.state == PL_PAUSED) {
		c->pos = (int)pi.pos;
		if (pi.dur > 0) c->dur = (int)(pi.dur + 0.5);
	}
	if (pi.state == PL_PAUSED && !paused_since) paused_since = now_ms; // paused by the lid closing
	if (pi.state == PL_PLAYING) {
		paused_since = 0;
		if (now_ms - last_save_ms >= SAVE_EVERY_MS) {
			// A small in-place write, not a full save: rewriting state.tsv holds the SD card
			// long enough to make the audio (which is read from the same card) stutter.
			b->last_played = (long long)time(NULL);
			store_quick_save(b);
			last_save_ms = now_ms;
		}
	}
	if (pi.state == PL_ENDED) chapter_ended();
	if (pi.state == PL_ERROR && !err_shown) {
		err_shown = true;
		toast(pi.err[0] ? pi.err : "Playback failed.");
	}
}

// L / R: a tap skips; holding L goes back a chapter, holding R goes on to the next.
static void shoulder(const Input* in)
{
	static uint64_t l_since, r_since; // when the current hold began (0 = not held)
	static bool l_done, r_done;       // long-press action already fired for this hold
	// Open and closed are separate settings: skipping while open, and one of three jobs while shut.
	bool closed = !lid_was_open;
	if (closed && settings.lid_mode == LID_BOTH_PAUSE) {
		// Play / pause needs L and R down together: one button alone gets pressed in a pocket.
		// It fires once per squeeze, and both must be let go before it can fire again.
		static bool armed = true;
		bool both = (in->held & K_L) && (in->held & K_R);
		if (both && armed && loaded >= 0) {
			toggle_pause();
			hold_awake = pi.state == PL_PAUSED;
		}
		if (both) armed = false;
		else if (!(in->held & (K_L | K_R))) armed = true;
		l_since = r_since = 0;
		return;
	}
	bool skip_on = closed ? settings.lid_mode == LID_SKIP : settings.lr_on;
	if (!skip_on || loaded < 0) {
		l_since = r_since = 0;
		return;
	}
	if (in->down & K_L) { l_since = now_ms ? now_ms : 1; l_done = false; }
	if (l_since && !(in->held & K_L)) {
		if (!l_done) seek_rel(-settings.skip_back);
		l_since = 0;
	} else if (l_since && !l_done && now_ms - l_since >= HOLD_L_MS) {
		l_done = true;
		chapter_back();
	}
	if (in->down & K_R) { r_since = now_ms ? now_ms : 1; r_done = false; }
	if (r_since && !(in->held & K_R)) {
		if (!r_done) seek_rel(settings.skip_fwd);
		r_since = 0;
	} else if (r_since && !r_done && now_ms - r_since >= HOLD_R_MS) {
		r_done = true;
		next_chapter();
	}
}

// --- auto shutoff -------------------------------------------------------------------------------

static bool shutoff_fired;
static uint64_t lid_closed_at;

bool app_shutoff_fired(void) { return shutoff_fired; }
bool app_hold_awake(void) { return hold_awake; }

void app_lid(bool open, uint64_t now)
{
	if (open) {
		if (shutoff_fired) {
			shutoff_fired = false;
			toast("Auto shutoff paused playback");
		}
		lid_was_open = true;
		hold_awake = false;
		return;
	}
	if (lid_was_open) {
		lid_was_open = false;
		lid_closed_at = now;
		save_now();
	}
	if (shutoff_fired || settings.shutoff_min <= 0) return;
	if (now - lid_closed_at < (uint64_t)settings.shutoff_min * 60000ULL) return;
	if (player_active()) {
		player_set_paused(true);
		paused_since = now;
		player_sync();
		save_now();
	} else if (!hold_awake) {
		return;
	}
	// Also ends the wait after a button pause, so a forgotten console doesn't run flat.
	hold_awake = false;
	shutoff_fired = true;
}

// --- the left screen ----------------------------------------------------------------------------

static int left_cur = -1, left_prev = -1; // book shown, and the one it is fading in over
static float left_t = 1;
static int left_wait, car_idx, car_timer;

static bool previewing(void) { return screen == SC_BOOKS && sel_book >= 0; }

static void left_update(void)
{
	bool carousel = !previewing() && loaded < 0 && nbooks > 1;
	if (carousel && left_t >= 1) {
		car_timer++;
		if (car_timer >= CAROUSEL_HOLD) {
			int next = recent[(car_idx + 1) % nbooks];
			art_screen(next); // start loading it; change over once it is ready
			if (!art_screen_pending(next) || car_timer >= CAROUSEL_HOLD + 300) {
				car_idx = (car_idx + 1) % nbooks;
				car_timer = 0;
			}
		}
	} else if (!carousel) {
		car_timer = 0;
	}
	int target = previewing() ? sel_book : loaded >= 0 ? loaded : nbooks ? recent[car_idx % nbooks] : -1;
	if (target != left_cur && left_t >= 1) {
		art_screen(target);
		if (art_screen_pending(target) && left_wait < 90) {
			left_wait++; // give the picture a moment so it doesn't pop in after the fade
		} else {
			left_prev = left_cur;
			left_cur = target;
			left_t = 0;
			left_wait = 0;
		}
	}
	if (left_t < 1) {
		left_t += 1.0f / FADE_FRAMES;
		if (left_t >= 1) { left_t = 1; left_prev = -1; }
	}
}

static void draw_caption(const char* l1, const char* l2, float a)
{
	if (a <= 0) return;
	const float sc = 0.5f, maxw = SCR_W - 36;
	float w1 = gfx_text_width(l1, sc), w2 = gfx_text_width(l2, sc);
	float w = (w1 > w2 ? w1 : w2);
	if (w > maxw) w = maxw;
	float bw = w + 20, bx = (SCR_W - bw) / 2, by = ART_H - 64;
	gfx_rect(bx, by, bw, 44, ui_alpha(0x000000C8u, a));
	ui_text_fit(l1, SCR_W / 2, by + 5, maxw, sc, ui_alpha(C_TEXT, a), 1);
	ui_text_fit(l2, SCR_W / 2, by + 23, maxw, sc, ui_alpha(C_TEXT, a), 1);
}

static void draw_left_book(int bi, float a, float cap_a)
{
	const Book* b = &books[bi];
	const GfxImage* img = art_screen(bi);
	if (img) {
		gfx_image_draw(img, 0, 0, SCR_W, ART_H, a);
	} else {
		// No cover (or still loading): a plain book with its title.
		gfx_rect_vgrad(0, 0, SCR_W, ART_H, ui_alpha(0x18222EFFu, a), ui_alpha(C_BG, a));
		ui_glow(36, 78, 168, 224, 10, C_ACC, 0.8f * a);
		ui_rrect(36, 78, 168, 224, 10, ui_alpha(C_CARD, a));
		gfx_rect(50, 78, 2, 224, ui_alpha(C_CARD2, a));
		ui_icon(IC_BOOKS, SCR_W / 2 + 6, 122, 30, ui_alpha(C_ACC, a), 0);
		ui_text_wrap(b->dir, 62, 160, 132, TS_BIG, ui_alpha(C_TEXT, a), 6, 19, true);
	}
	char l2[48];
	if (previewing() && sel_book == bi) {
		if (b->finished) snprintf(l2, sizeof(l2), "Finished");
		else if (!started(b)) snprintf(l2, sizeof(l2), "Not started");
		else snprintf(l2, sizeof(l2), "%d%% listened", pct(book_frac(b)));
		draw_caption(b->dir, l2, cap_a);
	} else {
		if (b->finished) snprintf(l2, sizeof(l2), "Finished");
		else fmt_time(b->ch[b->cur].pos, l2, sizeof(l2));
		draw_caption(b->ch[b->cur].name, l2, cap_a);
	}
}

void app_draw_art(void)
{
	gfx_rect(0, 0, SCR_W, ART_H, 0x000000FFu);
	if (!nbooks) {
		gfx_rect_vgrad(0, 0, SCR_W, ART_H, 0x18222EFFu, C_BG);
		ui_icon(IC_BOOKS, SCR_W / 2, 140, 44, C_ACC, 0);
		ui_text_center("No audiobooks yet", SCR_W / 2, 186, TS_BIG, C_TEXT);
		ui_text_wrap("Put a folder for each book in /audiobooks on the SD card, with one MP3 per chapter and a JPG cover.", 24, 214, SCR_W - 48, TS_SMALL, C_TEXT2, 5, 14, true);
		return;
	}
	float t = ui_ease(left_t);
	// The old caption fades out over the first half, the new one in over the second.
	if (left_prev >= 0 && left_t < 1) draw_left_book(left_prev, 1, 1 - left_t * 2);
	if (left_cur >= 0) draw_left_book(left_cur, t, left_t * 2 - 1);
}

// --- the menu screen: shared pieces -------------------------------------------------------------

static void go(Screen s)
{
	screen = s;
	trans = 0;
}

static bool mini_visible(void) { return loaded >= 0 && (screen == SC_HOME || screen == SC_BOOKS || screen == SC_SETTINGS); }
#define MINI_X 10.0f
#define MINI_Y 274.0f
#define MINI_W 220.0f
#define MINI_H 38.0f

static void draw_back(void)
{
	bool p = pressing(0, 0, 52, 48);
	gfx_circle(26, 24, 15, p ? C_CARD2 : C_CARD);
	ui_icon(IC_BACK, 25, 24, 11, C_TEXT, 0);
}
static bool back_hit(void) { return hit(0, 0, 52, 48); }

static void draw_header(const char* title)
{
	gfx_rect(0, 0, SCR_W, 48, C_BG);
	draw_back();
	ui_text_center(title, SCR_W / 2, 15, TS_BIG, C_TEXT);
}

static void draw_mini(void)
{
	const Book* b = &books[loaded];
	bool playing = pi.state == PL_PLAYING || pi.state == PL_LOADING;
	ui_glow(MINI_X, MINI_Y, MINI_W, MINI_H, MINI_H / 2, C_ACC, playing ? 0.55f + 0.25f * ui_pulse() : 0.3f);
	ui_rrect(MINI_X, MINI_Y, MINI_W, MINI_H, MINI_H / 2, pressing(MINI_X, MINI_Y, MINI_W - 44, MINI_H) ? C_CARD2 : C_CARD);
	ui_icon(IC_BARS, MINI_X + 22, MINI_Y + MINI_H / 2, 12, C_ACC, playing ? 0 : 1);
	ui_text_fit(b->ch[b->cur].name, MINI_X + 38, MINI_Y + 5, MINI_W - 90, TS_SMALL, C_TEXT, 0);
	char t[24];
	fmt_time(b->ch[b->cur].pos, t, sizeof(t));
	ui_text(t, MINI_X + 38, MINI_Y + 20, 0.36f, C_TEXT2);
	gfx_circle(MINI_X + MINI_W - 21, MINI_Y + MINI_H / 2, 14, C_ACC);
	ui_icon(playing ? IC_PAUSE : IC_PLAY, MINI_X + MINI_W - 21 + (playing ? 0 : 1), MINI_Y + MINI_H / 2, 11, C_ON_ACC, 0);
}

static void draw_toast(void)
{
	if (toast_t <= 0) return;
	float a = toast_t < 20 ? (float)toast_t / 20 : 1;
	ui_glow(14, 8, SCR_W - 28, 36, 12, C_ACC, 0.5f * a);
	ui_rrect(14, 8, SCR_W - 28, 36, 12, ui_alpha(0x262633FFu, a));
	bool two = gfx_text_width(toast_msg, TS_SMALL) > SCR_W - 48;
	ui_text_wrap(toast_msg, 24, two ? 13 : 19, SCR_W - 48, TS_SMALL, ui_alpha(C_TEXT, a), 2, 13, true);
}

// --- home ---------------------------------------------------------------------------------------

#define CONT_X 12.0f
#define CONT_Y 56.0f
#define CONT_W 216.0f
#define CONT_H 104.0f
#define CARD_Y 172.0f
#define CARD_H 92.0f

static int continue_book(void) { return loaded >= 0 ? loaded : nbooks ? recent[0] : -1; }

static void draw_thumb_fit(int bi, float x, float y, float box)
{
	int w = 0, h = 0;
	const GfxImage* img = art_thumb(bi, &w, &h);
	if (img) {
		float s = box / THUMB_MAX, dw = (float)w * s, dh = (float)h * s;
		gfx_image_draw(img, x + (box - dw) / 2, y + (box - dh) / 2, dw, dh, 1);
	} else {
		ui_rrect(x + box * 0.12f, y, box * 0.76f, box, 5, C_CARD2);
		ui_icon(IC_BOOKS, x + box / 2, y + box / 2, box * 0.3f, C_DIM, 0);
	}
}

static void home_update(void)
{
	if (hit(SCR_W - 52, 0, 52, 52)) {
		quit_requested = true;
		return;
	}
	int cb = continue_book();
	if (cb >= 0 && hit(CONT_X, CONT_Y, CONT_W, CONT_H)) open_book(cb);
	else if (hit(12, CARD_Y, 104, CARD_H)) {
		rebuild_orders();
		sel_book = -1;
		sc_books.y = sc_books.vel = 0;
		go(SC_BOOKS);
	} else if (hit(124, CARD_Y, 104, CARD_H)) {
		sc_settings.y = sc_settings.vel = 0;
		go(SC_SETTINGS);
	}
}

static void draw_card(float x, float y, float w, float h, Icon ic, const char* label, const char* sub)
{
	bool p = pressing(x, y, w, h);
	float in = p ? 2 : 0;
	ui_rrect(x + in, y + in, w - 2 * in, h - 2 * in, 14, p ? C_CARD2 : C_CARD);
	ui_icon(ic, x + w / 2, y + 30, 24, C_ACC, p ? C_CARD2 : C_CARD);
	ui_text_center(label, x + w / 2, y + 50, TS_BODY, C_TEXT);
	ui_text_center(sub, x + w / 2, y + 68, 0.36f, C_TEXT2);
}

static void home_draw(void)
{
	ui_text("read", 16, 14, TS_TITLE, C_TEXT);
	ui_text("DS", 16 + gfx_text_width("read", TS_TITLE), 14, TS_TITLE, C_ACC);
	bool pq = pressing(SCR_W - 52, 0, 52, 52);
	gfx_circle(SCR_W - 28, 26, 15, pq ? C_CARD2 : C_CARD);
	ui_icon(IC_POWER, SCR_W - 28, 26, 13, C_TEXT2, pq ? C_CARD2 : C_CARD);

	int cb = continue_book();
	bool p = cb >= 0 && pressing(CONT_X, CONT_Y, CONT_W, CONT_H);
	ui_glow(CONT_X, CONT_Y, CONT_W, CONT_H, 16, C_ACC, cb >= 0 ? 0.45f + 0.2f * ui_pulse() : 0.2f);
	ui_rrect(CONT_X, CONT_Y, CONT_W, CONT_H, 16, p ? C_CARD2 : C_CARD);
	if (cb < 0) {
		ui_text_center("No audiobooks yet", SCR_W / 2, CONT_Y + 18, TS_BODY, C_TEXT);
		ui_text_wrap("Put one folder per book in /audiobooks on the SD card.", CONT_X + 16, CONT_Y + 42, CONT_W - 32, TS_SMALL, C_TEXT2, 3, 14, true);
	} else {
		const Book* b = &books[cb];
		draw_thumb_fit(cb, CONT_X + 12, CONT_Y + 16, 72);
		float tx = CONT_X + 96, tw = CONT_W - 96 - 12;
		bool playing = loaded == cb && (pi.state == PL_PLAYING || pi.state == PL_LOADING);
		ui_text(playing ? "NOW PLAYING" : started(b) ? "CONTINUE" : "START LISTENING", tx, CONT_Y + 13, 0.34f, C_ACC);
		int lines = ui_text_wrap(b->dir, tx, CONT_Y + 27, tw, TS_BODY, C_TEXT, 2, 15, false);
		ui_text_fit(b->finished ? "Finished" : b->ch[b->cur].name, tx, CONT_Y + 29 + (float)lines * 15, tw, 0.38f, C_TEXT2, 0);
		float f = book_frac(b);
		char t[16];
		snprintf(t, sizeof(t), "%d%%", pct(f));
		ui_bar(tx, CONT_Y + 86, tw - 34, 4, f, C_ACC, C_TRACK);
		ui_text_right(t, tx + tw, CONT_Y + 80, 0.36f, C_TEXT2);
	}
	char sub[32];
	snprintf(sub, sizeof(sub), nbooks == 1 ? "%d book" : "%d books", nbooks);
	draw_card(12, CARD_Y, 104, CARD_H, IC_BOOKS, "Books", sub);
	draw_card(124, CARD_Y, 104, CARD_H, IC_GEAR, "Settings", "Skips and timers");
}

// --- books (the shelf) --------------------------------------------------------------------------

#define SHELF_TOP 84.0f
#define ROW_H 138.0f
#define CELL_W 96.0f

static float cell_x(int i) { return (i % 2) ? 128.0f : 16.0f; }
static float cell_top(int i) { return SHELF_TOP + 14 + (float)(i / 2) * ROW_H - sc_books.y; }

static int book_at(int px, int py)
{
	if ((float)py < SHELF_TOP) return -1;
	for (int i = 0; i < nbooks; i++)
		if (in_rect(px, py, cell_x(i), cell_top(i) - 6, CELL_W, CELL_W + 26)) return order[i];
	return -1;
}

static void books_update(void)
{
	if (back_hit()) {
		sel_book = -1;
		go(SC_HOME);
		return;
	}
	for (int s = 0; s < 2; s++)
		if (hit(50 + (float)s * 70, 46, 70, 30) && settings.sort != s) {
			settings.sort = s;
			settings_touch();
			store_flush();
			rebuild_orders();
			sc_books.y = sc_books.vel = 0;
		}
	int rows = (nbooks + 1) / 2;
	scroll_update(&sc_books, SHELF_TOP, 14 + (float)rows * ROW_H + (mini_visible() ? 44 : 4));
	if (T.longpress) {
		int b = book_at(T.x0, T.y0);
		if (b >= 0) {
			sel_book = b;
			sheet_book = b;
		}
	} else if (T.tap && (float)T.y0 >= SHELF_TOP) {
		int b = book_at(T.x0, T.y0);
		if (b >= 0 && b == sel_book) open_book(b); // second tap opens
		else sel_book = b;                         // first tap selects; a tap on nothing clears
	}
}

static void books_draw(void)
{
	if (!nbooks) ui_text_wrap("No audiobooks yet. Put one folder per book in /audiobooks on the SD card.", 24, 130, SCR_W - 48, TS_SMALL, C_TEXT2, 4, 14, true);
	for (int i = 0; i < nbooks; i++) {
		float top = cell_top(i), ledge = top + CELL_W;
		if (top > MENU_H || top + ROW_H < SHELF_TOP) continue;
		if (i % 2 == 0) {
			// The shelf: a thin dark ledge with the neon glow underneath.
			gfx_rect_vgrad(16, ledge + 4, SCR_W - 32, 14, ui_alpha(C_ACC, 0.30f), ui_alpha(C_ACC, 0));
			ui_rrect(8, ledge, SCR_W - 16, 5, 2.5f, 0x2B2B37FFu);
			gfx_rect(11, ledge, SCR_W - 22, 1, 0x4C4C5EFFu);
		}
	}
	for (int i = 0; i < nbooks; i++) {
		int bi = order[i];
		const Book* b = &books[bi];
		float top = cell_top(i), ledge = top + CELL_W, cx = cell_x(i);
		if (top > MENU_H || top + ROW_H < SHELF_TOP) continue;
		bool sel = bi == sel_book;
		float lift = sel ? 5 : 0;
		int w = 0, h = 0;
		const GfxImage* img = art_thumb(bi, &w, &h);
		if (!img) { w = 70; h = 96; }
		float x = cx + (CELL_W - (float)w) / 2, y = ledge - (float)h - lift;
		if (sel) {
			ui_glow(x - 2, y - 2, (float)w + 4, (float)h + 4, 4, C_ACC, 1.0f + 0.4f * ui_pulse());
			ui_rrect(x - 2, y - 2, (float)w + 4, (float)h + 4, 4, C_ACC);
		}
		if (img) {
			gfx_image_draw(img, x, y, (float)w, (float)h, 1);
		} else {
			ui_rrect(x, y, (float)w, (float)h, 4, C_CARD2);
			gfx_rect(x + 6, y, 1, (float)h, 0x3A3A48FFu);
			ui_text_wrap(b->dir, x + 10, y + 12, (float)w - 16, 0.36f, C_TEXT, 5, 12, true);
		}
		float f = book_frac(b);
		if (started(b)) ui_bar(cx + 10, ledge + 12, CELL_W - 20, 3, f, C_ACC, C_TRACK);
		if (b->finished) {
			gfx_circle(x + (float)w - 3, y + 3, 10, ui_alpha(C_ACC, 0.35f));
			gfx_circle(x + (float)w - 3, y + 3, 8, C_ACC);
			ui_icon(IC_CHECK, x + (float)w - 3, y + 3, 8, C_ON_ACC, 0);
		}
	}
	// Header drawn last so the shelf scrolls underneath it.
	gfx_rect(0, 0, SCR_W, SHELF_TOP, C_BG);
	gfx_rect_vgrad(0, SHELF_TOP, SCR_W, 10, C_BG, ui_alpha(C_BG, 0));
	draw_header("Books");
	ui_rrect(50, 48, 140, 26, 13, C_CARD);
	float sx = 50 + (float)settings.sort * 70;
	ui_glow(sx + 2, 50, 66, 22, 11, C_ACC, 0.6f);
	ui_rrect(sx + 2, 50, 66, 22, 11, C_ACC);
	ui_text_center("Recent", 85, 54, TS_SMALL, settings.sort == SORT_RECENT ? C_ON_ACC : C_TEXT2);
	ui_text_center("A-Z", 155, 54, TS_SMALL, settings.sort == SORT_AZ ? C_ON_ACC : C_TEXT2);
}

// Options for one book, opened by pressing and holding it on the shelf.
#define SHEET_X 10.0f
#define SHEET_Y 132.0f
#define SHEET_W 220.0f
#define SHEET_H 178.0f
static float sheet_btn_y(int i) { return SHEET_Y + 46 + (float)i * 43; }

static void sheet_update(void)
{
	Book* b = &books[sheet_book];
	int act = -1;
	for (int i = 0; i < 3; i++)
		if (hit(SHEET_X + 12, sheet_btn_y(i), SHEET_W - 24, 37)) act = i;
	if (act < 0 && T.tap && !in_rect(T.x0, T.y0, SHEET_X, SHEET_Y, SHEET_W, SHEET_H)) act = 2;
	if (act == 0 || act == 1) {
		if (loaded == sheet_book) {
			player_stop();
			player_get(&pi);
			loaded = -1;
		}
		for (int i = 0; i < b->nch; i++) b->ch[i].pos = 0;
		b->finished = act == 0;
		b->cur = act == 0 ? b->nch - 1 : 0;
		if (act == 1) b->last_played = 0;
		save_now();
		toast(act == 0 ? "Marked as finished" : "Progress cleared");
	}
	if (act >= 0) sheet_book = -1;
}

static void sheet_draw(void)
{
	static const char* labels[3] = {"Mark as finished", "Start over", "Cancel"};
	gfx_rect(0, 0, SCR_W, MENU_H, 0x000000A8u);
	ui_glow(SHEET_X, SHEET_Y, SHEET_W, SHEET_H, 18, C_ACC, 0.5f);
	ui_rrect(SHEET_X, SHEET_Y, SHEET_W, SHEET_H, 18, C_CARD);
	ui_text_fit(books[sheet_book].dir, SCR_W / 2, SHEET_Y + 14, SHEET_W - 32, TS_BODY, C_TEXT, 1);
	for (int i = 0; i < 3; i++) {
		float y = sheet_btn_y(i);
		bool p = pressing(SHEET_X + 12, y, SHEET_W - 24, 37);
		ui_rrect(SHEET_X + 12, y, SHEET_W - 24, 37, 18.5f, p ? 0x3A3A48FFu : C_CARD2);
		ui_text_center(labels[i], SCR_W / 2, y + 11, TS_BODY, i == 2 ? C_TEXT2 : C_TEXT);
	}
}

// --- player -------------------------------------------------------------------------------------

// "1x", "1.5x", "1.25x"
static void fmt_speed(int pct_v, char* out, size_t cap)
{
	if (pct_v % 100 == 0) snprintf(out, cap, "%dx", pct_v / 100);
	else if (pct_v % 10 == 0) snprintf(out, cap, "%d.%dx", pct_v / 100, pct_v % 100 / 10);
	else snprintf(out, cap, "%d.%02dx", pct_v / 100, pct_v % 100);
}

#define WAVE_X 16.0f
#define WAVE_Y 200.0f
#define WAVE_W 208.0f
#define WAVE_H 30.0f
#define TR_Y 282.0f
static const float tr_x[5] = {22, 66, 120, 174, 218};
static bool scrubbing;
static float scrub_frac;

static void chapters_enter(void)
{
	sc_chapters.vel = 0;
	sc_chapters.y = (float)books[loaded].cur * 40 - 80;
	if (sc_chapters.y < 0) sc_chapters.y = 0;
	go(SC_CHAPTERS);
}

static void player_update(void)
{
	if (loaded < 0) {
		go(SC_HOME);
		return;
	}
	if (back_hit()) {
		if (player_back == SC_BOOKS) rebuild_orders();
		go(player_back);
		return;
	}
	if (hit(SCR_W - 52, 0, 52, 42)) {
		chapters_enter();
		return;
	}
	if (hit(SCR_W - 52, 42, 52, 38)) {
		slider_mode = SL_SPEED;
		return;
	}
	if (hit(SCR_W - 52, 80, 52, 40)) {
		slider_mode = SL_BOOST;
		return;
	}
	double dur = pi.dur > 0 ? pi.dur : books[loaded].ch[books[loaded].cur].dur;
	if (T.active && T.frames == 0 && dur > 0 && pl_live() && in_rect(T.x0, T.y0, WAVE_X - 10, WAVE_Y - 12, WAVE_W + 20, WAVE_H + 34)) scrubbing = true;
	if (scrubbing) {
		if (T.active) {
			scrub_frac = ((float)T.x - WAVE_X) / WAVE_W;
			if (scrub_frac < 0) scrub_frac = 0;
			if (scrub_frac > 1) scrub_frac = 1;
		} else {
			scrubbing = false;
			if (pl_live()) player_seek((double)scrub_frac * dur);
			player_get(&pi);
		}
		return;
	}
	for (int i = 0; i < 5; i++) {
		if (!hit(tr_x[i] - 22, TR_Y - 30, 44, 60)) continue;
		if (i == 0) chapter_back();
		else if (i == 1) seek_rel(-settings.skip_back);
		else if (i == 2) toggle_pause();
		else if (i == 3) seek_rel(settings.skip_fwd);
		else next_chapter();
	}
}

static void player_draw(void)
{
	if (loaded < 0) return;
	const Book* b = &books[loaded];
	const Chapter* c = &b->ch[b->cur];
	draw_back();
	bool pl = pressing(SCR_W - 52, 0, 52, 42);
	gfx_circle(SCR_W - 26, 24, 15, pl ? C_CARD2 : C_CARD);
	ui_icon(IC_LIST, SCR_W - 26, 24, 13, C_TEXT, 0);
	// Playback speed, under the chapters button. Lit up when it is not normal speed.
	bool ps = pressing(SCR_W - 52, 42, 52, 38), fast = settings.speed != 100;
	if (fast) ui_glow(SCR_W - 41, 45, 30, 30, 15, C_ACC, 0.6f);
	gfx_circle(SCR_W - 26, 60, 15, ps ? C_CARD2 : C_CARD);
	ui_icon(IC_FF, SCR_W - 26, 60, 12, fast ? C_ACC : C_TEXT, 0);
	if (fast) {
		char sp[24];
		fmt_speed(settings.speed, sp, sizeof(sp));
		ui_text_center(sp, SCR_W - 26, 76, 0.3f, C_ACC);
	}
	// Volume boost, under that. Lit up when it is above 100%.
	bool pb = pressing(SCR_W - 52, 80, 52, 40), loud = settings.boost > 100;
	if (loud) ui_glow(SCR_W - 41, 85, 30, 30, 15, C_ACC, 0.6f);
	gfx_circle(SCR_W - 26, 100, 15, pb ? C_CARD2 : C_CARD);
	ui_icon(IC_VOLUME, SCR_W - 27, 100, 13, loud ? C_ACC : C_TEXT, 0);
	if (loud) {
		char bt[24];
		snprintf(bt, sizeof(bt), "%d%%", settings.boost);
		ui_text_center(bt, SCR_W - 26, 116, 0.3f, C_ACC);
	}

	// Whole-book progress ring.
	float f = book_frac(b);
	ui_ring(SCR_W / 2, 94, 52, 7, f, C_ACC, C_TRACK);
	char t[40];
	snprintf(t, sizeof(t), "%d%%", pct(f));
	ui_text_center(t, SCR_W / 2, 72, 0.9f, C_TEXT);
	snprintf(t, sizeof(t), "Chapter %d of %d", b->cur + 1, b->nch);
	ui_text_center(t, SCR_W / 2, 103, 0.34f, C_TEXT2);

	ui_text_fit(b->dir, SCR_W / 2, 158, SCR_W - 32, TS_BIG, C_TEXT, 1);
	ui_text_fit(c->name, SCR_W / 2, 178, SCR_W - 32, TS_SMALL, C_TEXT2, 1);

	double dur = pi.dur > 0 ? pi.dur : (c->dur > 0 ? c->dur : 0);
	double pos = pl_live() ? pi.pos : c->pos;
	if (scrubbing) pos = (double)scrub_frac * dur;
	float wf = dur > 0 ? (float)(pos / dur) : 0;
	ui_wave(WAVE_X, WAVE_Y, WAVE_W, WAVE_H, wf, ui_hash(c->name), C_ACC, C_TRACK);
	if (scrubbing) {
		float kx = WAVE_X + WAVE_W * scrub_frac;
		gfx_rect(kx - 1, WAVE_Y - 5, 2, WAVE_H + 10, C_ACC_HI);
	}
	fmt_time((int)pos, t, sizeof(t));
	ui_text(t, WAVE_X, WAVE_Y + WAVE_H + 5, 0.36f, scrubbing ? C_ACC : C_TEXT2);
	if (dur > 0) {
		char r[24];
		fmt_time((int)(dur - pos + 0.5), r, sizeof(r));
		snprintf(t, sizeof(t), "-%s", r);
		ui_text_right(t, WAVE_X + WAVE_W, WAVE_Y + WAVE_H + 5, 0.36f, C_TEXT2);
	}
	const char* status = pi.state == PL_LOADING ? "Loading..." : pi.state == PL_ERROR ? "Can't play this chapter" : b->finished ? "Finished" : "";
	ui_text_center(status, SCR_W / 2, WAVE_Y + WAVE_H + 5, 0.36f, pi.state == PL_ERROR ? 0xFF7A7AFFu : C_TEXT2);

	// Transport: previous chapter, skip back, play / pause, skip forward, next chapter.
	bool playing = pi.state == PL_PLAYING || pi.state == PL_LOADING;
	for (int i = 0; i < 5; i++) {
		bool p = pressing(tr_x[i] - 22, TR_Y - 30, 44, 60);
		float x = tr_x[i];
		if (i == 2) {
			float r = p ? 24 : 26;
			ui_glow(x - r, TR_Y - r, 2 * r, 2 * r, r, C_ACC, 1.0f + (playing ? 0.5f * ui_pulse() : 0));
			gfx_circle(x, TR_Y, r, p ? C_ACC_HI : C_ACC);
			ui_icon(playing ? IC_PAUSE : IC_PLAY, x + (playing ? 0 : 2), TR_Y, 18, C_ON_ACC, 0);
		} else if (i == 1 || i == 3) {
			gfx_circle(x, TR_Y, p ? 17 : 18, p ? C_CARD2 : C_CARD);
			ui_icon(i == 1 ? IC_RW : IC_FF, x, TR_Y - 5, 11, C_TEXT, 0);
			snprintf(t, sizeof(t), "%d", i == 1 ? settings.skip_back : settings.skip_fwd);
			ui_text_center(t, x, TR_Y + 2, 0.32f, C_TEXT2);
		} else {
			ui_icon(i == 0 ? IC_PREV : IC_NEXT, x, TR_Y, 13, p ? C_ACC : C_TEXT, 0);
		}
	}
}

// --- slider sheets: playback speed and volume boost ---------------------------------------------
// Both are a value from 100 to 200 percent with the same slider and the same four shortcuts.

#define SP_X 10.0f
#define SP_Y 116.0f
#define SP_W 220.0f
#define SP_H 196.0f
#define SP_TRACK_X 34.0f
#define SP_TRACK_W 172.0f
#define SP_TRACK_Y (SP_Y + 84)
#define SP_PRESET_Y (SP_Y + 108)
static const int slider_presets[4] = {100, 125, 150, 200};
static float preset_x(int i) { return SP_X + 9 + (float)i * 52; }

static int slider_value(void) { return slider_mode == SL_SPEED ? settings.speed : settings.boost; }

static void slider_fmt(int v, char* out, size_t cap)
{
	if (slider_mode == SL_SPEED) fmt_speed(v, out, cap);
	else snprintf(out, cap, "%d%%", v);
}

static void slider_set(int v)
{
	if (v < 100) v = 100;
	if (v > 200) v = 200;
	if (v == slider_value()) return;
	if (slider_mode == SL_SPEED) {
		settings.speed = v;
		player_set_speed((float)v / 100.0f);
	} else {
		settings.boost = v;
		player_set_boost(v);
	}
	settings_touch();
}

// The change should be heard now, not after the two seconds of audio already queued: seeking to
// where we are throws the queue away.
static void slider_commit(void)
{
	if (pi.state == PL_PLAYING) player_seek(pi.pos);
	store_flush();
}

static void slider_update(void)
{
	if (T.active && T.frames == 0 && in_rect(T.x0, T.y0, SP_X + 6, SP_TRACK_Y - 18, SP_W - 12, 36)) slider_drag = true;
	if (slider_drag) {
		if (T.active) {
			// The slider moves in steps of 5 percent (0.05x).
			float f = ((float)T.x - SP_TRACK_X) / SP_TRACK_W;
			slider_set(100 + (int)(f * 20 + 0.5f) * 5);
		} else {
			slider_drag = false;
			slider_commit();
		}
		return;
	}
	for (int i = 0; i < 4; i++)
		if (hit(preset_x(i), SP_PRESET_Y, 46, 32) && slider_value() != slider_presets[i]) {
			slider_set(slider_presets[i]);
			slider_commit();
		}
	if (hit(SP_X + 12, SP_Y + 150, SP_W - 24, 36) || (T.tap && !in_rect(T.x0, T.y0, SP_X, SP_Y, SP_W, SP_H))) {
		slider_mode = SL_NONE;
		store_flush();
	}
}

static void slider_draw(void)
{
	gfx_rect(0, 0, SCR_W, MENU_H, 0x000000A8u);
	ui_glow(SP_X, SP_Y, SP_W, SP_H, 18, C_ACC, 0.5f);
	ui_rrect(SP_X, SP_Y, SP_W, SP_H, 18, C_CARD);
	ui_text_center(slider_mode == SL_SPEED ? "Playback speed" : "Volume boost", SCR_W / 2, SP_Y + 12, TS_SMALL, C_TEXT2);
	char t[24];
	slider_fmt(slider_value(), t, sizeof(t));
	ui_text_center(t, SCR_W / 2, SP_Y + 30, 0.92f, C_TEXT);

	float f = (float)(slider_value() - 100) / 100.0f, kx = SP_TRACK_X + SP_TRACK_W * f;
	ui_rrect(SP_TRACK_X, SP_TRACK_Y - 2, SP_TRACK_W, 4, 2, C_TRACK);
	if (f > 0) {
		ui_rrect(SP_TRACK_X - 1, SP_TRACK_Y - 4, kx - SP_TRACK_X + 2, 8, 4, ui_alpha(C_ACC, 0.25f));
		ui_rrect(SP_TRACK_X, SP_TRACK_Y - 2, kx - SP_TRACK_X, 4, 2, C_ACC);
	}
	gfx_circle(kx, SP_TRACK_Y, slider_drag ? 15 : 12, ui_alpha(C_ACC, 0.3f));
	gfx_circle(kx, SP_TRACK_Y, slider_drag ? 10 : 8, 0xFFFFFFFFu);
	slider_fmt(100, t, sizeof(t));
	ui_text(t, SP_TRACK_X - 4, SP_TRACK_Y + 9, 0.3f, C_DIM);
	slider_fmt(200, t, sizeof(t));
	ui_text_right(t, SP_TRACK_X + SP_TRACK_W + 4, SP_TRACK_Y + 9, 0.3f, C_DIM);

	for (int i = 0; i < 4; i++) {
		float x = preset_x(i);
		bool on = slider_value() == slider_presets[i], p = pressing(x, SP_PRESET_Y, 46, 32);
		if (on) ui_glow(x, SP_PRESET_Y, 46, 32, 16, C_ACC, 0.6f);
		ui_rrect(x, SP_PRESET_Y, 46, 32, 16, on ? C_ACC : p ? 0x3A3A48FFu : C_CARD2);
		slider_fmt(slider_presets[i], t, sizeof(t));
		ui_text_center(t, x + 23, SP_PRESET_Y + 9, TS_SMALL, on ? C_ON_ACC : C_TEXT);
	}
	bool pd = pressing(SP_X + 12, SP_Y + 150, SP_W - 24, 36);
	ui_rrect(SP_X + 12, SP_Y + 150, SP_W - 24, 36, 18, pd ? 0x3A3A48FFu : C_CARD2);
	ui_text_center("Done", SCR_W / 2, SP_Y + 160, TS_BODY, C_TEXT);
}

// --- chapters -----------------------------------------------------------------------------------

#define CH_TOP 56.0f
#define CH_ROW 40.0f

static void chapters_update(void)
{
	if (loaded < 0) {
		go(SC_HOME);
		return;
	}
	if (back_hit()) {
		go(SC_PLAYER);
		return;
	}
	Book* b = &books[loaded];
	scroll_update(&sc_chapters, CH_TOP, (float)b->nch * CH_ROW + 8);
	if (T.tap && (float)T.y0 >= CH_TOP) {
		int i = (int)(((float)T.y0 - CH_TOP + sc_chapters.y) / CH_ROW);
		if (i >= 0 && i < b->nch) {
			if (i != b->cur || !pl_live()) start_chapter(loaded, i, b->ch[i].pos, true);
			else if (pi.state == PL_PAUSED) resume_play();
		}
	}
}

static void chapters_draw(void)
{
	if (loaded < 0) return;
	const Book* b = &books[loaded];
	for (int i = 0; i < b->nch; i++) {
		float y = CH_TOP + (float)i * CH_ROW - sc_chapters.y;
		if (y > MENU_H || y + CH_ROW < CH_TOP) continue;
		const Chapter* c = &b->ch[i];
		bool cur = i == b->cur && !b->finished, passed = i < b->cur || b->finished;
		bool p = pressing(0, y, SCR_W, CH_ROW) && (float)T.y0 >= CH_TOP;
		if (cur || p) ui_rrect(6, y + 2, SCR_W - 12, CH_ROW - 4, 10, cur ? 0x14222EFFu : C_CARD);
		char t[24];
		if (cur) {
			ui_icon(IC_BARS, 22, y + CH_ROW / 2, 11, C_ACC, pi.state == PL_PLAYING ? 0 : 1);
		} else if (passed) {
			ui_icon(IC_CHECK, 22, y + CH_ROW / 2, 9, C_DIM, 0);
		} else {
			snprintf(t, sizeof(t), "%d", i + 1);
			ui_text_center(t, 22, y + 13, 0.36f, C_DIM);
		}
		if (c->dur > 0) fmt_time(c->dur, t, sizeof(t));
		else snprintf(t, sizeof(t), "--:--");
		ui_text_right(t, SCR_W - 14, y + (cur ? 8 : 13), 0.36f, cur ? C_ACC : passed ? C_DIM : C_TEXT2);
		float nw = SCR_W - 40 - 14 - gfx_text_width(t, 0.36f) - 8;
		ui_text_fit(c->name, 40, y + (cur ? 6 : 11), nw, 0.44f, cur ? C_ACC : passed ? C_DIM : C_TEXT, 0);
		if (cur) ui_bar(40, y + CH_ROW - 11, SCR_W - 54, 3, c->dur > 0 ? (float)c->pos / (float)c->dur : 0, C_ACC, C_TRACK);
	}
	gfx_rect(0, 0, SCR_W, CH_TOP, C_BG);
	gfx_rect_vgrad(0, CH_TOP, SCR_W, 8, C_BG, ui_alpha(C_BG, 0));
	draw_header("Chapters");
	float f = book_frac(b);
	char t[16];
	snprintf(t, sizeof(t), "%d%%", pct(f));
	ui_text_right(t, SCR_W - 14, 16, TS_BODY, C_ACC);
	ui_bar(14, 48, SCR_W - 28, 3, f, C_ACC, C_TRACK);
}

// --- settings -----------------------------------------------------------------------------------

#define SET_TOP 48.0f
#define SET_ROW 42.0f
#define SET_N 8
static const int skip_back_opts[] = {10, 15, 30}, skip_fwd_opts[] = {15, 30, 45, 60};
static const int shutoff_opts[] = {0, 15, 30, 45, 60, 90, 120};

static int next_opt(const int* o, int n, int cur)
{
	for (int i = 0; i < n; i++)
		if (o[i] == cur) return o[(i + 1) % n];
	return o[0];
}

static void settings_update(void)
{
	if (back_hit()) {
		go(SC_HOME);
		return;
	}
	scroll_update(&sc_settings, SET_TOP, SET_N * SET_ROW + 46 + (mini_visible() ? 44 : 0));
	if (!T.tap || (float)T.y0 < SET_TOP) return;
	int i = (int)(((float)T.y0 - SET_TOP + sc_settings.y) / SET_ROW);
	switch (i) {
	case 0: settings.lr_on = !settings.lr_on; break;
	case 1: settings.skip_back = next_opt(skip_back_opts, 3, settings.skip_back); break;
	case 2: settings.skip_fwd = next_opt(skip_fwd_opts, 4, settings.skip_fwd); break;
	case 3: settings.lid_mode = (settings.lid_mode + 1) % 3; break;
	case 4: settings.shutoff_min = next_opt(shutoff_opts, 7, settings.shutoff_min); break;
	case 5: settings.stop_eoc = !settings.stop_eoc; break;
	case 6: settings.rewind = !settings.rewind; break;
	case 7: settings.lefty = !settings.lefty; break;
	default: return;
	}
	settings_touch();
	store_flush();
}

static void settings_draw(void)
{
	static const char* labels[SET_N] = {
		"L / R while open", "Skip back", "Skip forward", "L + R while closed",
		"Auto shutoff", "Stop at end of chapter", "Rewind on resume", "Left-handed grip",
	};
	static const char* hints[SET_N] = {
		"Tap to skip, hold for chapters", "Tapping L", "Tapping R", "What the buttons do when shut",
		"After the lid is closed", "Pauses once, then turns off", "10 s back after a long break", "Flips both screens",
	};
	for (int i = 0; i < SET_N; i++) {
		float y = SET_TOP + (float)i * SET_ROW - sc_settings.y;
		if (y > MENU_H || y + SET_ROW < SET_TOP) continue;
		if (pressing(0, y, SCR_W, SET_ROW) && (float)T.y0 >= SET_TOP) ui_rrect(6, y + 1, SCR_W - 12, SET_ROW - 2, 10, C_CARD);
		ui_text(labels[i], 16, y + 5, 0.44f, C_TEXT);
		ui_text(hints[i], 16, y + 22, 0.33f, C_DIM);
		char v[24] = "";
		bool toggle = false, on = false;
		switch (i) {
		case 0: toggle = true; on = settings.lr_on; break;
		case 1: snprintf(v, sizeof(v), "%d s", settings.skip_back); break;
		case 2: snprintf(v, sizeof(v), "%d s", settings.skip_fwd); break;
		case 3: {
			static const char* modes[3] = {"No function", "Scrub and skip", "Both together"};
			snprintf(v, sizeof(v), "%s", modes[settings.lid_mode % 3]);
			if (settings.lid_mode == LID_BOTH_PAUSE) {
				// "Both together" followed by a play-pause symbol (drawn: the system font has none).
				float ix = SCR_W - 16 - 20;
				gfx_tri(ix, y + 14, ix, y + 26, ix + 9, y + 20, C_ACC);
				gfx_rect(ix + 12, y + 14, 3, 12, C_ACC);
				gfx_rect(ix + 17, y + 14, 3, 12, C_ACC);
				ui_text_right(v, ix - 6, y + 13, 0.38f, C_ACC);
				v[0] = 0;
			}
			break;
		}
		case 4:
			if (!settings.shutoff_min) snprintf(v, sizeof(v), "Off");
			else if (settings.shutoff_min < 60) snprintf(v, sizeof(v), "%d min", settings.shutoff_min);
			else if (settings.shutoff_min % 60) snprintf(v, sizeof(v), "%d h %d", settings.shutoff_min / 60, settings.shutoff_min % 60);
			else snprintf(v, sizeof(v), "%d h", settings.shutoff_min / 60);
			break;
		case 5: toggle = true; on = settings.stop_eoc; break;
		case 6: toggle = true; on = settings.rewind; break;
		case 7: toggle = true; on = settings.lefty; break;
		}
		if (toggle) ui_switch(SCR_W - 16 - 34, y + 11, on);
		else ui_text_right(v, SCR_W - 16, y + (i == 3 ? 13 : 12), i == 3 ? 0.38f : 0.44f, settings.lid_mode == LID_NONE && i == 3 ? C_TEXT2 : C_ACC);
		gfx_rect(16, y + SET_ROW - 1, SCR_W - 32, 1, 0x1C1C24FFu);
	}
	float fy = SET_TOP + SET_N * SET_ROW - sc_settings.y + 10;
	ui_text_center("readDS 1.1", SCR_W / 2, fy, 0.36f, C_DIM);
	ui_text_center("START or SELECT quits", SCR_W / 2, fy + 14, 0.33f, C_DIM);
	gfx_rect(0, 0, SCR_W, SET_TOP, C_BG);
	gfx_rect_vgrad(0, SET_TOP, SCR_W, 8, C_BG, ui_alpha(C_BG, 0));
	draw_header("Settings");
}

// ------------------------------------------------------------------------------------------------

void app_init(bool sound_ok)
{
	now_ms = plat_time_ms();
	last_save_ms = now_ms;
	rebuild_orders();
	player_set_speed((float)settings.speed / 100.0f);
	player_set_boost(settings.boost);
	if (!sound_ok) toast("Sound isn't available: /3ds/dspfirm.cdc is missing");
}

bool app_update(const Input* in)
{
	ui_frame++;
	now_ms = plat_time_ms();
	art_update();
	if (in->down & (K_START | K_SELECT)) return false;
	touch_update(in);
	player_sync();
	shoulder(in);
	if (toast_t > 0) toast_t--;
	if (trans < 1) trans += 1.0f / 9;

	if (sheet_book >= 0) {
		sheet_update();
	} else if (slider_mode && screen == SC_PLAYER) {
		slider_update();
	} else if (mini_visible() && T.tap && in_rect(T.x0, T.y0, MINI_X, MINI_Y - 4, MINI_W, MINI_H + 8)) {
		if ((float)T.x0 > MINI_X + MINI_W - 46) toggle_pause();
		else {
			player_back = screen;
			go(SC_PLAYER);
		}
	} else {
		switch (screen) {
		case SC_HOME: home_update(); break;
		case SC_BOOKS: books_update(); break;
		case SC_PLAYER: player_update(); break;
		case SC_CHAPTERS: chapters_update(); break;
		case SC_SETTINGS: settings_update(); break;
		}
	}
	left_update();
	return !quit_requested;
}

void app_draw_menu(void)
{
	gfx_rect(0, 0, SCR_W, MENU_H, C_BG);
	switch (screen) {
	case SC_HOME: home_draw(); break;
	case SC_BOOKS: books_draw(); break;
	case SC_PLAYER: player_draw(); break;
	case SC_CHAPTERS: chapters_draw(); break;
	case SC_SETTINGS: settings_draw(); break;
	}
	if (trans < 1) gfx_rect(0, 0, SCR_W, MENU_H, ui_alpha(C_BG, 1 - ui_ease(trans)));
	if (mini_visible()) draw_mini();
	if (sheet_book >= 0) sheet_draw();
	if (slider_mode && screen == SC_PLAYER) slider_draw();
	draw_toast();
}

void app_shutdown(void)
{
	player_sync();
	store_touch();
	settings_touch();
	store_flush();
}
