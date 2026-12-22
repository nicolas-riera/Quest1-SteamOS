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

int
main(void)
{
	uint32_t n = 0;
	for (int i = 0; i < 1000; i++) {
		CHECK(q1_tick_lead(&n, false) == Q1D_TICK_LEAD_NS);
	}
	for (int round = 0; round < 3; round++) {
		// a second of the picture alone before it is shorter, and as long as it is alone
		for (unsigned i = 1; i <= 5000; i++) {
			CHECK(q1_tick_lead(&n, true) == (i < Q1_TICK_LEAD_ALONE ? Q1D_TICK_LEAD_NS : Q1_TICK_LEAD_STREAM_NS));
		}
		// anything over it: at once
		CHECK(q1_tick_lead(&n, false) == Q1D_TICK_LEAD_NS);
	}
	// an overlay in one frame of ten: never shorter
	for (int i = 0; i < 10000; i++) {
		CHECK(q1_tick_lead(&n, i % 10 != 0) == Q1D_TICK_LEAD_NS);
	}
	// leaves the warp and a commit the time they need (~5 ms, then 3.5 ms before the vsync)
	CHECK(Q1_TICK_LEAD_STREAM_NS >= 8500000 && Q1_TICK_LEAD_STREAM_NS < Q1D_TICK_LEAD_NS);
	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
