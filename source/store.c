#include "store.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "decoder.h"
#include "plat.h"
#include "util.h"

Book books[MAX_BOOKS];
int nbooks;
Settings settings = {
	.lr_on = false, .skip_back = 30, .skip_fwd = 30, .lid_mode = LID_NONE, .shutoff_min = 0,
	.stop_eoc = false, .rewind = true, .lefty = false, .sort = SORT_RECENT, .speed = 100, .boost = 100,
};

static volatile bool state_dirty;
static bool settings_dirty;
// Saved lines for books or chapters that are not on the card right now. They are written back
// untouched, so taking a book off the card and putting it back keeps its place.
static char** orphans;
static int norphans;

void store_touch(void) { state_dirty = true; }
void settings_touch(void) { settings_dirty = true; }

static char* dup_str(const char* s)
{
	size_t n = strlen(s) + 1;
	char* d = malloc(n);
	if (d) memcpy(d, s, n);
	return d;
}

void chapter_path(const Book* b, int ch, char* out, int cap)
{
	snprintf(out, (size_t)cap, "%s/%s/%s", BOOKS_DIR, b->dir, b->ch[ch].file);
}

void cover_path(const Book* b, char* out, int cap)
{
	snprintf(out, (size_t)cap, "%s/%s/%s", BOOKS_DIR, b->dir, b->cover ? b->cover : "");
}

// Write to a temp file and rename, so a power cut can't leave a half-written file.
static FILE* save_begin(const char* name, char* tmp, int cap)
{
	snprintf(tmp, (size_t)cap, "%s/%s.tmp", APP_DIR, name);
	return fopen(tmp, "w");
}

static void save_end(FILE* f, const char* name, const char* tmp)
{
	bool ok = !ferror(f);
	ok = fclose(f) == 0 && ok;
	char final[300];
	snprintf(final, sizeof(final), "%s/%s", APP_DIR, name);
	if (ok) {
		remove(final); // the SD card driver won't rename over an existing file
		rename(tmp, final);
	} else {
		remove(tmp);
	}
}

// --- settings -----------------------------------------------------------------------------------

static int clamp_opt(int v, const int* opts, int n, int def)
{
	for (int i = 0; i < n; i++)
		if (opts[i] == v) return v;
	return def;
}

static void settings_load(void)
{
	FILE* f = fopen(APP_DIR "/settings.txt", "r");
	if (!f) return;
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		char* eq = strchr(line, '=');
		if (!eq) continue;
		*eq = 0;
		int v = atoi(eq + 1);
		if (!strcmp(line, "lr_on")) settings.lr_on = v != 0;
		else if (!strcmp(line, "skip_back")) settings.skip_back = v;
		else if (!strcmp(line, "skip_fwd")) settings.skip_fwd = v;
		else if (!strcmp(line, "lid_buttons")) settings.lid_mode = v ? LID_SKIP : LID_NONE; // older versions
		else if (!strcmp(line, "lid_mode")) settings.lid_mode = v == 3 ? LID_BOTH_PAUSE : v >= LID_NONE && v <= LID_BOTH_PAUSE ? v : LID_NONE; // 2 / 3 were right / left alone
		else if (!strcmp(line, "shutoff_min")) settings.shutoff_min = v;
		else if (!strcmp(line, "stop_eoc")) settings.stop_eoc = v != 0;
		else if (!strcmp(line, "rewind")) settings.rewind = v != 0;
		else if (!strcmp(line, "lefty")) settings.lefty = v != 0;
		else if (!strcmp(line, "speed")) settings.speed = v;
		else if (!strcmp(line, "boost")) settings.boost = v;
		else if (!strcmp(line, "sort")) settings.sort = v == SORT_AZ ? SORT_AZ : SORT_RECENT;
	}
	fclose(f);
	static const int back[] = {10, 15, 30}, fwd[] = {15, 30, 45, 60};
	settings.skip_back = clamp_opt(settings.skip_back, back, 3, 30);
	settings.skip_fwd = clamp_opt(settings.skip_fwd, fwd, 4, 30);
	if (settings.speed < 100 || settings.speed > 200) settings.speed = 100;
	if (settings.boost < 100 || settings.boost > 200) settings.boost = 100;
	if (settings.shutoff_min < 0 || settings.shutoff_min > 12 * 60) settings.shutoff_min = 0;
}

static void settings_save(void)
{
	char tmp[300];
	FILE* f = save_begin("settings.txt", tmp, sizeof(tmp));
	if (!f) return;
	fprintf(f, "lr_on=%d\nskip_back=%d\nskip_fwd=%d\nlid_mode=%d\nshutoff_min=%d\nstop_eoc=%d\nrewind=%d\nlefty=%d\nsort=%d\nspeed=%d\nboost=%d\n",
		settings.lr_on, settings.skip_back, settings.skip_fwd, settings.lid_mode, settings.shutoff_min,
		settings.stop_eoc, settings.rewind, settings.lefty, settings.sort, settings.speed, settings.boost);
	save_end(f, "settings.txt", tmp);
}

// --- library scan -------------------------------------------------------------------------------

static bool is_dir(const char* path, const struct dirent* e)
{
#ifdef DT_DIR
	if (e->d_type == DT_DIR) return true;
	if (e->d_type != DT_UNKNOWN) return false;
#endif
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int cmp_chapter(const void* a, const void* b)
{
	return str_natcmp(((const Chapter*)a)->file, ((const Chapter*)b)->file);
}

static int cmp_book(const void* a, const void* b)
{
	return str_natcmp(((const Book*)a)->dir, ((const Book*)b)->dir);
}

static void scan_book(const char* dir)
{
	char path[600];
	snprintf(path, sizeof(path), "%s/%s", BOOKS_DIR, dir);
	DIR* d = opendir(path);
	if (!d) return;
	Book b;
	memset(&b, 0, sizeof(b));
	int cap = 0;
	struct dirent* e;
	while ((e = readdir(d))) {
		const char* n = e->d_name;
		if (n[0] == '.') continue; // also skips the "._name" files macOS leaves on SD cards
		if (str_ends_with_ci(n, ".mp3")) {
			if (b.nch >= MAX_CHAPTERS) continue;
			if (b.nch == cap) {
				int ncap = cap ? cap * 2 : 16;
				Chapter* nc = realloc(b.ch, (size_t)ncap * sizeof(Chapter));
				if (!nc) continue;
				b.ch = nc;
				cap = ncap;
			}
			Chapter* c = &b.ch[b.nch];
			memset(c, 0, sizeof(*c));
			c->file = dup_str(n);
			c->name = dup_str(n);
			if (!c->file || !c->name) {
				free(c->file);
				free(c->name);
				continue;
			}
			c->name[strlen(n) - 4] = 0; // drop ".mp3"
			b.nch++;
		} else if (str_ends_with_ci(n, ".jpg") || str_ends_with_ci(n, ".jpeg")) {
			// The first picture in name order is the cover.
			if (!b.cover || str_natcmp(n, b.cover) < 0) {
				char* c = dup_str(n);
				if (c) {
					free(b.cover);
					b.cover = c;
				}
			}
		}
	}
	closedir(d);
	b.dir = b.nch ? dup_str(dir) : NULL;
	if (!b.dir) {
		for (int i = 0; i < b.nch; i++) {
			free(b.ch[i].file);
			free(b.ch[i].name);
		}
		free(b.ch);
		free(b.cover);
		return;
	}
	qsort(b.ch, (size_t)b.nch, sizeof(Chapter), cmp_chapter);
	books[nbooks++] = b;
}

static void scan_library(void)
{
	DIR* d = opendir(BOOKS_DIR);
	if (!d) return;
	struct dirent* e;
	while (nbooks < MAX_BOOKS && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char path[600];
		snprintf(path, sizeof(path), "%s/%s", BOOKS_DIR, e->d_name);
		if (is_dir(path, e)) scan_book(e->d_name);
	}
	closedir(d);
	qsort(books, (size_t)nbooks, sizeof(Book), cmp_book);
}

// --- saved positions ----------------------------------------------------------------------------
// state.tsv, tab separated:
//   B <folder> <current chapter file> <last played> <finished>
//   C <folder> <chapter file> <position> <length>

static Book* find_book(const char* dir)
{
	for (int i = 0; i < nbooks; i++)
		if (!strcmp(books[i].dir, dir)) return &books[i];
	return NULL;
}

static int find_chapter(const Book* b, const char* file)
{
	for (int i = 0; i < b->nch; i++)
		if (!strcmp(b->ch[i].file, file)) return i;
	return -1;
}

static void orphan_add(const char* line)
{
	char** n = realloc(orphans, (size_t)(norphans + 1) * sizeof(char*));
	if (!n) return;
	orphans = n;
	if ((orphans[norphans] = dup_str(line))) norphans++;
}

static void state_load(void)
{
	FILE* f = fopen(APP_DIR "/state.tsv", "r");
	if (!f) return;
	char line[1200], copy[1200];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!line[0]) continue;
		strcpy(copy, line);
		char* fld[5] = {0};
		int n = 0;
		for (char* p = copy; n < 5; n++) {
			fld[n] = p;
			char* tab = strchr(p, '\t');
			if (!tab) { n++; break; }
			*tab = 0;
			p = tab + 1;
		}
		if (n < 5) continue;
		Book* b = find_book(fld[1]);
		if (!b) {
			orphan_add(line);
			continue;
		}
		if (fld[0][0] == 'B') {
			int c = find_chapter(b, fld[2]);
			b->cur = c >= 0 ? c : 0;
			b->last_played = atoll(fld[3]);
			b->finished = atoi(fld[4]) != 0;
		} else if (fld[0][0] == 'C') {
			int c = find_chapter(b, fld[2]);
			if (c < 0) {
				orphan_add(line);
				continue;
			}
			int pos = atoi(fld[3]), dur = atoi(fld[4]);
			b->ch[c].pos = pos > 0 ? pos : 0;
			b->ch[c].dur = dur > 0 ? dur : 0;
		}
	}
	fclose(f);
}

static void state_save(void)
{
	char tmp[300];
	FILE* f = save_begin("state.tsv", tmp, sizeof(tmp));
	if (!f) return;
	for (int i = 0; i < nbooks; i++) {
		const Book* b = &books[i];
		fprintf(f, "B\t%s\t%s\t%lld\t%d\n", b->dir, b->ch[b->cur].file, b->last_played, b->finished ? 1 : 0);
		for (int c = 0; c < b->nch; c++)
			if (b->ch[c].pos > 0 || b->ch[c].dur > 0)
				fprintf(f, "C\t%s\t%s\t%d\t%d\n", b->dir, b->ch[c].file, b->ch[c].pos, b->ch[c].dur > 0 ? b->ch[c].dur : 0);
	}
	for (int i = 0; i < norphans; i++) fprintf(f, "%s\n", orphans[i]);
	save_end(f, "state.tsv", tmp);
}

// The quick-save file: one fixed-size record, overwritten in place. It only counts when it is
// newer than what state.tsv says about the same book.
#define NOW_SIZE 1024

void store_quick_save(const Book* b)
{
	char rec[NOW_SIZE];
	int n = snprintf(rec, sizeof(rec), "%s\t%s\t%d\t%lld", b->dir, b->ch[b->cur].file, b->ch[b->cur].pos, b->last_played);
	if (n <= 0 || n >= NOW_SIZE - 1) return;
	memset(rec + n, ' ', (size_t)(NOW_SIZE - n));
	rec[NOW_SIZE - 1] = '\n';
	FILE* f = fopen(APP_DIR "/now.tsv", "r+b");
	if (!f) f = fopen(APP_DIR "/now.tsv", "wb");
	if (!f) return;
	fwrite(rec, 1, NOW_SIZE, f);
	fclose(f);
}

static void now_load(void)
{
	FILE* f = fopen(APP_DIR "/now.tsv", "rb");
	if (!f) return;
	char rec[NOW_SIZE + 1];
	size_t n = fread(rec, 1, NOW_SIZE, f);
	fclose(f);
	rec[n] = 0;
	char* fld[4] = {rec, NULL, NULL, NULL};
	for (int i = 1; i < 4; i++) {
		char* tab = strchr(fld[i - 1], '\t');
		if (!tab) return;
		*tab = 0;
		fld[i] = tab + 1;
	}
	Book* b = find_book(fld[0]);
	int c = b ? find_chapter(b, fld[1]) : -1;
	long long when = atoll(fld[3]);
	if (c < 0 || when <= b->last_played) return;
	b->cur = c;
	b->ch[c].pos = atoi(fld[2]) > 0 ? atoi(fld[2]) : 0;
	b->last_played = when;
	b->finished = false;
	state_dirty = true;
}

// --- chapter lengths ----------------------------------------------------------------------------

bool store_probe_step(void)
{
	// books[] never changes after store_init, so walking it from the worker is safe; a length is
	// a single int the main thread only reads.
	static int bi, ci;
	for (; bi < nbooks; bi++, ci = 0) {
		for (; ci < books[bi].nch; ci++) {
			Chapter* c = &books[bi].ch[ci];
			if (c->dur != 0) continue;
			char path[900];
			chapter_path(&books[bi], ci, path, sizeof(path));
			int dur = (int)(dec_probe_duration(path) + 0.5);
			if (c->dur == 0) c->dur = dur > 0 ? dur : -1; // the player may have filled it in meanwhile
			state_dirty = true;
			ci++;
			return true;
		}
	}
	return false;
}

// ------------------------------------------------------------------------------------------------

void store_init(void)
{
	mkdir("sdmc:/3ds", 0777); // harmless on a PC: just fails
	mkdir(APP_DIR, 0777);
	mkdir(APP_DIR "/covers", 0777);
	settings_load();
	scan_library();
	state_load();
	now_load();
}

void store_flush(void)
{
	if (state_dirty) {
		state_dirty = false;
		state_save();
	}
	if (settings_dirty) {
		settings_dirty = false;
		settings_save();
	}
}
