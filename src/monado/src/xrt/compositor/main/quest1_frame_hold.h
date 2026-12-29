// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief A frame made for a later vsync than the coming one waits for its own (comp_window_mdp_tick.c).
 *
 * While a Quest game has 72 frames a second in panels at 80, 90 or 104 Hz, driver_quest1 predicts each frame's pose for a vsync of the panels
 * (q1_pose_at_vsync, quest1_pose_age.h). Which vsync a frame then came in time for was up to the load: in a game that loads its next level, one
 * frame in ten was shown a period before the moment it was made for, and as many a period after (2026-12-29: up to 146 early and 91 late ones
 * in 10 s at 90 Hz). The warp turns such a frame right, but it knows no distances: what is near, the hands and the controllers jumped by the way
 * the head and the hands make in 11 ms, there and back. Worn: "the view trembles, above all while it loads".
 *
 * A late frame can only be shown at once. An early one can wait for its vsync: the frame before it is turned to the new pose once more
 * meanwhile. And the driver is told of a frame's way as if it were Q1_HOLD_AHEAD_MS longer, more under load, so that it predicts that much further: the
 * frames come early rather than late, and wait. In a model of both sides at 90 Hz (test_frame_hold.c): 748 wrong steps a minute without load before,
 * none now, 3 ms more from the pose to the panels; with a burst of load every second 1186 and 102, for 8 ms.
 *
 * Only frames whose time lies on the vsyncs: at 72 Hz in 72, and at any rate of SteamVR's own, a pose's time is no vsync's, and nothing changes.
 *
 * No Monado in here: test_frame_hold.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

//! How far from a vsync a pose's time is still that vsync's (measured: 0.1 ms)
#define Q1_HOLD_GRID_NS 250000
//! So many frames in a row on the vsyncs, and the driver aims at them
#define Q1_HOLD_RUN 16u
//! How much longer than it is the driver is told that a frame's way is: at least; more by the first for each late frame, less by the second for
//! each other one, so that about one in a hundred comes late while a load makes the way uneven, and nothing is added without one. At most the third: hands and controllers
//! follow that much later (without that end 73 wrong steps a minute under load in the model at 90 Hz instead of 102, and 3 ms more)
#define Q1_HOLD_AHEAD_MS 3.0
#define Q1_HOLD_AHEAD_LATE_MS 1.0
#define Q1_HOLD_AHEAD_BACK_MS 0.01
#define Q1_HOLD_AHEAD_MORE_MS 5.0

struct q1_frame_hold
{
	uint32_t run;     //!< frames in a row whose time was a vsync's
	uint64_t counted; //!< the last one of them
	double more_ms;   //!< beyond Q1_HOLD_AHEAD_MS
};

//! `ns` is a whole number of periods, 0 too
static inline bool
q1_hold_on_grid(int64_t ns, int64_t period)
{
	int64_t off = ns % period;
	off = off < 0 ? off + period : off;
	return off <= Q1_HOLD_GRID_NS || period - off <= Q1_HOLD_GRID_NS;
}

//! A frame for `time_ns` could be on the panels at `display_ns`. True: it is for the vsync after that one
static inline bool
q1_hold_early(const struct q1_frame_hold *h, int64_t display_ns, int64_t time_ns, int64_t period)
{
	const int64_t early = time_ns - display_ns;
	return h->run >= Q1_HOLD_RUN && early > period / 2 && early < period * 3 / 2 && q1_hold_on_grid(early, period);
}

/*!
 * It is shown at `display_ns`: what the driver is to know of its way (ms), as it corrects its prediction by it. `first_ns`: when it could have
 * been on the panels, by the tick after it came (0: not known). Not the moment that it is shown: a frame that waits behind one that waits
 * looks in time, and the driver would leave every frame a period more than it needs (2026-12-29: 684 of 720 frames came so).
 */
static inline double
q1_hold_shown(struct q1_frame_hold *h, uint64_t frame, int64_t display_ns, int64_t time_ns, int64_t period, int64_t first_ns)
{
	const double age = (double)(display_ns - time_ns) / 1e6;
	if (frame != h->counted) {
		h->counted = frame;
		h->run = !q1_hold_on_grid(display_ns - time_ns, period) ? 0 : h->run < Q1_HOLD_RUN ? h->run + 1 : h->run;
	}
	if (h->run < Q1_HOLD_RUN) {
		return age;
	}
	const double way = first_ns > 0 && first_ns < display_ns ? (double)(first_ns - time_ns) / 1e6 : age;
	h->more_ms += way > (double)period / 2e6 ? Q1_HOLD_AHEAD_LATE_MS : -Q1_HOLD_AHEAD_BACK_MS;
	h->more_ms = h->more_ms < 0 ? 0 : h->more_ms > Q1_HOLD_AHEAD_MORE_MS ? Q1_HOLD_AHEAD_MORE_MS : h->more_ms;
	return way + Q1_HOLD_AHEAD_MS + h->more_ms;
}
