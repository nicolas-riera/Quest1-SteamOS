// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The picture's blacks lifted to a level at which the panels' pixels stay lit (comp_window_mdp_warp_render.c).
 *
 * An OLED pixel that is fully off takes longer to light than one just above it, so dark areas smear when the head moves
 * (issue #61). With "Reduce black smearing" on (SteamVR's "Oculus Quest" page, off by default) the warp's last step lifts
 * the darkest levels: 0 becomes the lift, the levels up to the knee are compressed above it, the others are untouched.
 *
 *     lifted(c) = c + lift * max(0, 1 - c / knee)^2,   knee = Q1_BLACK_KNEE * lift
 *
 * Its slope is 1 at the knee (no visible step there) and 1 - 2 / Q1_BLACK_KNEE at black, so with a knee of 4 lifts dark
 * detail keeps at least half its contrast and no two neighbouring levels of the 8-bit output move apart: no banding.
 *
 * Levels here are the output buffer's, gamma-encoded, 0 to 1. The display engine multiplies them by the brightness
 * (apply_pcc's gain) before the panels: the lift is divided by that gain, so that the panels get the same level at any
 * brightness.
 *
 * The shaders (quest1_warp_spv.h, quest1_compose_spv.h) hold the same function, `lift`. No Vulkan in here:
 * test_black_lift.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include <math.h>
#include <stdbool.h>

/*!
 * The level the panels get for black, of 255, gamma-encoded. A START VALUE, NOT MEASURED ON THESE PANELS (2026-12-23): no
 * public source gives the lowest level at which the Quest 1's pixels stay lit. 13 is the lowest level Meta tells apps to
 * rely on for Quest headsets (developers.meta.com/vr/design/display), which it says of their LCD panels; on the Quest 1's
 * OLEDs (~98 cd/m2 white) it is ~0.14 cd/m2. The Rift's runtime is said to have kept its OLEDs only a notch above zero,
 * so the right level is likely lower: to be brought down, worn, to the lowest one that does not smear.
 */
#define Q1_BLACK_LIFT_CODE 13.0f
//! The knee, in lifts: over it nothing changes. 2 would flatten the levels next to black, more would grey the mid-tones.
#define Q1_BLACK_KNEE 4.0f

//! The lift for the shaders, 0 when off; `brightness_pct` as apply_pcc has it (percent of linear light). At most what keeps
//! the knee within the range, so that white never moves (reached under 3 % of brightness, less than SteamVR's slider sets).
static inline float
q1_black_lift(bool on, float brightness_pct)
{
	if (!on) {
		return 0.0f;
	}
	const float pct = brightness_pct < 1.0f || brightness_pct > 100.0f ? 100.0f : brightness_pct; // (-1: not set yet)
	const float lift = Q1_BLACK_LIFT_CODE / 255.0f / powf(pct / 100.0f, 1.0f / 2.2f);
	return lift < 1.0f / Q1_BLACK_KNEE ? lift : 1.0f / Q1_BLACK_KNEE;
}

//! What the shaders take next to the lift: 1 / the knee.
static inline float
q1_black_lift_inv_knee(float lift)
{
	return lift > 0.0f ? 1.0f / (Q1_BLACK_KNEE * lift) : 0.0f;
}

//! A level lifted, as the shaders do it.
static inline float
q1_black_lift_apply(float c, float lift)
{
	const float t = fmaxf(1.0f - c * q1_black_lift_inv_knee(lift), 0.0f);
	return c + lift * t * t;
}

//! Whether a pixel is lifted, from its places (u, v) in the render for red, green and blue: beyond the render (the
//! panel's corners, that no picture reaches) the panel stays off. On a fast turn the places of what the panel shows are
//! kept in the render (quest1_warp_edge.h), so its edge stays lifted too.
static inline bool
q1_black_lift_inside(const float uv[6])
{
	for (int i = 0; i < 6; i++) {
		if (!(fabsf(uv[i] - 0.5f) <= 0.5001f)) { // (0.0001: the interpolation's rounding at the edge)
			return false;
		}
	}
	return true;
}
