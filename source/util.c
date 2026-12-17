#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

void hash_hex(const char* s, char out[17])
{
	uint64_t h = 0xcbf29ce484222325ULL;
	for (; *s; s++) {
		h ^= (unsigned char)*s;
		h *= 0x100000001b3ULL;
	}
	snprintf(out, 17, "%08lx%08lx", (unsigned long)(h >> 32), (unsigned long)(h & 0xffffffffUL));
}

size_t utf8_trunc(const char* s, size_t max)
{
	size_t len = strlen(s);
	if (len <= max) return len;
	size_t n = max;
	// Back up over continuation bytes so we never cut a sequence in half.
	while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
	return n;
}

void str_copy(char* dst, size_t cap, const char* src)
{
	if (!cap) return;
	size_t n = utf8_trunc(src, cap - 1);
	memmove(dst, src, n);
	dst[n] = 0;
}

void fmt_time(int sec, char* out, size_t cap)
{
	if (sec < 0) sec = 0;
	int h = sec / 3600, m = (sec / 60) % 60, s = sec % 60;
	if (h) snprintf(out, cap, "%d:%02d:%02d", h, m, s);
	else snprintf(out, cap, "%d:%02d", m, s);
}

bool str_ends_with_ci(const char* s, const char* suffix)
{
	size_t a = strlen(s), b = strlen(suffix);
	return a >= b && strcasecmp(s + a - b, suffix) == 0;
}

int str_natcmp(const char* a, const char* b)
{
	const unsigned char *p = (const unsigned char*)a, *q = (const unsigned char*)b;
	while (*p && *q) {
		if (isdigit(*p) && isdigit(*q)) {
			while (*p == '0') p++;
			while (*q == '0') q++;
			const unsigned char *ps = p, *qs = q;
			while (isdigit(*p)) p++;
			while (isdigit(*q)) q++;
			size_t lp = (size_t)(p - ps), lq = (size_t)(q - qs);
			if (lp != lq) return lp < lq ? -1 : 1; // more digits = bigger number
			int c = memcmp(ps, qs, lp);
			if (c) return c < 0 ? -1 : 1;
			continue;
		}
		int ca = tolower(*p), cb = tolower(*q);
		if (ca != cb) return ca < cb ? -1 : 1;
		p++;
		q++;
	}
	if (*p) return 1;
	if (*q) return -1;
	return strcmp(a, b); // stable order for names that differ only in case or zero padding
}
