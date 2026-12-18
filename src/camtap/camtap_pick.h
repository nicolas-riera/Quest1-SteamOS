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
