// Small portable string helpers.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void hash_hex(const char* s, char out[17]);
// Copy with truncation that never splits a UTF-8 sequence.
void str_copy(char* dst, size_t cap, const char* src);
size_t utf8_trunc(const char* s, size_t max);
// "M:SS" or "H:MM:SS"
void fmt_time(int sec, char* out, size_t cap);
bool str_ends_with_ci(const char* s, const char* suffix);
// Case-insensitive compare in which runs of digits compare as numbers ("Chapter 2" < "Chapter 10").
int str_natcmp(const char* a, const char* b);
