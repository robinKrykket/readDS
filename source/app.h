// readDS application logic and screens.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gfx.h"

void app_init(bool sound_ok);
// Advance one frame. Returns false when the user asked to quit.
bool app_update(const Input* in);
void app_draw_art(void);  // the top screen: on the left when held like a book
void app_draw_menu(void); // the touch screen
// Save every position and the settings.
void app_shutdown(void);
// Tell the app whether the lid is open, once per frame, with a millisecond clock. This drives
// auto shutoff: some time after the lid closes during playback, playback is paused.
void app_lid(bool open, uint64_t now_ms);
// True from the moment auto shutoff fires until the lid is next opened: the console should
// be allowed to sleep.
bool app_shutoff_fired(void);
// True after playback was paused with a shoulder button while the lid is closed, until it is
// resumed, the lid opens or auto shutoff fires: the console must stay awake (a sleeping one
// can't see the button that would start it again).
bool app_hold_awake(void);
