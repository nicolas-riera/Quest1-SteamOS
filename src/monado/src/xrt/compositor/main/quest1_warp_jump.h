// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The warp's turn when the tracking jumped between a frame's render and its display (comp_window_mdp_tick.c).
 *
 * The warp turns each frame from the head pose vrcompositor rendered it for to the pose it is shown at. That turn is
 * head motion over tens of milliseconds: a few degrees, 13.5 at most on fast turns (2026-12-18, worn, issue #112). A turn
 * of more than 45 degrees is not head motion: the frame's pose is from another LOCAL, or the tracking jumped. Seen worn:
 * 112 and 142 degrees while Meta's tracking had lost the position (2026-11-07), and 66 to 115 degrees for 4 s when the
 * headset was put on after an hour off the head (2026-12-18). Meta's tracking had restarted on the wake and relocalized
 * in the room map then (a yaw jump), and the frames vrcompositor had rendered before it were turned by that jump: "the
 * SteamVR view was to the left, and in front it was very stretched" (user; the stretch is the edge fill of
 * quest1_warp_edge.h).
 *
 * Such a frame is shown as it was rendered. Before lens mode that was a raw commit; in lens mode the warp also does the
 * lens distortion, so it is warped by the identity instead. The frames rendered after the jump are turned as usual.
 *
 * No Vulkan in here: test_warp_jump.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include <stdbool.h>
#include <string.h>

//! Larger render-to-display rotations (degrees) are not head motion
#define Q1_WARP_MAX_DEG 45.0f

//! Whether a frame's render-to-display rotation (degrees) is a jump of the tracking rather than head motion
static inline bool
q1_warp_jumped(float angle_deg)
{
	return angle_deg > Q1_WARP_MAX_DEG;
}

//! The rotation the warp turns a frame by (a quaternion x, y, z, w): its render-to-display rotation `delta`, or the
//! identity (the frame as rendered) when that is a jump
static inline void
q1_warp_turn(const float delta[4], float angle_deg, float out[4])
{
	if (q1_warp_jumped(angle_deg)) {
		out[0] = out[1] = out[2] = 0.0f;
		out[3] = 1.0f;
		return;
	}
	memmove(out, delta, 4 * sizeof(float));
}
