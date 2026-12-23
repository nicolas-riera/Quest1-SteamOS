// Unit test of quest1_black_lift.h: off changes nothing; on, black becomes the level the panels keep lit at any brightness,
// the curve rises everywhere without a step, the levels over the knee and what lies beyond the render are untouched.
// Build: gcc -std=gnu11 -O2 test_black_lift.c -o test_black_lift -lm
#include "quest1_black_lift.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

//! The 8-bit level the warp writes for the 8-bit level `i`
static int
out8(int i, float lift)
{
	return (int)lroundf(255.0f * q1_black_lift_apply((float)i / 255.0f, lift));
}

int
main(void)
{
	// off: no lift at any brightness, and no lift changes no level by a bit
	for (int pct = -1; pct <= 100; pct++) {
		CHECK(q1_black_lift(false, (float)pct) == 0.0f);
	}
	for (int i = 0; i <= 4096; i++) {
		CHECK(q1_black_lift_apply((float)i / 4096.0f, 0.0f) == (float)i / 4096.0f);
	}

	// on: the panels (the buffer's level times apply_pcc's gain) get the same level for black at any brightness the user
	// can set (SteamVR's slider: 20 % and up; its property's least: 3 %), and more light never comes from less brightness
	float last = 1.0f;
	for (int pct = 3; pct <= 100; pct++) {
		const float gain = powf((float)pct / 100.0f, 1.0f / 2.2f), lift = q1_black_lift(true, (float)pct);
		if (pct >= 4) {
			CHECK(fabsf(q1_black_lift_apply(0.0f, lift) * gain * 255.0f - Q1_BLACK_LIFT_CODE) < 0.01f);
		}
		CHECK(lift <= last);
		last = lift;
	}
	CHECK(out8(0, q1_black_lift(true, 100.0f)) == (int)Q1_BLACK_LIFT_CODE);
	CHECK(q1_black_lift(true, -1.0f) == q1_black_lift(true, 100.0f)); // no brightness applied yet

	for (int pct = 1; pct <= 100; pct++) {
		const float lift = q1_black_lift(true, (float)pct), knee = Q1_BLACK_KNEE * lift;
		CHECK(lift > 0.0f && knee <= 1.0001f);
		// nothing moves from the knee up, white included
		CHECK(q1_black_lift_apply(1.0f, lift) - 1.0f < 1e-6f);
		for (int i = 0; i < 256; i++) {
			if ((float)i / 255.0f >= knee) {
				CHECK(q1_black_lift_apply((float)i / 255.0f, lift) == (float)i / 255.0f);
			}
		}
		// 8-bit levels: never down, never two apart for neighbours (no banding step), never two in a row merged
		for (int i = 1; i < 256; i++) {
			const int d = out8(i, lift) - out8(i - 1, lift);
			CHECK(d == 0 || d == 1);
			CHECK(i < 2 || out8(i, lift) > out8(i - 2, lift));
			CHECK(out8(i, lift) >= i);
		}
		// continuous, its slope too: from 1 - 2 / Q1_BLACK_KNEE at black to 1 at the knee, always growing
		float slope = 0.0f;
		const float h = 1.0f / 1024.0f;
		for (int i = 0; i < 1023; i++) {
			const float c = (float)i * h, s = (q1_black_lift_apply(c + h, lift) - q1_black_lift_apply(c, lift)) / h;
			CHECK(s > 1.0f - 2.0f / Q1_BLACK_KNEE - 1e-3f && s < 1.0f + 1e-3f);
			CHECK(s > slope - 1e-3f && (i == 0 || s - slope < 2.0f * h / (Q1_BLACK_KNEE * knee) * 1.1f + 1e-3f));
			slope = s;
		}
	}
	// the mid-tones at full brightness: none over a quarter of the range moves
	CHECK(Q1_BLACK_KNEE * q1_black_lift(true, 100.0f) < 0.25f);

	// in the render: lifted, its very edge included (where a fast turn's places are kept); beyond it: not, whichever
	// channel is beyond, nor behind the eye (-10)
	const float mid[6] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f}, edge[6] = {0, 1, 0, 1, 0, 1};
	CHECK(q1_black_lift_inside(mid) && q1_black_lift_inside(edge));
	for (int i = 0; i < 6; i++) {
		const float beyond[4] = {-0.001f, 1.001f, -10.0f, NAN};
		for (int k = 0; k < 4; k++) {
			float uv[6] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
			uv[i] = beyond[k];
			CHECK(!q1_black_lift_inside(uv));
		}
	}

	if (fails) {
		fprintf(stderr, "black lift: %d checks failed\n", fails);
		return 1;
	}
	printf("black lift: all checks passed\n");
	return 0;
}
