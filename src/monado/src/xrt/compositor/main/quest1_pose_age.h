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
 * then, and those made before the driver has read it and is there, still have the old prediction: what comes in that time is
 * left out of what follows, the 2 s average included. It was 24 frames, which at 104 Hz are 231 ms, less than the wait can
 * be: the same slip could be made up for twice.
 *
 * In a loaded game the frames' path itself comes and goes by a period, every second or so (2026-12-25: predictions of 26 to
 * 83 ms). Following it in one step added a step of the head's place to each of the path's own, late by some 0.4 s: with half
 * a second or a second between them, as many again. The prediction glides now, so slowly that a movement is only 7 % faster
 * or slower meanwhile. Waiting to see whether a slip lasts was no better: in the model (test_pose_age.c) the steps stay, fewer, and
 * the poses are wrong for longer.
 *
 * driver_quest1 includes this file too (its side is at the end). No Monado in here: test_pose_age.c checks it on the PC
 * (tests/test_native.py).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define Q1_AGE_FRAMES 12u
//! Within it are the frames' usual scatter (+-4 ms, much less averaged) and what the slow correction does well
#define Q1_AGE_BIG_MS 5.0
//! A frame further off than this is an odd one (the first ones after a wake: 50 to 300 ms), not a slip
#define Q1_AGE_ODD_MS 30.0
//! Up to 90 ms from the pose to the panels, 100 until the file is written, ~140 until it is read
#define Q1_AGE_IN_FLIGHT_MS 340.0
//! How fast the driver's prediction moves: ms per ms
#define Q1_POSE_GLIDE 0.07
//! What the prediction can be
#define Q1_POSE_LEAST_MS 20
#define Q1_POSE_MOST_MS 90

struct q1_pose_age
{
	double sum, slow_sum;
	uint32_t n, slow_n;
	int64_t until; //!< the frames shown before that (ns) are left out
};

//! A new frame reached the panels at `now` (ns), `ms` after its pose's time. Returns true with *report set when it must be
//! told now
static inline bool
q1_pose_age_add(struct q1_pose_age *a, int64_t now, double ms, double *report)
{
	if (now < a->until) {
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
	a->slow_sum = 0;
	a->slow_n = 0;
	a->until = now + (int64_t)((Q1_AGE_IN_FLIGHT_MS + (avg < 0 ? -avg : avg) / Q1_POSE_GLIDE) * 1e6);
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

//! driver_quest1: the prediction to go to (ms) after a report of `ms`. All of it when the frames slipped, else half
static inline double
q1_pose_predict_to(double predict, double ms)
{
	const double to = predict + (ms > Q1_AGE_BIG_MS || ms < -Q1_AGE_BIG_MS ? 1.0 : 0.5) * ms;
	return to < Q1_POSE_LEAST_MS ? Q1_POSE_LEAST_MS : to > Q1_POSE_MOST_MS ? Q1_POSE_MOST_MS : to;
}

//! driver_quest1: the prediction (ms) of the next pose, `elapsed` ms after the one predicted by `at`, on its way to `to`
static inline double
q1_pose_predict_glide(double at, double to, double elapsed)
{
	const double most = elapsed > 0 ? elapsed * Q1_POSE_GLIDE : 0;
	return to > at + most ? at + most : to < at - most ? at - most : to;
}

/*!
 * driver_quest1, while a Quest game has 72 frames a second and the panels another rate (quest1_rate_lock.h): the time to predict the
 * pose of the next frame for, instead of now + `ahead`. These frames are made evenly and shown at the panels' vsyncs, so from one to the
 * next the way to the panels is up to a period longer or shorter: at 104 Hz by more than 4 ms some 4100 times a minute (2026-12-25). So the
 * moment is the panels' own nearest to now + `ahead`: they show a picture half a period after a vsync (MDP_DISPLAY_DELAY_DEFAULT_MS, a period
 * and a half after the one before). At 72 Hz in 72 it is no use: the way is the same for each frame, and a prediction at the edge
 * between two vsyncs goes from one to the other.
 *
 * `vsync`, `period`: the panels' last and theirs (ns), 0: not known, now + `ahead`. `last`: what this gave for the frame before, it never
 * goes back.
 */
static inline int64_t
q1_pose_at_vsync(int64_t now, int64_t ahead, int64_t vsync, int64_t period, int64_t last)
{
	const int64_t want = now + ahead;
	if (vsync <= 0 || period <= 0) {
		return want;
	}
	const int64_t first = vsync + period / 2, off = want - first + period / 2;
	int64_t at = first + (off >= 0 ? off / period : -((period - 1 - off) / period)) * period;
	if (at - now < Q1_POSE_LEAST_MS * 1000000ll) {
		at += period;
	} else if (at - now > Q1_POSE_MOST_MS * 1000000ll) {
		at -= period;
	}
	return at > last ? at : last;
}
