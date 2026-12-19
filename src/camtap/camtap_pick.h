// SPDX-License-Identifier: MIT
// Which ring of camtap.c a frame set goes to (docs/wmr-controllers.md, "Optical tracking"): the HEADSET frames to the
// passthrough's ring, the CONTROLLER frames (the short LED exposure) to the controllers' ring, each only while a
// consumer wants it. HEADSET first: a frame set holding both types fed the passthrough before the second ring existed.
#pragma once
#include <stdint.h>

#include "../steamvr-quest1/quest1_camera_ring.h"

// types: the frame set's frame types (Q1CAM_FRAME_*). Returns the index of the first matching frame through *frame,
// and 0 (HEADSET ring), 1 (CONTROLLER ring) or -1 (nothing to copy).
static inline int q1cam_pick_ring(const uint32_t *types, unsigned n, int want_headset, int want_controller,
				  unsigned *frame)
{
	static const uint32_t kType[2] = {Q1CAM_FRAME_HEADSET, Q1CAM_FRAME_CONTROLLER};
	const int want[2] = {want_headset, want_controller};
	for (int r = 0; r < 2; r++) {
		if (!want[r])
			continue;
		for (unsigned i = 0; i < n; i++)
			if (types[i] == kType[r]) {
				*frame = i;
				return r;
			}
	}
	return -1;
}

// What the consumers of a ring want: Q1CAM_WANT_IMAGES (its .want file), the capture times alone (.times), or nothing.
// Ages in seconds of the two files' last touch, < 0 for a missing one.
enum { Q1CAM_WANT_NOTHING = 0, Q1CAM_WANT_IMAGES = 1, Q1CAM_WANT_TIMES = 2 };
static inline int q1cam_want(long want_age_s, long times_age_s)
{
	if (want_age_s >= 0 && want_age_s <= 3)
		return Q1CAM_WANT_IMAGES;
	return times_age_s >= 0 && times_age_s <= 3 ? Q1CAM_WANT_TIMES : Q1CAM_WANT_NOTHING;
}
