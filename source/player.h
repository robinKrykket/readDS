// Audio playback: a decode thread feeding NDSP. All functions are called from the main thread
// and never block on the SD card.
#pragma once
#include <stdbool.h>

typedef enum { PL_STOPPED, PL_LOADING, PL_PLAYING, PL_PAUSED, PL_ENDED, PL_ERROR } PlState;

typedef struct {
	PlState state;
	double pos, dur; // seconds (dur 0 if unknown)
	char err[128];
} PlInfo;

bool player_init(void); // false if the DSP could not be started (missing dspfirm.cdc)
// Returns false if the audio thread did not stop in time (sound is then left initialised).
bool player_exit(void);

// Play an MP3 file from `start` seconds. With paused set it is loaded but waits for
// player_set_paused(false).
void player_play(const char* path, double start, bool paused);
void player_stop(void);
void player_set_paused(bool paused);
void player_seek(double sec);
// Playback speed, 1.0 (normal) to 2.0, without changing the pitch. Takes effect within a second.
void player_set_speed(float tempo);
// Volume boost, 100 (normal) to 200 percent. Applies to audio decoded from now on.
void player_set_boost(int percent);
void player_get(PlInfo* out);
// True while audio is (or is about to be) audible: used for the sleep/lid policy.
bool player_active(void);
