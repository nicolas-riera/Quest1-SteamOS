// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief When the frame waiting behind a newer one is skipped, so that the panels catch up (comp_window_mdp_tick.c).
 *
 * vrcompositor's frames can land two in one of our periods and none in the next, so one frame may wait (`pend`): each is
 * then shown once, a period late, instead of one skipped and one shown twice (2026-11-09). But the queue only empties when
 * vrcompositor misses a vsync, which it hardly does: a single late frame left every frame after it a period (13.9 ms) late
 * for minutes (2026-12-21). The warp hides it from the view itself, not from what moves in it: the controllers, the laser, a
 * stream's picture.
 *
 * A skip after 12 steady frames, then after 96 when the queue came back, was not enough: worn, in a streamed game, 2 to 5
 * frames of 144 came late (a heavier GPU frame makes vrcompositor miss its start), and 40 to 138 of 144 were shown a period
 * late (2026-12-22). A model of it gives the same: with one late frame in 280, a third of all frames were late, with one
 * in 29, 97 %.
 *
 * So the waiting frame is skipped at once, as long as late frames are rare: over the last seconds, less than one tick in 17 came
 * without a new frame. In the model, at one late frame in 29: 4 % shown late. It costs a skipped frame
 * for each late one (5 irregular steps a second there, against 0.1: the reason to have few late frames in the first place).
 * With more of them than that, the frames straddle the tick and the queue is what makes the motion regular: it stays, until less than
 * one tick in 50 comes without a frame.
 *
 * It was one limit for both, one in ten (2026-12-24): at 104 Hz with Steam's pages at work, whose batches hold vrcompositor's up by 2.5
 * to 3.7 ms, 5 to 15 % of the frames come late. The rule changed its mind several times a second, each time a step in the motion and
 * another prediction of the poses. In the model, at one late frame in ten: 164 changes a minute and 14 irregular steps a second then, under
 * one a minute and 0.1 now.
 *
 * No Monado in here: test_frame_queue.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

//! The share of late ticks is a mean over about 2^8 = 256 ticks, 2.5 s at 104 Hz, 3.6 s at 72; in 1/65536
#define Q1_QUEUE_RATE_SHIFT 8
#define Q1_QUEUE_RATE_ONE 65536
//! Late frames beyond this are no accident: the queue stays, until there are fewer than the second
#define Q1_QUEUE_RATE_MAX (Q1_QUEUE_RATE_ONE * 6 / 100)
#define Q1_QUEUE_RATE_BACK (Q1_QUEUE_RATE_ONE * 2 / 100)

struct q1_frame_queue
{
	bool came;    //!< a frame came since the last tick
	bool stays;   //!< late frames are the rule now: the queue is kept
	int32_t rate; //!< the share of ticks that no new frame came before
};

//! A frame came
static inline void
q1_frame_queue_came(struct q1_frame_queue *q)
{
	q->came = true;
}

//! A tick; `waiting`: two frames are there. Returns true when the older one is to be skipped
static inline bool
q1_frame_queue_tick(struct q1_frame_queue *q, bool waiting)
{
	q->rate += ((q->came ? 0 : Q1_QUEUE_RATE_ONE) - q->rate) / (1 << Q1_QUEUE_RATE_SHIFT);
	q->came = false;
	q->stays = q->rate > (q->stays ? Q1_QUEUE_RATE_BACK : Q1_QUEUE_RATE_MAX);
	return waiting && !q->stays;
}
