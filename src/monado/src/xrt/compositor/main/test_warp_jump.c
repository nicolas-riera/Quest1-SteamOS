// Unit test of quest1_warp_jump.h: head motion between a frame's render and its display is turned by the warp, a jump of
// the tracking (over 45 degrees) is shown as the frame was rendered.
// Build: gcc -std=gnu11 -O2 test_warp_jump.c -o test_warp_jump
#include "quest1_warp_jump.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

//! A yaw of `deg` degrees (about y) as a quaternion, near enough for these checks: sin and cos of half the angle from
//! their first terms (no libm)
static void
yaw(float deg, float q[4])
{
	float h = deg * 3.14159265f / 360.0f;
	q[0] = 0.0f;
	q[1] = h - h * h * h / 6.0f;
	q[2] = 0.0f;
	q[3] = 1.0f - h * h / 2.0f;
}

static bool
is_identity(const float q[4])
{
	return q[0] == 0.0f && q[1] == 0.0f && q[2] == 0.0f && q[3] == 1.0f;
}

static bool
same(const float a[4], const float b[4])
{
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

int
main(void)
{
	float d[4], out[4];

	// head motion: calm use (under 1.6 degrees), fast turns (up to 13.5), the limit itself: turned
	const float turns[] = {0.0f, 0.5f, 1.6f, 13.5f, 45.0f};
	for (unsigned i = 0; i < sizeof(turns) / sizeof(turns[0]); i++) {
		CHECK(!q1_warp_jumped(turns[i]));
		yaw(turns[i], d);
		q1_warp_turn(d, turns[i], out);
		CHECK(same(out, d));
	}

	// jumps of the tracking seen worn: the wake relocalization (66 to 115 degrees, 2026-12-18), the position lost
	// (112 and 142, 2026-11-07): shown as rendered
	const float jumps[] = {45.1f, 66.0f, 105.0f, 114.8f, 142.0f, 180.0f};
	for (unsigned i = 0; i < sizeof(jumps) / sizeof(jumps[0]); i++) {
		CHECK(q1_warp_jumped(jumps[i]));
		yaw(jumps[i], d);
		q1_warp_turn(d, jumps[i], out);
		CHECK(is_identity(out));
	}

	// in place (the tick passes the same array)
	yaw(105.0f, d);
	q1_warp_turn(d, 105.0f, d);
	CHECK(is_identity(d));
	yaw(10.0f, d);
	float keep[4] = {d[0], d[1], d[2], d[3]};
	q1_warp_turn(d, 10.0f, d);
	CHECK(same(d, keep));

	if (fails) {
		fprintf(stderr, "warp jump: %d checks failed\n", fails);
		return 1;
	}
	printf("warp jump: all checks passed\n");
	return 0;
}
