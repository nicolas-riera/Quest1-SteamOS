// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_spect_pace.c: quest1_spect_pace.h. Exits 0 when every check passes. Built and run by tests/test_native.py.
#include <stdio.h>

#include "quest1_spect_pace.h"

//! Pictures in 10 s at hz when every `app`-th vsync brings a new frame, and the most vsyncs between two; `late`: every 7th new frame
//! comes a vsync late
static int
run(uint32_t hz, uint32_t app, bool late, uint32_t *most, int *stale)
{
	struct spect_pace p = {0};
	int n = 0;
	uint32_t since = 0;
	*most = 0, *stale = 0;
	bool owed = false;
	for (uint32_t v = 0, k = 0; v < 10 * hz; v++) {
		bool fresh = owed;
		owed = false;
		if (v % app == 0) {
			if (late && ++k % 7 == 0) {
				owed = true;
			} else {
				fresh = true;
			}
		}
		since++;
		if (spect_due(&p, hz, fresh)) {
			*most = since > *most && n > 0 ? since : *most;
			*stale += !fresh;
			spect_made(&p);
			since = 0;
			n++;
		}
	}
	return n;
}

int
main(void)
{
	int fails = 0;
	static const struct
	{
		uint32_t hz, every;
	} rate[] = {{60, 2}, {72, 2}, {80, 2}, {90, 3}, {104, 3}, {120, 4}, {0, 1}};
	for (unsigned i = 0; i < sizeof(rate) / sizeof(rate[0]); i++) {
		const uint32_t hz = rate[i].hz;
		uint32_t most;
		int stale;
		if (spect_every(hz) != rate[i].every || (hz && (hz / spect_every(hz) < SPECT_FPS || hz / spect_every(hz) > 40))) {
			fprintf(stderr, "%u Hz: every %u\n", hz, spect_every(hz));
			fails++;
		}
		if (hz == 0) {
			continue;
		}
		// every frame in time: evenly apart, none of an old frame
		int n = run(hz, 1, false, &most, &stale);
		if (n < (int)(10 * hz / rate[i].every) - 1 || most != rate[i].every || stale) {
			fprintf(stderr, "%u Hz: %d pictures, %u vsyncs apart at most, %d of old frames\n", hz, n, most, stale);
			fails++;
		}
		// some late: never made on a vsync that brought none
		n = run(hz, 1, true, &most, &stale);
		if (stale || most > rate[i].every + 1 || n < (int)(10 * hz / (rate[i].every + 1))) {
			fprintf(stderr, "%u Hz, late frames: %d pictures, %u vsyncs apart at most, %d of old frames\n", hz, n, most, stale);
			fails++;
		}
		// an app at half the rate, and one that hangs: shown, two vsyncs later at most
		n = run(hz, 2, false, &most, &stale);
		if (stale || most > rate[i].every + 1) {
			fprintf(stderr, "%u Hz, an app at half: %u vsyncs apart, %d of old frames\n", hz, most, stale);
			fails++;
		}
		n = run(hz, 100000, false, &most, &stale);
		if (most != rate[i].every + SPECT_YIELD || n < 10 * 14) {
			fprintf(stderr, "%u Hz, no new frame: %d pictures, %u vsyncs apart\n", hz, n, most);
			fails++;
		}
	}
	printf("spectator's pace: %s\n", fails ? "FAILED" : "ok");
	return fails != 0;
}
