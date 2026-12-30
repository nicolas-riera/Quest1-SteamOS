// Unit test of quest1_warp_edge.h: on a turn, the places of vertices the panel shows unturned stay within the render
// (its edge stretched), and the others keep their place (the panel's corners stay black).
// Build: gcc -std=gnu11 -O2 test_warp_edge.c -o test_warp_edge
#include "quest1_warp_edge.h"

#include <math.h>
#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

int
main(void)
{
	// a render of 52 degrees out, 42 in, 47 up, 53 down (tangents)
	const float tl = -1.28f, tr = 0.90f, td = -1.33f, tu = 1.07f;

	// a direction inside the field, a corner beyond it, an edge
	CHECK(q1_warp_edge_seen(0.0f, 0.0f, tl, tr, td, tu));
	CHECK(q1_warp_edge_seen(tl, tu, tl, tr, td, tu));
	CHECK(!q1_warp_edge_seen(1.2f, 1.3f, tl, tr, td, tu));
	CHECK(!q1_warp_edge_seen(0.0f, -1.5f, tl, tr, td, tu));

	// seen unturned: the turned place is kept inside the render, at the middle of its last pixel (at its very edge a tap is half black)
	const float half = 0.5f / 1216;
	CHECK(q1_warp_edge_fill(0.5f, true, half) == 0.5f);
	CHECK(q1_warp_edge_fill(1.25f, true, half) == 1.0f - half);
	CHECK(q1_warp_edge_fill(-0.3f, true, half) == half);
	CHECK(q1_warp_edge_fill(-10.0f, true, half) == half); // behind the eye
	CHECK(q1_warp_edge_fill(0.0f, true, half) == half);
	CHECK(q1_warp_edge_fill(1.0f, true, half) == 1.0f - half);

	// not seen unturned: the place as it is (the sampler's black border there)
	CHECK(q1_warp_edge_fill(1.25f, false, half) == 1.25f);
	CHECK(q1_warp_edge_fill(1.0f, false, half) == 1.0f);
	CHECK(q1_warp_edge_fill(-10.0f, false, half) == -10.0f);
	CHECK(q1_warp_edge_fill(0.5f, false, half) == 0.5f);

	// Steam Link VR's picture: what a turn uncovers beyond it takes its edge, a texel inside, up to 0.4 of the view
	const float x = 1.0f / 1024;
	const float all = q1_warp_picture_reach(0.39f); // 13 degrees beyond an eye's outer side
	CHECK(all > 100 && q1_warp_picture_reach(0) > 100);
	CHECK(q1_warp_picture_fill(0.5f, x, all) == 0.5f);
	CHECK(q1_warp_picture_fill(1.19f, x, all) == 1.0f - x);
	CHECK(q1_warp_picture_fill(-0.19f, x, all) == x);
	CHECK(q1_warp_picture_fill(1.0f, x, all) == 1.0f - x); // the edge itself: no step as the head begins to turn
	// a picture held, the head further and further away: the fill draws back, without a step, and is gone when the picture is
	CHECK(fabsf(q1_warp_picture_reach(0.4001f) - 0.4f) < 1e-3f && fabsf(q1_warp_picture_reach(0.7f) - 0.2f) < 1e-3f);
	CHECK(q1_warp_picture_reach(1.0f) == 0 && q1_warp_picture_reach(10.0f) == 0);
	CHECK(q1_warp_picture_fill(1.19f, x, 0.2f) == 1.0f - x && q1_warp_picture_fill(-0.19f, x, 0.2f) == x);
	CHECK(fabsf(q1_warp_picture_fill(1.5f, x, 0.2f) - 1.3f) < 1e-5f && fabsf(q1_warp_picture_fill(-0.5f, x, 0.2f) + 0.3f) < 1e-5f);
	CHECK(q1_warp_picture_fill(1.5f, x, 0) == 1.5f && q1_warp_picture_fill(-0.5f, x, 0) == -0.5f);
	float was = 0, black = 0; // how much of a view is black at its side, the place at the very edge as far beyond as `far`
	for (float far = 0; far < 2; far += 0.001f) {
		const float reach = q1_warp_picture_reach(far);
		const float now = reach < far ? far - reach : 0;
		black = now - was > black ? now - was : black;
		CHECK(now >= was); // (it only grows with the way)
		was = now;
	}
	CHECK(black < 0.002f);

	if (fails) {
		fprintf(stderr, "warp edge: %d checks failed\n", fails);
		return 1;
	}
	printf("warp edge: all checks passed\n");
	return 0;
}
