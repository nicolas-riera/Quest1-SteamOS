// Unit test of quest1_frame_hold.h: which frames wait for their vsync, what the driver is told, and both sides together: a game's 72 frames a
// second in panels at another rate, with bursts of load, are shown at the moment they were made for.
// Build: gcc -std=gnu11 -O2 test_frame_hold.c -o test_frame_hold
#include "quest1_frame_hold.h"
#include "quest1_pose_age.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

//! The same numbers on every system (rand() is not)
static uint32_t seed = 1;
static double
rnd(void)
{
	seed = seed * 1664525u + 1013904223u;
	return (double)(seed >> 8) / (1 << 24);
}

//! Two minutes of it: frames whose moment jumps by over 4 ms against the one before, a minute; the mean way from the pose to the panels (ms).
//! `load`: how often a burst of it begins
static int
run(double hz, bool hold, double load, double *mean)
{
	const int64_t frame = 13923500, period = (int64_t)(1e9 / hz), start = 1000000000ll;
	struct q1_pose_age a = {0};
	struct q1_frame_hold h = {0};
	double ahead = 45, to = 45, told = 0;
	int64_t due = 0, last_at = 0, last_shown = 0, slow = start, last_age = 0;
	int steps = 0, burst = 0, n = 0;
	double way_sum = 0;
	seed = 7;
	for (int i = 0; i < 72 * 120; i++) {
		const int64_t now = start + i * frame + (int64_t)((rnd() - .5) * 6e5);
		if (due && now >= due) {
			to = q1_pose_predict_to(ahead, told);
			due = 0;
		}
		ahead = q1_pose_predict_glide(ahead, to, 13.92);
		const int64_t at = last_at = q1_pose_at_vsync(now, (int64_t)(ahead * 1e6), now - now % period, period, last_at);
		if (burst == 0 && rnd() < load) {
			burst = 1 + (int)(rnd() * 12);
		}
		burst -= burst > 0;
		const int64_t ready = now + 35000000 + (int64_t)((rnd() - .5) * 4e6) + (burst ? (int64_t)(4e6 + rnd() * 12e6) : 0);
		// the first tick after that, unless the frame before went at it; a commit is on the panels a period and a half later
		const int64_t first = (ready / period + 1) * period + period * 3 / 2;
		int64_t shown = first <= last_shown ? last_shown + period : first;
		if (hold && q1_hold_early(&h, shown, at, period)) {
			shown += period;
		}
		last_shown = shown;
		const double age = (double)(shown - at) / 1e6;
		const double way = hold ? q1_hold_shown(&h, i + 1, shown, at, period, first) : age;
		double r;
		bool tell = q1_pose_age_add(&a, now, way, &r);
		if (!tell && now >= slow) {
			slow = now + 2000000000ll;
			tell = q1_pose_age_slow(&a, &r);
		}
		if (tell) {
			told = r;
			due = now + 120000000;
		}
		if (i > 72 * 20) {
			const int64_t step = (shown - at) - last_age;
			steps += step > 4000000 || step < -4000000;
			n++;
			way_sum += (double)(shown - now) / 1e6;
		}
		last_age = shown - at;
	}
	*mean = way_sum / n;
	return steps * 72 * 60 / n;
}

int
main(void)
{
	const int64_t T = 11111111;
	struct q1_frame_hold h = {0};
	// it takes a run of frames on the vsyncs to begin with
	CHECK(!q1_hold_early(&h, 5 * T, 6 * T, T));
	for (uint32_t i = 1; i < Q1_HOLD_RUN; i++) {
		CHECK(q1_hold_shown(&h, i, 5 * T, 5 * T + 90000, T, 0) < 0);
		CHECK(q1_hold_shown(&h, i, 5 * T, 5 * T + 90000, T, 0) < 0); // (shown again: it counts once)
		CHECK(h.run == i);
	}
	CHECK(!q1_hold_early(&h, 5 * T, 6 * T, T));
	CHECK(q1_hold_shown(&h, 40, 5 * T, 5 * T, T, 0) == Q1_HOLD_AHEAD_MS);
	// for the next vsync: it waits, once; on time, late, far ahead: it does not
	CHECK(q1_hold_early(&h, 5 * T, 6 * T, T) && q1_hold_early(&h, 5 * T, 6 * T + 100000, T));
	CHECK(!q1_hold_early(&h, 6 * T, 6 * T, T) && !q1_hold_early(&h, 7 * T, 6 * T, T) && !q1_hold_early(&h, 4 * T, 6 * T, T));
	CHECK(!q1_hold_early(&h, 5 * T, 6 * T - 2000000, T));
	// the driver is told of its way as it would have been, whatever it waited behind
	const double way = q1_hold_shown(&h, 41, 6 * T, 6 * T, T, 5 * T);
	CHECK(way < -8 && way > -8.2);
	CHECK(q1_hold_shown(&h, 42, 7 * T, 7 * T, T, 0) == Q1_HOLD_AHEAD_MS);
	// one frame off the vsyncs, and it is over: SteamVR's own rate
	CHECK(q1_hold_shown(&h, 43, 7 * T, 7 * T - 3000000, T, 0) == 3 && h.run == 0 && !q1_hold_early(&h, 5 * T, 6 * T, T));

	// both sides, at the rates of Samsung's panels: without load, then with a burst of it every second or so
	for (int k = 0; k < 3; k++) {
		const double hz = (double[]){80, 90, 104}[k];
		double way[4];
		const int was = run(hz, false, 0, &way[0]), is = run(hz, true, 0, &way[1]), was_loaded = run(hz, false, .012, &way[2]), loaded = run(hz, true, .012, &way[3]);
		printf("%.0f Hz: %d wrong steps a minute (%.1f ms from the pose to the panels), %d (%.1f) with it; under load %d (%.1f), %d (%.1f)\n", hz, was, way[0], is, way[1], was_loaded, way[2],
		       loaded, way[3]);
		CHECK(way[1] < way[0] + 4 && way[3] < way[2] + 9);
		CHECK(is < 60 && is * 5 <= was + 60);
		CHECK(loaded < was_loaded / 5);
	}
	if (fails == 0) {
		printf("frame hold: ok\n");
	}
	return fails != 0;
}
