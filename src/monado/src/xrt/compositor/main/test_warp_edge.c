// Unit test of quest1_warp_edge.h: on a turn, the places of vertices the panel shows unturned stay within the render
// (its edge stretched), and the others keep their place (the panel's corners stay black).
// Build: gcc -std=gnu11 -O2 test_warp_edge.c -o test_warp_edge
#include "quest1_warp_edge.h"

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

	// seen unturned: the turned place is kept inside the render
	CHECK(q1_warp_edge_fill(0.5f, true) == 0.5f);
	CHECK(q1_warp_edge_fill(1.25f, true) == 1.0f);
	CHECK(q1_warp_edge_fill(-0.3f, true) == 0.0f);
	CHECK(q1_warp_edge_fill(-10.0f, true) == 0.0f); // behind the eye
	CHECK(q1_warp_edge_fill(0.0f, true) == 0.0f);
	CHECK(q1_warp_edge_fill(1.0f, true) == 1.0f);

	// not seen unturned: the place as it is (the sampler's black border there)
	CHECK(q1_warp_edge_fill(1.25f, false) == 1.25f);
	CHECK(q1_warp_edge_fill(-10.0f, false) == -10.0f);
	CHECK(q1_warp_edge_fill(0.5f, false) == 0.5f);

	// Steam Link VR's picture: what a turn uncovers beyond it takes its edge, a texel inside, up to a quarter of the view
	const float x = 1.0f / 1024;
	CHECK(q1_warp_picture_fill(0.5f, x, true) == 0.5f);
	CHECK(q1_warp_picture_fill(1.19f, x, true) == 1.0f - x); // 13.5 degrees beyond, at the edge of a 50 degree half view
	CHECK(q1_warp_picture_fill(-0.19f, x, true) == x);
	CHECK(q1_warp_picture_fill(1.0f, x, true) == 1.0f - x); // the edge itself: no step as the head begins to turn
	CHECK(q1_warp_picture_fill(1.0f + x, x, true) == 1.0f - x);
	CHECK(q1_warp_picture_fill(1.3f, x, true) == 1.3f);   // a picture held, the head well away: its end shows
	CHECK(q1_warp_picture_fill(-10.0f, x, true) == -10.0f);
	CHECK(q1_warp_picture_fill(1.19f, x, false) == 1.19f); // beyond the frame: black, as before

	if (fails) {
		fprintf(stderr, "warp edge: %d checks failed\n", fails);
		return 1;
	}
	printf("warp edge: all checks passed\n");
	return 0;
}
