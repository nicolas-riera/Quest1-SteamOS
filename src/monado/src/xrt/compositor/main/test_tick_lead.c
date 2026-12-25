// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// Unit test of quest1_tick_lead.h. Build: gcc -std=gnu11 -O2 test_tick_lead.c -o test_tick_lead
#include "quest1_tick_lead.h"

#include <stdio.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fails++; \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
		} \
	} while (0)

#define P72 13888888
#define P90 11111111
#define P104 9639692
#define P60 16666666

int
main(void)
{
	uint32_t n = 0;
	for (int i = 0; i < 1000; i++) {
		CHECK(q1_tick_lead(&n, false, P72) == Q1D_TICK_LEAD_NS);
	}
	for (int round = 0; round < 3; round++) {
		// a second of the picture alone before it is shorter, and as long as it is alone
		for (unsigned i = 1; i <= 5000; i++) {
			CHECK(q1_tick_lead(&n, true, P72) == (i < Q1_TICK_LEAD_ALONE ? Q1D_TICK_LEAD_NS : Q1_TICK_LEAD_STREAM_NS));
		}
		// anything over it: at once
		CHECK(q1_tick_lead(&n, false, P72) == Q1D_TICK_LEAD_NS);
	}
	// an overlay in one frame of ten: never shorter
	for (int i = 0; i < 10000; i++) {
		CHECK(q1_tick_lead(&n, i % 10 != 0, P72) == Q1D_TICK_LEAD_NS);
	}
	// leaves the warp and a commit the time they need (~5 ms, then 3.5 ms before the vsync)
	CHECK(Q1_TICK_LEAD_STREAM_NS >= 8500000 && Q1_TICK_LEAD_STREAM_NS < Q1D_TICK_LEAD_NS);
	// at 90 Hz the tick stays after the vsync before, and the picture alone still waits longer than the rest, if by less
	n = 0;
	const int64_t lead90 = q1_tick_lead(&n, false, P90);
	CHECK(lead90 == P90 - Q1_TICK_AFTER_VSYNC_BUSY_NS && lead90 > 0);
	for (unsigned i = 0; i < Q1_TICK_LEAD_ALONE; i++) {
		q1_tick_lead(&n, true, P90);
	}
	CHECK(q1_tick_lead(&n, true, P90) <= lead90);
	// at 104 it gives the warp 5.8 ms until the commit with something over the picture, and a game alone the pose it had
	CHECK(q1_tick_lead(&n, true, P104) == P104 - Q1_TICK_AFTER_VSYNC_NS);
	CHECK(q1_tick_lead(&n, false, P104) == P104 - Q1_TICK_AFTER_VSYNC_BUSY_NS);
	// at 60 a period is longer than either: both are what they are at 72, and the pose no older before the commit
	n = 0;
	CHECK(q1_tick_lead(&n, false, P60) == Q1D_TICK_LEAD_NS);
	for (unsigned i = 0; i < Q1_TICK_LEAD_ALONE; i++) {
		q1_tick_lead(&n, true, P60);
	}
	CHECK(q1_tick_lead(&n, true, P60) == Q1_TICK_LEAD_STREAM_NS);
	// ticks that come early: after a commit close to its vsync, until two seconds went by without one
	const int64_t s = 1000000000, busy = P104 - Q1_TICK_AFTER_VSYNC_BUSY_NS;
	int64_t until = 0, now = 5 * s;
	CHECK(!q1_tick_early(&until, 0, busy, P104, now));
	CHECK(!q1_tick_early(&until, 7100000, busy, P104, now)); // the room view and a stream, at rest
	CHECK(q1_tick_early(&until, 9100000, busy, P104, now));
	CHECK(q1_tick_early(&until, 7100000, busy, P104, now + s));
	CHECK(q1_tick_early(&until, 8800000, busy, P104, now + s)); // (one more close one)
	CHECK(q1_tick_early(&until, 7100000, busy, P104, now + 5 * s / 2));
	CHECK(!q1_tick_early(&until, 7100000, busy, P104, now + 3 * s));
	// a game alone, whose tick comes later on purpose, and 72 Hz, which has the time: never
	CHECK(!q1_tick_early(&until, 9600000, P104 - Q1_TICK_AFTER_VSYNC_NS, P104, now));
	CHECK(!q1_tick_early(&until, 13500000, Q1D_TICK_LEAD_NS, P72, now));
	CHECK(q1_tick_early(&until, 10500000, P90 - Q1_TICK_AFTER_VSYNC_BUSY_NS, P90, now));
	CHECK(!q1_tick_early(&until, 0, Q1D_TICK_LEAD_NS, P72, now) && until == 0);
	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
