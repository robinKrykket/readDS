// Book covers. JPEGs are decoded on a background thread, scaled for the two places they are
// shown, and cached on the SD card so each cover is only ever decoded once.
#pragma once
#include <stdbool.h>

#include "gfx.h"

#define THUMB_MAX 96 // shelf covers fit in a square this big

void art_init(void); // after store_init; starts the background worker
bool art_exit(void); // false if the worker would not stop in time
// Main thread, once per frame, outside drawing: turns finished loads into images.
void art_update(void);

// Full-screen artwork for the left screen (SCR_W x ART_H): the cover over a blurred copy of
// itself. NULL while it is loading or if the book has no usable cover; asking starts the load.
const GfxImage* art_screen(int book);
// Shelf thumbnail and its size. NULL as above.
const GfxImage* art_thumb(int book, int* w, int* h);
// True while the book has a cover that is still on its way.
bool art_screen_pending(int book);
