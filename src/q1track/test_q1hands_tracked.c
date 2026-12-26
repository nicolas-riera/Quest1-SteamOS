// q1hands_tracked.h, with samples of the worn session of 2026-12-26 (q1handsd's "raw" lines).
#include "q1hands_tracked.h"

#include <stdio.h>

static int fails;
#define CHECK(c) ((c) ? (void)0 : (void)(fails++, printf("line %d: %s\n", __LINE__, #c)))

int main(void)
{
	const float seen[5] = {0.92f, 0.89f, 0.89f, 0.92f, 0.90f}, half[5] = {-0.0f, -0.0f, -0.0f, 0.53f, 0.53f};
	const float zero[5] = {-0.0f, -0.0f, -0.0f, -0.0f, -0.0f}, none[5] = {-1, -1, -1, -1, -1}, blank[5] = {0};
	const float rot[4] = {0.611f, 0.155f, -0.771f, 0.090f}, away[4] = {0.995f, -0.019f, -0.003f, 0.100f}, no[4] = {0};
	CHECK(q1hands_tracked(1, seen, rot) && q1hands_tracked(1, half, rot));
	CHECK(q1hands_tracked(1, zero, rot)); // just found again: at its place, its fingers not sure yet
	CHECK(!q1hands_tracked(4, zero, away)); // lost, behind the head
	CHECK(!q1hands_tracked(4, none, away) && !q1hands_tracked(1, none, away));
	CHECK(!q1hands_tracked(2, blank, no) && !q1hands_tracked(0, blank, no)); // no hand tracking
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
