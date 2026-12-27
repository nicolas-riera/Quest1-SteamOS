// Unit test of quest1_tone.h: 72 Hz and a rate nobody measured are left as they are; at the others black stays black, the tables
// rise everywhere without a jump, never leave the range, and go the way the measures do.
// Build: gcc -std=gnu11 -O2 test_tone.c -o test_tone -lm
#include "quest1_tone.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

static uint32_t t[3][Q1_TONE_LEN];

//! What the table adds to the level `v` of 255, in levels
static float
adds(int c, int v)
{
	const int i = v * (Q1_TONE_LEN - 1) / 255;
	return ((float)t[c][i] - (float)i) * 255.0f / (Q1_TONE_LEN - 1);
}

int
main(void)
{
	const uint32_t none[] = {0, 72, 75, 120};
	for (int n = 0; n < 4; n++) {
		CHECK(!q1_tone_table(none[n], t));
		for (int c = 0; c < 3; c++) {
			for (uint32_t i = 0; i < Q1_TONE_LEN; i++) {
				CHECK(t[c][i] == i);
			}
		}
	}
	const uint32_t hz[] = {60, 80, 90, 104};
	for (int n = 0; n < 4; n++) {
		CHECK(q1_tone_table(hz[n], t));
		for (int c = 0; c < 3; c++) {
			CHECK(t[c][0] == 0);
			for (int i = 1; i < Q1_TONE_LEN; i++) {
				CHECK(t[c][i] >= t[c][i - 1] && t[c][i] - t[c][i - 1] <= 2 && t[c][i] < Q1_TONE_LEN);
			}
			CHECK(t[c][Q1_TONE_LEN - 1] >= 1000); // white stays white
			// 60 Hz gives too much light in the dark, 80 and 90 too little, 90 the least
			const float d = adds(c, 32);
			CHECK(hz[n] == 60 ? d < -0.5f : hz[n] == 104 ? d > -0.5f : d > 0.5f);
		}
		CHECK(adds(1, 32) * (hz[n] == 60 ? -1 : 1) > adds(0, 32) * (hz[n] == 60 ? -1 : 1)); // green the most
	}
	q1_tone_table(80, t);
	const float at80 = adds(1, 32);
	q1_tone_table(90, t);
	CHECK(adds(1, 32) > at80);
	q1_tone_table(104, t);
	CHECK(adds(1, 200) < -1.5f); // too much light from the middle up

	CHECK(q1_tone_known("dyn_fps_en=1\npanel_name=Dual Samsung video mode dsi panel\n"));
	CHECK(!q1_tone_known("dyn_fps_en=1\npanel_name=Dual AUO video mode dsi panel w/ DSC+SPR\n"));
	CHECK(!q1_tone_known(""));
	if (fails == 0) {
		puts("ok");
	}
	return fails != 0;
}
