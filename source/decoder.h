// MP3 decoding (mpg123 in feed mode) from a file on the SD card.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct Decoder Decoder;

// Call once from the main thread before any other thread decodes.
bool dec_init(void);

Decoder* dec_open_file(const char* path);
void dec_close(Decoder* d);

// Decode up to max_frames interleaved 16-bit frames in the current format.
// Returns frames decoded (>0), 0 at end of audio, -1 on error.
int dec_read(Decoder* d, int16_t* out, int max_frames);

// Output format of the frames dec_read returns next. rate is 0 until the first frame is seen.
// dec_format_gen changes whenever the format does.
int dec_rate(Decoder* d);
int dec_channels(Decoder* d);
int dec_format_gen(Decoder* d);

// Seek to a time in seconds. Returns false if not possible yet (format unknown) or on failure.
bool dec_seek(Decoder* d, double sec);
double dec_tell(Decoder* d);     // position of the next frame dec_read will return, seconds
double dec_duration(Decoder* d); // estimated total length in seconds, 0 if unknown
void dec_error(Decoder* d, char* out, int cap);

// Length of an MP3 in seconds, estimated from its first frames and its size. 0 if it can't be read.
double dec_probe_duration(const char* path);
