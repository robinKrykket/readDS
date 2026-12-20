// The library (books found under /audiobooks) and everything saved on the SD card under
// /3ds/readDS: the position in every chapter, and settings. Main thread only, except that the
// background worker fills in chapter lengths (store_probe_step).
#pragma once
#include <stdbool.h>

#define MAX_BOOKS 96
#define MAX_CHAPTERS 600

typedef struct {
	char* file; // file name inside the book's folder
	char* name; // file name without its extension: what is shown
	int pos;    // seconds into this chapter
	int dur;    // length in seconds; 0 = not known yet, -1 = could not be read
} Chapter;

typedef struct {
	char* dir;   // folder name = title
	char* cover; // cover file name inside the folder, or NULL
	Chapter* ch;
	int nch;
	int cur;               // chapter being listened to
	long long last_played; // unix time, 0 = never
	bool finished;
} Book;

enum { SORT_RECENT = 0, SORT_AZ = 1 };
// What L and R do while the lid is closed.
enum { LID_NONE = 0, LID_SKIP = 1, LID_BOTH_PAUSE = 2 }; // 3 was "left pauses" in older versions

typedef struct {
	bool lr_on;              // L / R skip buttons enabled while the lid is open
	int skip_back, skip_fwd; // seconds
	int lid_mode;            // LID_*: what L / R do while the lid is closed
	int shutoff_min;         // auto shutoff this long after the lid closes; 0 = off
	bool stop_eoc;           // pause when the current chapter ends (one shot)
	bool rewind;             // go back a little when resuming after a long break
	bool lefty;              // rotate everything 180 degrees
	int sort;
	int speed;               // playback speed in percent, 100 .. 200
	int boost;               // volume boost in percent, 100 .. 200
} Settings;

extern Book books[MAX_BOOKS];
extern int nbooks;
extern Settings settings;

void store_init(void);  // load settings, scan the library, load saved positions
void store_touch(void); // positions changed
void settings_touch(void);
void store_flush(void); // write anything dirty
// Record where a book is right now with one small in-place write. Used while audio is playing,
// when a full save (new file, delete, rename) would hold the SD card long enough to starve it.
void store_quick_save(const Book* b);

void chapter_path(const Book* b, int ch, char* out, int cap);
void cover_path(const Book* b, char* out, int cap);

// Work out the length of one chapter that doesn't have one yet. Called from the background
// worker. Returns false when there is nothing left to do.
bool store_probe_step(void);
