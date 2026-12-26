/* test_q1engines_expo.c: q1engines_expo.h, the hands' auto exposure step. Exits 0 when every check passes.
 * gcc -std=gnu11 -o /tmp/t test_q1engines_expo.c -lm && /tmp/t */
#include <stdio.h>

#include "q1engines_expo.h"

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
			fails++; \
		} \
	} while (0)
#define NEAR(a, b) (fabs((a) - (b)) < 1e-9)

int main(void)
{
	/* 2026-12-21: Meta's fixed 5 ms gain 3 gave saturated pictures (p50 and p98 at 255) in a sunny room */
	struct expo_pair x = {0.005, 3.0}, n = expo_next(x, 255, 255);
	CHECK(NEAR(n.exposure_s * n.gain, 0.0075)); /* clipped: halved at once */
	CHECK(NEAR(n.exposure_s, EXPO_MAX_S) && n.gain > 1);
	for (int i = 0; i < 40; i++)
		x = expo_next(x, 255, 255);
	CHECK(NEAR(x.exposure_s, EXPO_MIN_S) && NEAR(x.gain, 1)); /* down to the floor, gain first */
	/* the gain comes back only beyond the longest duration */
	struct expo_pair d = {0.001, 1.0};
	for (int i = 0; i < 40; i++)
		d = expo_next(d, 5, 10);
	CHECK(NEAR(d.exposure_s, EXPO_MAX_S) && NEAR(d.gain, EXPO_MAX_GAIN));
	d = (struct expo_pair){0.001, 1.0};
	d = expo_next(d, 5, 10);
	CHECK(NEAR(d.exposure_s, 0.00125) && NEAR(d.gain, 1)); /* at most +25 % a step */
	/* at the target: kept */
	struct expo_pair t = expo_next((struct expo_pair){0.002, 1.0}, 60, (int)EXPO_TARGET);
	CHECK(NEAR(t.exposure_s, 0.002) && NEAR(t.gain, 1));
	/* a little bright: down by the square root of the ratio, never more than half */
	t = expo_next((struct expo_pair){0.002, 1.0}, 140, 240);
	CHECK(t.exposure_s < 0.002 && t.exposure_s > 0.001);
	/* 2026-12-26, a window in view: p98 clipped whatever the setting, the median about as measured there */
	for (int s = 0; s < 2; s++) {
		struct expo_pair w = {s ? 0.004 : EXPO_MIN_S, 1.0};
		for (int i = 0; i < 60; i++)
			w = expo_next(w, (int)(82 * pow(w.exposure_s / 0.0009, 0.45)), 255);
		CHECK(w.exposure_s > 0.0014 && w.exposure_s <= EXPO_MEDIAN_S && NEAR(w.gain, 1));
	}
	/* a dark room with a lamp in view: the median alone never goes beyond EXPO_MEDIAN_S */
	d = (struct expo_pair){0.001, 1.0};
	for (int i = 0; i < 60; i++)
		d = expo_next(d, 5, 255);
	CHECK(NEAR(d.exposure_s, EXPO_MEDIAN_S) && NEAR(d.gain, 1));
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
