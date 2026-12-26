// quest1_splash_fade.h: from the logo to black and from black to SteamVR's picture, with no step back and no jump.
#include "quest1_splash_fade.h"

#include <stdio.h>

static int fails;
#define CHECK(c) ((c) ? (void)0 : (void)(fails++, printf("line %d: %s\n", __LINE__, #c)))

int
main(void)
{
	CHECK(q1_fade_out_gain(0) == 256 && q1_fade_out_gain(Q1_FADE_OUT_FRAMES) == 0);
	for (int i = 1; i <= Q1_FADE_OUT_FRAMES; i++) {
		const uint32_t a = q1_fade_out_gain(i - 1), b = q1_fade_out_gain(i);
		CHECK(b < a && a - b < 26); // (a tenth of the whole at most in one frame)
	}
	CHECK(q1_fade_pixel(0x80ff8040, 256) == 0xffff8040);
	CHECK(q1_fade_pixel(0xffff8040, 128) == 0xff7f4020);
	CHECK(q1_fade_pixel(0xffffffff, 0) == 0xff000000);

	// black until the panels' rate is the one asked for
	const int64_t ms = 1000000;
	CHECK(q1_fade_dark(0, 72, 0) && q1_fade_dark(99 * ms, 72, 72) && !q1_fade_dark(100 * ms, 72, 72));
	CHECK(q1_fade_dark(100 * ms, 72, 0) && q1_fade_dark(3000 * ms, 72, 0) && !q1_fade_dark(4000 * ms, 72, 0)); // no picture of SteamVR's yet
	CHECK(q1_fade_dark(300 * ms, 72, 90) && q1_fade_dark(330 * ms, 80, 90) && !q1_fade_dark(360 * ms, 90, 90) && !q1_fade_dark(360 * ms, 71, 72));
	CHECK(q1_fade_dark(3999 * ms, 72, 104) && !q1_fade_dark(4000 * ms, 72, 104)); // one that does not come

	CHECK(q1_fade_in(0) == 0 && q1_fade_in(Q1_FADE_IN_NS) == 1 && q1_fade_in(10ll * Q1_FADE_IN_NS) == 1);
	float was = 0;
	for (int64_t t = 0; t <= Q1_FADE_IN_NS; t += 11000000) {
		const float now = q1_fade_in(t);
		CHECK(now >= was && now - was < 0.05f);
		was = now;
	}
	printf(fails ? "%d failed\n" : "ok\n", fails);
	return fails != 0;
}
