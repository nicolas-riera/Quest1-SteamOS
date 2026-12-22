/* SPDX-License-Identifier: MIT */
/*
 * The first head poses of a tracking that just started, held back until the engine has found the room (issue #55).
 *
 * Meta's engine starts again at each wake from sleep (docs/sleep.md). Its first poses, ~2 s before it recognises the
 * saved map, are in a frame of their own: whatever way the headset faced as it started. Then it relocalizes and the
 * whole view turns at once (83 degrees and 0.35 m between two samples, 2026-12-22, headset still on a table), after 2 s
 * of a world that is not where it was. Meta's system hides this behind its loading screen; here the user saw "the
 * floor's direction adjusting". So the head is given as not valid until the room is known: Monado shows its dark blue
 * ("tracking lost") that much longer.
 *
 * Never for long: a room that is not recognised (dark, or another one) gives a view all the same.
 */
#pragma once

#include <stdint.h>

#define SETTLE_MAX_NS 3000000000LL /* relocalized 1.9-2.0 s after the first pose (3 wakes, 2026-12-22) */

struct settle {
	int64_t first_ns; /* the first pose of this run */
	int done;
};

/* Whether the head's pose may be given. valid: the engine has one; known: the room is located in it; has_room: there
 * is a saved room to look for. */
static inline int settle_ready(struct settle *s, int valid, int known, int has_room, int64_t now_ns)
{
	if (s->done || !valid)
		return s->done;
	if (!s->first_ns)
		s->first_ns = now_ns;
	s->done = known || !has_room || now_ns - s->first_ns >= SETTLE_MAX_NS;
	return s->done;
}
