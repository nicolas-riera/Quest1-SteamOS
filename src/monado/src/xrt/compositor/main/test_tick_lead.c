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
	CHECK(lead90 == P90 - Q1_TICK_AFTER_VSYNC_NS && lead90 > 0);
	for (unsigned i = 0; i < Q1_TICK_LEAD_ALONE; i++) {
		q1_tick_lead(&n, true, P90);
	}
	CHECK(q1_tick_lead(&n, true, P90) <= lead90);
	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
