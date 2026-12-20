// Host preview: runs the real readDS app logic (library scan, saved positions, cover decoding
// and caching, every screen) with a CoreGraphics renderer and a simulated audio player.
#import <Cocoa/Cocoa.h>
#import <CoreText/CoreText.h>
#include <sys/stat.h>
#include "../source/app.h"
#include "../source/art.h"
#include "../source/decoder.h"
#include "../source/gfx.h"
#include "../source/plat.h"
#include "../source/player.h"
#include "../source/store.h"
#include "../source/ui.h"
#include "../source/util.h"

static CGContextRef ctx; // current target
static CGContextRef art_ctx, menu_ctx;
static long verts, max_verts; static const char* max_name = "";
// Any draw call made while no frame is open (ctx == NULL) is a crash on the 3DS: trap it here.
static void need_frame(void) { if (!ctx) { fprintf(stderr, "FATAL: draw call outside a frame\n"); abort(); } }
static void setcol(Color c) { need_frame(); CGContextSetRGBFillColor(ctx, (c >> 24) / 255.0, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0); }
void gfx_rect(float x, float y, float w, float h, Color c) { verts += 6; setcol(c); CGContextSetShouldAntialias(ctx, false); CGContextFillRect(ctx, CGRectMake(x, y, w, h)); }
void gfx_rect_vgrad(float x, float y, float w, float h, Color t, Color b)
{
	for (int i = 0; i < (int)h; i++) {
		float f = (float)i / h; Color c = 0;
		for (int sh = 0; sh < 32; sh += 8) { float a = (t >> sh) & 255, bb = (b >> sh) & 255; c |= (Color)(a + (bb - a) * f) << sh; }
		gfx_rect(x, y + i, w, 1, c);
	}
	verts -= 6 * ((long)h - 1);
}
void gfx_circle(float cx, float cy, float r, Color c) { verts += 3 * (r < 5 ? 12 : r < 16 ? 24 : 48); setcol(c); CGContextSetShouldAntialias(ctx, false); CGContextFillEllipseInRect(ctx, CGRectMake(cx - r, cy - r, 2 * r, 2 * r)); }
void gfx_quarter(float cx, float cy, float r, int q, Color c)
{
	static const float a0[4] = {M_PI, 1.5 * M_PI, 0, 0.5 * M_PI};
	verts += 3 * (r < 5 ? 3 : r < 16 ? 6 : 12);
	setcol(c); CGContextSetShouldAntialias(ctx, false); // the 3DS draws these without smoothing
	CGContextBeginPath(ctx); CGContextMoveToPoint(ctx, cx, cy); CGContextAddArc(ctx, cx, cy, r, a0[q & 3], a0[q & 3] + 0.5 * M_PI, 0); CGContextClosePath(ctx); CGContextFillPath(ctx);
}
void gfx_tri(float x0, float y0, float x1, float y1, float x2, float y2, Color c)
{
	verts += 3;
	setcol(c); CGContextSetShouldAntialias(ctx, false);
	CGContextBeginPath(ctx); CGContextMoveToPoint(ctx, x0, y0); CGContextAddLineToPoint(ctx, x1, y1); CGContextAddLineToPoint(ctx, x2, y2); CGContextClosePath(ctx); CGContextFillPath(ctx);
}
static CTLineRef make_line(const char* s, float scale, Color c)
{
	NSString* str = [NSString stringWithUTF8String:s];
	if (!str) str = @"?";
	NSFont* font = [NSFont fontWithName:@"HelveticaNeue-Medium" size:30 * scale * 0.80];
	NSColor* col = [NSColor colorWithSRGBRed:(c >> 24) / 255.0 green:((c >> 16) & 255) / 255.0 blue:((c >> 8) & 255) / 255.0 alpha:(c & 255) / 255.0];
	NSAttributedString* as = [[NSAttributedString alloc] initWithString:str attributes:@{NSFontAttributeName: font, NSForegroundColorAttributeName: col}];
	return CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)as);
}
void gfx_text(const char* s, float x, float y, float scale, Color c)
{
	need_frame();
	verts += 6 * (long)strlen(s);
	CTLineRef line = make_line(s, scale, c);
	CGContextSetShouldAntialias(ctx, true);
	CGContextSetTextMatrix(ctx, CGAffineTransformMakeScale(1, -1));
	CGContextSetTextPosition(ctx, x, y + 25 * scale);
	CTLineDraw(line, ctx);
	CFRelease(line);
}
float gfx_text_width(const char* s, float scale)
{
	CTLineRef line = make_line(s, scale, 0xFF);
	double w = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
	CFRelease(line);
	return (float)w * 1.04f; // the 3DS font runs slightly wider
}

// --- images -------------------------------------------------------------------------------------
struct GfxImage { CGImageRef im; int w, h; };
static int live_images;
GfxImage* gfx_image_new(int w, int h, const uint8_t* rgba)
{
	if (ctx) { fprintf(stderr, "FATAL: image created during a frame\n"); abort(); }
	GfxImage* g = calloc(1, sizeof(*g));
	CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	CFDataRef data = CFDataCreate(NULL, rgba, (CFIndex)w * h * 4);
	CGDataProviderRef prov = CGDataProviderCreateWithCFData(data);
	g->im = CGImageCreate(w, h, 8, 32, w * 4, cs, kCGImageAlphaLast | kCGBitmapByteOrderDefault, prov, NULL, true, kCGRenderingIntentDefault);
	CGDataProviderRelease(prov); CFRelease(data); CGColorSpaceRelease(cs);
	g->w = w; g->h = h; live_images++;
	return g;
}
void gfx_image_free(GfxImage* g) { if (ctx) { fprintf(stderr, "FATAL: image freed during a frame\n"); abort(); } CGImageRelease(g->im); free(g); live_images--; }
void gfx_image_draw(const GfxImage* g, float x, float y, float w, float h, float alpha)
{
	need_frame(); verts += 6;
	CGContextSaveGState(ctx);
	CGContextSetAlpha(ctx, alpha);
	CGContextTranslateCTM(ctx, x, y + h); CGContextScaleCTM(ctx, 1, -1);
	CGContextSetInterpolationQuality(ctx, kCGInterpolationLow);
	CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), g->im);
	CGContextRestoreGState(ctx);
}

// --- simulated decoder + player -----------------------------------------------------------------
bool dec_init(void) { return true; }
double dec_probe_duration(const char* path) { if (strstr(path, "Broken")) return 0; return 900 + ui_hash(path) % 1500; }
static PlInfo sim;
static bool sim_fail;
bool player_init(void) { return true; }
bool player_exit(void) { return true; }
void player_play(const char* path, double start, bool paused)
{
	printf("    [player] play start=%.0f paused=%d %s\n", start, paused, path);
	memset(&sim, 0, sizeof(sim));
	if (sim_fail) { sim.state = PL_ERROR; strcpy(sim.err, "Couldn't open this chapter's file."); return; }
	sim.state = paused ? PL_PAUSED : PL_PLAYING; sim.pos = start; sim.dur = dec_probe_duration(path);
}
void player_stop(void) { sim.state = PL_STOPPED; }
void player_set_paused(bool p) { if (sim.state == PL_PLAYING || sim.state == PL_PAUSED) sim.state = p ? PL_PAUSED : PL_PLAYING; }
void player_seek(double s) { if (s < 0) s = 0; if (s > sim.dur - 2) s = sim.dur - 2; sim.pos = s; printf("    [player] seek %.0f\n", s); }
static float sim_speed = 1;
void player_set_speed(float t) { sim_speed = t; printf("    [player] speed %.2f\n", t); }
static int sim_boost = 100;
void player_set_boost(int p) { sim_boost = p; printf("    [player] boost %d\n", p); }
void player_get(PlInfo* o) { *o = sim; }
bool player_active(void) { return sim.state == PL_PLAYING; }
static void sim_tick(void) { if (sim.state == PL_PLAYING) { sim.pos += sim_speed / 60; if (sim.pos >= sim.dur) sim.state = PL_ENDED; } }

// --- harness ------------------------------------------------------------------------------------
static CGContextRef make_ctx(int w, int h)
{
	CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	CGContextRef c = CGBitmapContextCreate(NULL, w, h, 8, 0, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
	CGContextTranslateCTM(c, 0, h); CGContextScaleCTM(c, 1, -1); // y-down like the 3DS
	return c;
}
static int shot_no;
static void snapshot(const char* name)
{
	verts = 0;
	ctx = art_ctx; app_draw_art();
	ctx = menu_ctx; app_draw_menu();
	ctx = NULL;
	if (verts > max_verts) { max_verts = verts; max_name = name; }
	int S = 2, GAP = 28, W = (240 * 2 + GAP + 24) * S, H = (400 + 24) * S;
	CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	CGContextRef out = CGBitmapContextCreate(NULL, W, H, 8, 0, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
	CGContextSetRGBFillColor(out, 0.05, 0.42, 0.52, 1); CGContextFillRect(out, CGRectMake(0, 0, W, H)); // the console's shell
	CGContextSetInterpolationQuality(out, kCGInterpolationNone);
	CGImageRef ai = CGBitmapContextCreateImage(art_ctx), mi = CGBitmapContextCreateImage(menu_ctx);
	CGContextDrawImage(out, CGRectMake(12 * S, 12 * S, 240 * S, 400 * S), ai);
	CGContextDrawImage(out, CGRectMake((12 + 240 + GAP) * S, (12 + 40) * S, 240 * S, 320 * S), mi);
	CGImageRef oi = CGBitmapContextCreateImage(out);
	NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:oi];
	NSString* path = [NSString stringWithFormat:@"tests/out/shots/%02d_%s.png", ++shot_no, name];
	[[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:path atomically:YES];
	printf("  shot %-28s %6ld vertices\n", path.lastPathComponent.UTF8String, verts);
	CGImageRelease(ai); CGImageRelease(mi); CGImageRelease(oi); CGContextRelease(out);
}
static bool running = true;
static void step(const Input* in) { sim_tick(); if (!app_update(in)) running = false; }
static void idle(int frames) { Input in = {0}; for (int i = 0; i < frames; i++) step(&in); }
static void tap(int x, int y)
{
	Input in = {0};
	in.down = in.held = K_TOUCH; in.tx = x; in.ty = y; step(&in);
	in.down = 0; step(&in);
	memset(&in, 0, sizeof(in)); in.up = K_TOUCH; step(&in);
	idle(1);
}
static void hold(int x, int y, int frames)
{
	Input in = {0};
	in.down = in.held = K_TOUCH; in.tx = x; in.ty = y; step(&in);
	in.down = 0; for (int i = 0; i < frames; i++) step(&in);
	memset(&in, 0, sizeof(in)); in.up = K_TOUCH; step(&in);
	idle(1);
}
static void drag(int x0, int y0, int x1, int y1)
{
	Input in = {0};
	in.down = in.held = K_TOUCH; in.tx = x0; in.ty = y0; step(&in);
	in.down = 0;
	for (int i = 1; i <= 10; i++) { in.tx = x0 + (x1 - x0) * i / 10; in.ty = y0 + (y1 - y0) * i / 10; step(&in); }
	memset(&in, 0, sizeof(in)); in.up = K_TOUCH; step(&in);
	idle(40);
}
static void key_hold(unsigned k, int ms)
{
	Input in = {0}; in.down = in.held = k; step(&in); in.down = 0;
	uint64_t t0 = plat_time_ms();
	while (plat_time_ms() - t0 < (uint64_t)ms) { step(&in); plat_sleep_ms(16); }
	memset(&in, 0, sizeof(in)); step(&in);
}
// Let the background worker catch up (covers, chapter lengths) while frames keep running.
static void settle(int ms) { for (int i = 0; i < ms / 10; i++) { idle(1); plat_sleep_ms(10); } }

// --- a made-up library --------------------------------------------------------------------------
static void make_cover(const char* path, int w, int h, const char* title, double hue)
{
	CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	CGContextRef c = CGBitmapContextCreate(NULL, w, h, 8, 0, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
	NSColor* a = [NSColor colorWithHue:hue saturation:0.75 brightness:0.85 alpha:1], *b = [NSColor colorWithHue:fmod(hue + 0.12, 1) saturation:0.9 brightness:0.35 alpha:1];
	CGGradientRef g = CGGradientCreateWithColors(cs, (__bridge CFArrayRef)@[(id)a.CGColor, (id)b.CGColor], NULL);
	CGContextDrawLinearGradient(c, g, CGPointMake(0, h), CGPointMake(w, 0), 0);
	CGContextSetRGBFillColor(c, 1, 1, 1, 0.16);
	for (int i = 0; i < 5; i++) CGContextFillEllipseInRect(c, CGRectMake(w * (0.1 + 0.17 * i), h * (0.15 + 0.1 * ((i * 7) % 5)), w * 0.38, w * 0.38));
	NSGraphicsContext* gc = [NSGraphicsContext graphicsContextWithCGContext:c flipped:NO];
	[NSGraphicsContext setCurrentContext:gc];
	NSMutableParagraphStyle* ps = [NSMutableParagraphStyle new]; ps.alignment = NSTextAlignmentCenter;
	[[NSString stringWithUTF8String:title] drawInRect:NSMakeRect(w * 0.08, h * 0.08, w * 0.84, h * 0.34)
		withAttributes:@{NSFontAttributeName: [NSFont fontWithName:@"Georgia-Bold" size:w * 0.105], NSForegroundColorAttributeName: NSColor.whiteColor, NSParagraphStyleAttributeName: ps}];
	[NSGraphicsContext setCurrentContext:nil];
	CGImageRef im = CGBitmapContextCreateImage(c);
	NSBitmapImageRep* rep = [[NSBitmapImageRep alloc] initWithCGImage:im];
	[[rep representationUsingType:NSBitmapImageFileTypeJPEG properties:@{NSImageCompressionFactor: @0.85}] writeToFile:[NSString stringWithUTF8String:path] atomically:YES];
	CGImageRelease(im); CGGradientRelease(g); CGContextRelease(c);
}
static void make_book(const char* title, int chapters, const char* fmt, int cw, int ch, double hue)
{
	char p[512]; snprintf(p, sizeof(p), "tests/out/audiobooks/%s", title); mkdir(p, 0777);
	for (int i = 1; i <= chapters; i++) {
		char n[128]; snprintf(n, sizeof(n), fmt, i);
		snprintf(p, sizeof(p), "tests/out/audiobooks/%s/%s.mp3", title, n);
		FILE* f = fopen(p, "w"); fputs("x", f); fclose(f);
	}
	// What macOS leaves behind on a FAT card: must be ignored.
	snprintf(p, sizeof(p), "tests/out/audiobooks/%s/._junk.mp3", title); FILE* f = fopen(p, "w"); fclose(f);
	if (cw) { snprintf(p, sizeof(p), "tests/out/audiobooks/%s/cover.jpg", title); make_cover(p, cw, ch, title, hue); }
}
static void check(const char* what, bool ok) { printf("  %s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) exit(1); }

int main(int argc, char** argv)
{
	@autoreleasepool {
		bool one = argc > 1 && !strcmp(argv[1], "--one"), none = argc > 1 && !strcmp(argv[1], "--none");
		system("rm -rf tests/out/data tests/out/audiobooks tests/out/shots; mkdir -p tests/out/data tests/out/audiobooks tests/out/shots");
		if (!none) make_book("The Lighthouse at the End of the World", 22, "Chapter %d", 1000, 1000, 0.58);
		if (!one && !none) {
			make_book("Dune", 12, "%02d - Arrakis Part", 800, 1200, 0.08);
			make_book("A Short History of Nearly Everything", 9, "Part %d", 600, 600, 0.33);
			make_book("No Cover Book", 4, "Track %d", 0, 0, 0);
			make_book("Piranesi", 7, "Chapter %d", 1400, 1400, 0.78);
			make_book("Zen and the Art of Motorcycle Maintenance", 30, "Chapter %d", 500, 760, 0.95);
			make_book("Empty Folder", 0, "x", 300, 300, 0.5);
			make_book("Huge Cover", 3, "Chapter %d", 2400, 2400, 0.2); // over the size limit: placeholder
		}
		if (!one && !none) {
			// A quick-save record newer than anything in state.tsv must win at start-up.
			FILE* nf = fopen("tests/out/data/now.tsv", "w"); fprintf(nf, "Dune\t03 - Arrakis Part.mp3\t77\t%lld        \n", (long long)time(NULL) - 5000); fclose(nf);
		}
		art_ctx = make_ctx(SCR_W, ART_H); menu_ctx = make_ctx(SCR_W, MENU_H);
		dec_init(); store_init(); bool snd = player_init(); art_init(); app_init(snd);
		printf("books: %d\n", nbooks);
		for (int i = 0; i < nbooks; i++) printf("  %-45s %2d chapters, first \"%s\", second \"%s\", cover %s\n", books[i].dir, books[i].nch, books[i].ch[0].name, books[i].nch > 1 ? books[i].ch[1].name : "", books[i].cover ? books[i].cover : "-");
		if (none) { check("no books", nbooks == 0); idle(10); snapshot("empty"); tap(64, 210); idle(15); snapshot("empty_shelf"); return 0; }
		if (one) {
			check("one book", nbooks == 1);
			settle(1500); snapshot("one_book"); idle(400); snapshot("one_book_later"); // must never fade
			return 0;
		}
		check("7 books (empty folder skipped)", nbooks == 7);
		check("natural chapter order", !strcmp(books[5].ch[1].name, "Chapter 2") && !strcmp(books[5].ch[9].name, "Chapter 10"));
		check("junk file ignored", books[1].nch == 12);
		check("quick-save record restored", books[1].cur == 2 && books[1].ch[2].pos == 77);

		idle(2); snapshot("start_first_frame");
		settle(2500); snapshot("home_carousel");
		idle(30); snapshot("carousel_midfade");
		idle(40); snapshot("carousel_next");
		tap(64, 210); idle(15); settle(1500); snapshot("shelf_recent");
		tap(155, 60); idle(10); snapshot("shelf_az");
		tap(64, 150); idle(50); snapshot("shelf_selected");
		drag(120, 280, 120, 110); snapshot("shelf_scrolled");
		drag(120, 120, 120, 300);
		hold(170, 150, 45); idle(10); snapshot("book_sheet");
		tap(120, 290); idle(5); // cancel
		tap(64, 150); idle(3); tap(64, 150); idle(20); settle(600); snapshot("player");
		check("player started", sim.state == PL_PLAYING);
		sim.pos = 431; idle(30); snapshot("player_playing");
		drag(30, 215, 180, 215); snapshot("player_scrubbed");
		// Playback speed: the button under the chapters button opens a slider with presets.
		tap(214, 60); idle(5); snapshot("speed_sheet");
		tap(19 + 2 * 52 + 20, 116 + 120); idle(3); check("preset 1.5x", settings.speed == 150 && sim_speed == 1.5f);
		drag(34, 200, 34 + 43, 200); check("slider to 1.25x", settings.speed == 125);
		drag(77, 200, 230, 204); check("slider clamps at 2x", settings.speed == 200); snapshot("speed_2x");
		tap(19 + 52 + 20, 116 + 120); idle(3); check("preset 1.25x", settings.speed == 125);
		tap(120, 116 + 168); idle(5); check("Done closes; player untouched", sim.state == PL_PLAYING); snapshot("player_fast");
		tap(214, 60); idle(3); tap(19 + 20, 116 + 120); idle(2); tap(120, 60); idle(3); check("back to 1x, closed by tapping outside", settings.speed == 100);
		// Volume boost: the speaker button under the speed button, same kind of sheet.
		tap(214, 100); idle(5); tap(19 + 2 * 52 + 20, 116 + 120); idle(3); check("boost preset 150%", settings.boost == 150 && sim_boost == 150 && settings.speed == 100);
		drag(120, 200, 230, 200); check("boost slider clamps at 200%", settings.boost == 200); snapshot("boost_sheet");
		tap(19 + 52 + 20, 116 + 120); idle(2); tap(120, 116 + 168); idle(5); check("boost 125%, sheet closed, still playing", settings.boost == 125 && sim.state == PL_PLAYING); snapshot("player_boosted");
		tap(120, 282); idle(10); snapshot("player_paused");
		check("paused", sim.state == PL_PAUSED);
		tap(120, 282); tap(218, 282); tap(218, 282); tap(218, 282); idle(10);
		sim.pos = 300; idle(5);
		tap(214, 24); idle(15); snapshot("chapters");
		drag(120, 280, 120, 120); snapshot("chapters_scrolled");
		tap(120, 180); idle(15); snapshot("chapters_jumped");
		tap(26, 24); idle(10); tap(26, 24); idle(15); snapshot("shelf_with_mini");
		tap(26, 24); idle(15); snapshot("home_with_mini");
		tap(176, 210); idle(15); snapshot("settings");
		tap(120, 70); tap(120, 112); tap(120, 238); tap(120, 262); idle(5); snapshot("settings_changed");
		check("L / R off by default, on after a tap", settings.lr_on && settings.skip_back == 10 && settings.shutoff_min == 15 && settings.stop_eoc);
		drag(120, 250, 120, 60); snapshot("settings_scrolled");
		drag(120, 60, 120, 300);

		// Stop at end of chapter: the next chapter is loaded but paused, and the setting clears itself.
		int cur0 = -1, lb = -1;
		for (int i = 0; i < nbooks; i++) if (lb < 0 || books[i].last_played > books[lb].last_played) lb = i;
		cur0 = books[lb].cur;
		sim.pos = sim.dur - 0.05; idle(10); snapshot("stopped_end_of_chapter");
		check("moved to next chapter, paused, one shot", books[lb].cur == cur0 + 1 && sim.state == PL_PAUSED && !settings.stop_eoc);
		tap(200, 293); idle(5); check("mini play button resumes", sim.state == PL_PLAYING);
		sim.pos = sim.dur - 0.05; idle(10); check("auto-advance plays", books[lb].cur == cur0 + 2 && sim.state == PL_PLAYING);

		// The periodic save while playing is the small in-place record, and it is the right size.
		{ uint64_t t0 = plat_time_ms(); while (plat_time_ms() - t0 < 15500) { idle(1); plat_sleep_ms(10); } }
		{ struct stat sb; check("quick save written in place (1024 bytes)", stat("tests/out/data/now.tsv", &sb) == 0 && sb.st_size == 1024); }
		// L / R.
		printf("-- shoulder buttons\n");
		sim.pos = 100; idle(2);
		key_hold(K_R, 60); check("tap R skips forward 30", fabs(sim.pos - 130) < 2);
		key_hold(K_L, 60); check("tap L skips back 10", fabs(sim.pos - 120) < 2);
		key_hold(K_L, 3200); check("hold L: chapter start", sim.pos < 3 && books[lb].cur == cur0 + 2);
		key_hold(K_L, 3200); check("hold L again: previous chapter", books[lb].cur == cur0 + 1);
		key_hold(K_R, 5200); check("hold R: next chapter", books[lb].cur == cur0 + 2);
		key_hold(K_R, 2000); check("short hold R: just a skip", books[lb].cur == cur0 + 2 && fabs(sim.pos - 30) < 4);

		// Closed lid: its own setting, independent of the open one.
		{
			printf("-- lid closed\n");
			settings.lr_on = false; if (sim.state != PL_PLAYING) player_set_paused(false);
			app_lid(false, plat_time_ms()); sim.pos = 200; idle(2);
			settings.lid_mode = LID_NONE; key_hold(K_R, 60); check("closed, no function: R ignored", fabs(sim.pos - 200) < 2 && sim.state == PL_PLAYING);
			settings.lid_mode = LID_SKIP; key_hold(K_R, 60); check("closed, scrub and skip: R skips though open-lid L/R is off", fabs(sim.pos - 230) < 2);
			settings.lid_mode = LID_BOTH_PAUSE; key_hold(K_L, 60); check("both pause: L alone does nothing", sim.state == PL_PLAYING && fabs(sim.pos - 230) < 2);
			key_hold(K_R, 60); check("both pause: R alone does nothing", sim.state == PL_PLAYING && fabs(sim.pos - 230) < 2);
			key_hold(K_L | K_R, 60); check("both pause: L + R pauses, console held awake", sim.state == PL_PAUSED && app_hold_awake());
			key_hold(K_L | K_R, 60); check("both pause: L + R again resumes", sim.state == PL_PLAYING && !app_hold_awake());
			key_hold(K_L | K_R, 1500); check("both pause: a long squeeze toggles once", sim.state == PL_PAUSED && app_hold_awake());
			{
				// Letting go of one button and pressing it again does not toggle a second time.
				Input in = {0}; in.down = in.held = K_L | K_R; step(&in); in.down = 0; in.held = K_L; step(&in);
				in.down = K_R; in.held = K_L | K_R; step(&in); memset(&in, 0, sizeof(in)); step(&in);
				check("both pause: re-pressing one button of a squeeze is one toggle", sim.state == PL_PLAYING);
				key_hold(K_L | K_R, 60);
				check("both pause: paused again", sim.state == PL_PAUSED && app_hold_awake());
			}
			{
				// It stays awake however long it is left paused, unless auto shutoff is set.
				uint64_t t = plat_time_ms(); int keep = settings.shutoff_min; settings.shutoff_min = 0;
				app_lid(false, t + 3 * 3600000ULL); check("paused 3 hours, no auto shutoff: still awake", app_hold_awake() && !app_shutoff_fired());
				settings.shutoff_min = 30; app_lid(false, t + 4 * 3600000ULL);
				check("with auto shutoff set: released to sleep", !app_hold_awake() && app_shutoff_fired());
				settings.shutoff_min = keep;
			}
			app_lid(true, plat_time_ms()); idle(2); check("opening the lid ends the hold", !app_hold_awake() && !app_shutoff_fired());
			key_hold(K_L, 60); check("open again with L/R off: L ignored", sim.state == PL_PAUSED);
			player_set_paused(false); settings.lid_mode = LID_BOTH_PAUSE; settings.lr_on = true; idle(2); tap(26, 24); idle(8); tap(176, 210); idle(15); snapshot("settings_lid_mode"); settings.lid_mode = LID_NONE; tap(26, 24); idle(8);
		}
		// Auto shutoff with a fake clock.
		{
			uint64_t Tm = 5000000; settings.shutoff_min = 15;
			app_lid(true, Tm); app_lid(false, Tm + 1000); app_lid(false, Tm + 1000 + 14 * 60000);
			check("14 min: still playing", !app_shutoff_fired() && sim.state == PL_PLAYING);
			app_lid(false, Tm + 1000 + 15 * 60000);
			check("15 min: paused, sleep allowed", app_shutoff_fired() && sim.state == PL_PAUSED);
			app_lid(true, Tm + 20 * 60000); idle(3);
			check("lid opened: stays paused", !app_shutoff_fired() && sim.state == PL_PAUSED);
			snapshot("after_shutoff");
			settings.shutoff_min = 0;
		}

		// Finish the book.
		tap(120, 293); idle(10); // mini pill body -> player
		for (int i = 0; i < 40 && !books[lb].finished; i++) { if (sim.state == PL_PAUSED) player_set_paused(false); sim.pos = sim.dur - 0.01; idle(4); }
		check("book finished", books[lb].finished && sim.state == PL_STOPPED);
		idle(5); snapshot("book_finished");
		tap(26, 24); idle(10); tap(26, 24); idle(10);
		tap(64, 210); idle(20); settle(300); snapshot("shelf_finished_tick");
		// A file that won't play.
		sim_fail = true; tap(176, 150); idle(2); tap(176, 150); idle(20); snapshot("play_error"); sim_fail = false;

		Input q = {0}; q.down = q.held = K_START; step(&q);
		check("START quits", !running);
		app_shutdown(); art_exit(); store_flush();
		check("no draw-time image churn; images freed", live_images == 0);
		printf("MAX vertices in a frame: %ld (%s); budget %d\n", max_verts, max_name, 16384 * 6);
		printf("-- saved files\n"); fflush(stdout);
		system("ls -la tests/out/data tests/out/data/covers | head -30; cat tests/out/data/settings.txt; grep -c . tests/out/data/state.tsv; grep '^B' tests/out/data/state.tsv; grep '^C' tests/out/data/state.tsv | head -8");
	}
	return 0;
}
