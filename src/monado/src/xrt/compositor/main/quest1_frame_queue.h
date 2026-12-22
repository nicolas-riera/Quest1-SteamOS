// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief When the frame waiting behind a newer one is skipped, so that the panels catch up (comp_window_mdp_tick.c).
 *
 * vrcompositor's frames can land two in one of our periods and none in the next, so one frame may wait (`pend`): each is
 * then shown once, a period late, instead of one skipped and one shown twice (2026-11-09). The queue only emptied when
 * vrcompositor missed a vsync. It hardly misses one any more, so a single late frame left every frame after it a period
 * (13.9 ms) late for minutes: 1018 of the 1645 two-second reports of one boot (2026-12-21), with the frames coming 6 to
 * 10 ms after the tick, where nothing needs a queue. The warp hides it from the view itself, not from what moves in it:
 * the controllers, the laser, a stream's picture.
 *
 * So the waiting frame is skipped once the frames have come steadily, far enough from both ticks around them, for a sixth of
 * a second. Each skip costs one frame, and if frames come late again right after, the queue is worth its delay: the next
 * skip then waits twice as long (up to 1.3 s), back to the start after ten seconds without a queue.
 *
 * A frame outside costs Q1_QUEUE_STEADY_OUT of the frames counted, not all of them, and the range ended at 12.5 ms, not
 * 11: vrcompositor's frames came 10 +- 1 ms after the tick, so one in three was "late", 72 in a row never came, and after
 * a sleep every frame stayed a period late for as long as it was watched (2026-12-22, in 2 of 5 wakes).
 * 13.3 since that afternoon: the layer now holds the frames in place, ready 2.5 ms before the tick (quest1_vblank_phase.h).
 * They no longer slide towards it, so one that comes close to it is in time and says nothing of the next. And 12 steady
 * frames before a skip, not 72, 96 at most, not 4608: what is left are single frames lost, ~1 every 10 s in a stream, each
 * of which put every frame of the next second a period late, of the next ten when a few had come together.
 *
 * No Monado in here: test_frame_queue.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

//! A frame that comes this long after a tick is far from it, and from the next one (13.9 ms after)
#define Q1_QUEUE_PHASE_MIN_NS 2000000LL
#define Q1_QUEUE_PHASE_MAX_NS 13300000LL
//! Steady frames a frame outside of that takes back: more than one in 25, and the queue stays
#define Q1_QUEUE_STEADY_OUT 24u
//! Steady frames before a skip, at first and at most
#define Q1_QUEUE_STEADY_MIN 12u
#define Q1_QUEUE_STEADY_MAX (12u * 8u)
//! Ticks without a queue after which the wait is short again
#define Q1_QUEUE_CALM (72u * 10u)

struct q1_frame_queue
{
	uint32_t steady; //!< since a frame waits: frames that came well between two ticks, less what the others took back
	uint32_t need;   //!< how many before the next skip (0: Q1_QUEUE_STEADY_MIN)
	uint32_t calm;   //!< ticks in a row without a frame waiting
};

//! A frame came, `phase_ns` after the last tick
static inline void
q1_frame_queue_came(struct q1_frame_queue *q, int64_t phase_ns)
{
	const bool well = phase_ns >= Q1_QUEUE_PHASE_MIN_NS && phase_ns <= Q1_QUEUE_PHASE_MAX_NS;
	if (well) {
		q->steady++;
	} else {
		q->steady -= q->steady < Q1_QUEUE_STEADY_OUT ? q->steady : Q1_QUEUE_STEADY_OUT;
	}
}

//! A tick; `waiting`: two frames are there. Returns true when the older one is to be skipped
static inline bool
q1_frame_queue_tick(struct q1_frame_queue *q, bool waiting)
{
	if (q->need == 0) {
		q->need = Q1_QUEUE_STEADY_MIN;
	}
	if (!waiting) {
		q->steady = 0; // counted while a frame waits only
		if (q->calm < Q1_QUEUE_CALM && ++q->calm == Q1_QUEUE_CALM) {
			q->need = Q1_QUEUE_STEADY_MIN;
		}
		return false;
	}
	q->calm = 0;
	if (q->steady < q->need) {
		return false;
	}
	q->steady = 0;
	q->need = q->need * 2 > Q1_QUEUE_STEADY_MAX ? Q1_QUEUE_STEADY_MAX : q->need * 2;
	return true;
}
