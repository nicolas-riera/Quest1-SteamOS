// Unit test of quest1_denoise.c: its delay, the sound given back exactly, the fan taken out, a voice left whole.
// Build: gcc -std=gnu11 -O2 test_denoise.c -o test_denoise -lm
#define DN_TEST
#include "quest1_denoise.c"
#include <stdio.h>

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			failed++; \
			printf("FAILED line %d: %s\n", __LINE__, #c); \
		} \
	} while (0)

enum { LATE = 256, LEN = 48000 * 12, BLOCK = 480 };
static float in[LEN], clean[LEN], out[LEN];
static unsigned seed = 7;
static float noise(void) { return seed = seed * 1103515245u + 12345u, (float)((seed >> 16) & 0x7fff) / 16384.f - 1; }

//! dBFS of 20 ms from `at` on
static double level(const float *x, int at)
{
	double e = 0;
	for (int i = 0; i < 960; i++)
		e += x[at + i] * (double)x[at + i];
	return 10 * log10(e / 960 + 1e-12);
}

static void through(struct dn *d)
{
	for (int i = 0; i < LEN; i += BLOCK)
		dn_process(d, in + i, out + i, BLOCK);
}

int main(void)
{
	static struct dn d;
	dn_init(&d, 48000);

	// nothing taken: the input, LATE samples later (512 until 2026-12-23)
	dn_set_reduction(&d, 0);
	for (int i = 0; i < LEN; i++)
		in[i] = 0.3f * noise();
	through(&d);
	double worst = 0;
	for (int i = 4800; i < LEN; i++)
		worst = fmax(worst, fabs(out[i] - in[i - LATE]));
	printf("given back within %.1e, %d samples late\n", worst, LATE);
	CHECK(worst < 1e-4);

	// a fan at -45 dBFS; from 4 s on, words: 300 ms of a 140 Hz voice (12 harmonics) at -20 dBFS, 500 ms of pause
	dn_init(&d, 48000);
	float low = 0;
	for (int i = 0; i < LEN; i++) {
		low += 0.05f * (noise() - low);
		const float fan = 0.055f * (low + 0.02f * noise());
		const int w = i < 192000 ? -1 : (i - 192000) % 38400;
		clean[i] = 0;
		if (w >= 0 && w < 14400) {
			const float rise = fminf(1, fminf((float)w, (float)(14400 - w)) / 480);
			for (int h = 1; h <= 12; h++)
				clean[i] += rise * 0.12f / (float)h * sinf(2 * (float)M_PI * 140 * (float)h * (float)i / 48000);
		}
		in[i] = clean[i] + fan;
	}
	through(&d);
	double fan0 = 0, fan1 = 0;
	int pauses = 0, voice = 0, cut = 0;
	for (int i = 96000; i + 960 + LATE < LEN; i += 960) {
		const int w = i < 192000 ? -1 : (i - 192000) % 38400;
		const double a = level(in, i), b = level(out, i + LATE);
		if (w < 0 || w > 14400 + 14400)
			fan0 += a, fan1 += b, pauses++;
		else if (w + 960 <= 14400)
			voice++, cut += a - b > 2;
	}
	printf("the fan %.1f -> %.1f dBFS in the pauses; %d of %d frames of the voice lost over 2 dB\n", fan0 / pauses, fan1 / pauses,
	       cut, voice);
	CHECK(fan0 / pauses > -48 && fan0 / pauses < -42);
	CHECK(fan1 / pauses < fan0 / pauses - 14);
	CHECK(voice > 100 && cut == 0);
	printf(failed ? "%d failed\n" : "ok\n", failed);
	return failed != 0;
}
