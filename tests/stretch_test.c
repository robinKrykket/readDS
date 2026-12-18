// Host check of the time-stretcher: output length, pitch kept, no clicks, every tempo and format.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../source/stretch.h"

static int fails;
static void check(const char* what, int ok) { printf("  %s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

// Run `secs` of a 220 Hz tone (plus a little vibrato) through at `tempo`, in decoder-sized bites.
static void run(int rate, int ch, float tempo)
{
	Stretch* s = st_new();
	st_config(s, rate, ch);
	int total_in = rate * 6, fed = 0, got = 0, crossings = 0, max_jump = 0;
	int16_t in[1152 * 2], out[4096 * 2];
	int prev = 0;
	double ph = 0;
	for (;;) {
		int n = st_get(s, tempo, out, 4096);
		if (n == 0 && fed >= total_in) n = st_drain(s, out, 4096);
		for (int i = 0; i < n; i++) {
			int v = out[i * ch];
			if ((prev < 0) != (v < 0)) crossings++;
			if (got + i > 0 && abs(v - prev) > max_jump) max_jump = abs(v - prev);
			prev = v;
		}
		got += n;
		if (n) continue;
		if (fed >= total_in) break;
		int m = st_room(s) < 1152 ? st_room(s) : 1152;
		for (int i = 0; i < m; i++) {
			ph += 2 * M_PI * (220 + 6 * sin(fed * 0.0003)) / rate;
			int16_t v = (int16_t)(12000 * sin(ph));
			for (int c = 0; c < ch; c++) in[i * ch + c] = v;
			fed++;
		}
		st_put(s, in, m);
	}
	double out_secs = (double)got / rate, want = 6.0 / tempo, hz = crossings / 2.0 / out_secs;
	// A 220 Hz tone moves at most ~12000 * 2*pi*220/rate per sample; a click would be far more.
	int smooth = max_jump < (int)(12000 * 2 * M_PI * 226 / rate * 2.2) + 40;
	char what[160];
	snprintf(what, sizeof(what), "%5d Hz %s %.2fx: %.2f s out (want %.2f), tone %.0f Hz, biggest step %d", rate, ch == 2 ? "stereo" : "mono  ", tempo, out_secs, want, hz, max_jump);
	check(what, fabs(out_secs - want) < 0.12 && fabs(hz - 220) < 8 && smooth);
	st_free(s);
}

int main(void)
{
	static const int rates[] = {22050, 44100, 48000, 8000};
	static const float tempos[] = {1.0f, 1.05f, 1.25f, 1.5f, 1.75f, 2.0f};
	for (int r = 0; r < 4; r++)
		for (int c = 1; c <= 2; c++)
			for (int t = 0; t < 6; t++) run(rates[r], c, tempos[t]);
	// Volume boost.
	{
		int16_t a[5] = {1000, -1000, 0, 12000, -12000}, b[5] = {1000, -1000, 0, 12000, -12000};
		audio_boost(a, 5, 100);
		check("boost 100%: untouched", a[0] == 1000 && a[4] == -12000);
		audio_boost(b, 5, 200);
		check("boost 200%: quiet sound exactly doubled", b[0] == 2000 && b[1] == -2000 && b[2] == 0 && b[3] == 24000 && b[4] == -24000);
		int ok = 1, prev = -40000;
		for (int v = -32768; v <= 32767; v++) {
			int16_t x = (int16_t)v;
			audio_boost(&x, 1, 200);
			if (x < prev || x > 32767 || x < -32767 || (v > 0 && v <= 24000 && x < v) || (v < 0 && v >= -24000 && x > v)) ok = 0;
			prev = x;
		}
		check("boost 200%: never clips or wraps, order kept, nothing below the knee gets quieter", ok);
	}
	printf(fails ? "%d FAILED\n" : "all passed\n", fails);
	return fails != 0;
}
