// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief When the spectator's picture is made (comp_window_mdp_spect.c). No Monado in here: test_spect_pace.c.
 *
 * In whole vsyncs, so that the pictures are evenly apart: 30 a second or the next above that the rate divides into (36 at 72 Hz, 40 at
 * 80, 30 at 90, 34.7 at 104). By the clock, 25 ms was two vsyncs at 80 Hz or three, as the thread woke. And after a vsync that brought a
 * new frame of vrcompositor's: one that brought none means that it is late, and what the picture takes of the GPU would make the next one
 * late too. Two vsyncs at most are waited for that: an app at a third of the rate is shown all the same.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SPECT_FPS 30
#define SPECT_YIELD 2

struct spect_pace
{
	uint32_t since; //!< vsyncs since the last picture
};

//! One picture every this many vsyncs. hz: the rate by its name (72, 80, 90, 104)
static inline uint32_t
spect_every(uint32_t hz)
{
	return hz >= 2 * SPECT_FPS ? hz / SPECT_FPS : 1;
}

//! At each vsync: whether a picture is due. It stays due until spect_made.
static inline bool
spect_due(struct spect_pace *p, uint32_t hz, bool fresh)
{
	const uint32_t every = spect_every(hz);
	p->since += p->since < 1000;
	return p->since >= every + (fresh ? 0 : SPECT_YIELD);
}

static inline void
spect_made(struct spect_pace *p)
{
	p->since = 0;
}
