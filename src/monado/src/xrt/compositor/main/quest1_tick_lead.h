// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief How long before a vsync Monado takes the newest frame, warps it and commits it (comp_window_mdp.c).
 *
 * 12.5 ms (Q1D_TICK_LEAD_NS) is what it takes with Steam's interface at work: its GPU batches, preempted only at their end, held
 * the warp back by up to 8.7 ms (2026-11-09), and a commit in the last ~3.5 ms before the vsync waits for the next one. While a
 * game streams with nothing over it, the GPU has the layer's copy of the picture and the warp to do, one after the other
 * (quest1_vblank_phase.h): with the stream simulator no commit was late down to 7 ms, 188 in 8 s at 6 (2026-12-22). 9.5 then, and
 * the picture and the head's pose are 3 ms fresher. Anything else in the frame, the dashboard, a controller's model, a
 * notification, and it is 12.5 again at the next vsync; back to 9.5 after a second without.
 *
 * At 90 Hz a period (11.1 ms) is shorter than that: the tick then comes Q1_TICK_AFTER_VSYNC_NS after the vsync before, about
 * where 12.5 ms put it at 72, and the warp has what is left (docs/direct-scanout.md, "90 Hz"). At 104 Hz (9.6 ms) that left 4.9 ms until
 * the commit, too little with Steam at work over a stream: with something over the picture it comes Q1_TICK_AFTER_VSYNC_BUSY_NS after it
 * (2026-12-24, docs/performance.md); a game alone keeps the pose that is fresher.
 *
 * And with the GPU full there (the room view, a stream and SteamVR's settings scrolled), warps that take 7 ms from the tick to their commit
 * at rest now and then take 9 to 10: a CPU busy when the mesh is made, a batch that lets go of the GPU late. Each such commit misses its
 * vsync, the one after it waits for that one in the kernel, and the tick after that has nothing to do (`commit_late`): 5 to 10 pictures a
 * second gone. So after a commit that came close to its vsync the ticks come Q1_TICK_EARLY_NS before the vsync before, for as long as that goes
 * on: the time of a warp is then a period and that, and what is late by less no longer shows. The head's pose is that much older, which
 * is why it is not so all the time (2026-12-25, docs/performance.md).
 *
 * No Monado in here: test_tick_lead.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include "quest1_direct_proto.h"

#include <stdbool.h>
#include <stdint.h>

#define Q1_TICK_LEAD_STREAM_NS 9500000
#define Q1_TICK_LEAD_ALONE 72u
#define Q1_TICK_AFTER_VSYNC_NS 1200000
#define Q1_TICK_AFTER_VSYNC_BUSY_NS 300000
//! With the GPU full: the tick comes this long before the vsync that is a period before the one its commit is for
#define Q1_TICK_EARLY_NS 1000000
//! From a tick to its commit this much less than a period is close, and for how long after one the ticks come early
#define Q1_TICK_CLOSE_NS 1300000
#define Q1_TICK_EARLY_HOLD_NS 2000000000ll

//! At each vsync; `alone`: the frame shown last is a stream's picture and nothing else. `n` counts them. `period`: a vsync's.
static inline int64_t
q1_tick_lead(uint32_t *n, bool alone, int64_t period)
{
	*n = alone ? (*n < Q1_TICK_LEAD_ALONE ? *n + 1 : *n) : 0;
	const bool long_alone = *n >= Q1_TICK_LEAD_ALONE;
	const int64_t lead = long_alone ? Q1_TICK_LEAD_STREAM_NS : Q1D_TICK_LEAD_NS;
	const int64_t most = period - (long_alone ? Q1_TICK_AFTER_VSYNC_NS : Q1_TICK_AFTER_VSYNC_BUSY_NS);
	return lead < most ? lead : most;
}

//! At each vsync: whether the ticks come early from here on. `took`: from the last tick to its commit's end, less what the commit waited in
//! the kernel (0: none); `lead`: q1_tick_lead's; `until`: until when they do. Only where the ticks come right after the vsync already.
static inline bool
q1_tick_early(int64_t *until, int64_t took, int64_t lead, int64_t period, int64_t now)
{
	if (lead < period - Q1_TICK_AFTER_VSYNC_BUSY_NS) {
		*until = 0;
		return false;
	}
	if (took > period - Q1_TICK_CLOSE_NS) {
		*until = now + Q1_TICK_EARLY_HOLD_NS;
	}
	return now < *until;
}
