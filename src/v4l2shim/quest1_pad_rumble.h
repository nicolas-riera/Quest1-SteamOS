// quest1_pad_rumble.h: a gamepad's vibration on two controllers, for Steam's 2D stream client (quest1_streamovr.c).
//
// A gamepad has a strong motor for low frequencies on its left and a weak one for high frequencies on its right, in one body: both
// hands feel either. The client gives the first to the left controller and the second to the right one. A game that uses the strong
// one alone (BALL x PIT) then shook the left hand only (user, 2026-12-26, #197). So each controller gets the stronger of the two.
#pragma once

#include <stdint.h>

struct q1_rumble {
	uint64_t until_ns;
	float duration_s, frequency, amplitude;
};

//! What both controllers do now, from what each motor (0 left, 1 right) was last asked to; `side` was asked just now.
static inline struct q1_rumble q1_rumble_both(struct q1_rumble motor[2], int side, struct q1_rumble asked, uint64_t now_ns)
{
	asked.until_ns = now_ns + (asked.duration_s > 0 ? (uint64_t)(asked.duration_s * 1e9) : 0);
	motor[side] = asked;
	const struct q1_rumble *o = &motor[!side];
	if (o->amplitude <= asked.amplitude || o->until_ns <= now_ns)
		return asked;
	struct q1_rumble r = *o; // the other motor's, for the time it has left
	r.duration_s = (float)((double)(o->until_ns - now_ns) / 1e9);
	return r;
}
