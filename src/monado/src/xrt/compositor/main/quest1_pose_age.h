// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief How far from the time their pose was predicted for the frames reach the panels, told to driver_quest1 at once
 * when it changes by much (comp_window_mdp_tick.c).
 *
 * driver_quest1 predicts the head's pose that far ahead, and corrects itself by half of what Monado measured every 2 s.
 * When the frames slip by a whole refresh period, as one late frame does about 13 s after each wake from a sleep, and slip
 * back once the queue is skipped (quest1_frame_queue.h), the poses were 13 ms off, then 7, then 4: about 8 s, twice
 * (2026-12-22, 5 wakes of 5). The warp turns the picture right all the same; what the head's movement shifts, and the
 * controllers, were drawn for the wrong moment.
 *
 * So the average of Q1_AGE_FRAMES frames is reported as soon as it is over Q1_AGE_BIG_MS. The frames already on their way
 * then, and those made before the driver has read it, still have the old prediction: Q1_AGE_IN_FLIGHT frames are left out
 * of what follows, the 2 s average included.
 *
 * No Monado in here: test_pose_age.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define Q1_AGE_FRAMES 12u
//! Within it are the frames' usual scatter (+-4 ms, much less averaged) and what the slow correction does well
#define Q1_AGE_BIG_MS 5.0
//! A frame further off than this is an odd one (the first ones after a wake: 50 to 300 ms), not a slip
#define Q1_AGE_ODD_MS 30.0
//! ~5 frames from the pose to the panels, up to 100 ms until the file is written, up to 128 until it is read
#define Q1_AGE_IN_FLIGHT 24u

struct q1_pose_age
{
	double sum, slow_sum;
	uint32_t n, slow_n;
	uint32_t skip; //!< frames still to leave out
};

//! A new frame reached the panels `ms` after its pose's time. Returns true with *report set when it must be told now
static inline bool
q1_pose_age_add(struct q1_pose_age *a, double ms, double *report)
{
	if (a->skip > 0) {
		a->skip--;
		return false;
	}
	a->slow_sum += ms;
	a->slow_n++;
	if (ms > Q1_AGE_ODD_MS || ms < -Q1_AGE_ODD_MS) {
		return false;
	}
	a->sum += ms;
	if (++a->n < Q1_AGE_FRAMES) {
		return false;
	}
	const double avg = a->sum / a->n;
	a->sum = 0;
	a->n = 0;
	if (avg < Q1_AGE_BIG_MS && avg > -Q1_AGE_BIG_MS) {
		return false;
	}
	*report = avg;
	*a = (struct q1_pose_age){.skip = Q1_AGE_IN_FLIGHT};
	return true;
}

//! Every 2 s: the average of the frames since the last report. False when there were none
static inline bool
q1_pose_age_slow(struct q1_pose_age *a, double *report)
{
	const bool some = a->slow_n > 0;
	if (some) {
		*report = a->slow_sum / a->slow_n;
	}
	a->slow_sum = 0;
	a->slow_n = 0;
	return some;
}
