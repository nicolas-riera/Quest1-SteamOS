// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The warp's fill beyond the edge of vrcompositor's render on fast head turns (comp_window_mdp_warp.c).
 *
 * The warp turns each frame from the head pose vrcompositor rendered it for to the newest one. On a fast turn that is
 * several degrees (2026-12-18, worn: 6-13.5 degrees at most in a minute of quick turns, against under 1.6 in calm use),
 * and the turned mesh then reads beyond the render's edge, which the sampler's border made opaque black: a black band
 * at the side of the view, curved by the lens ("a black half circle each time I turn my head fast", user, with the room
 * view on; issue #112). The user prefers a slightly stretched fill to black. So where the panel shows a part of the
 * render when the head does not turn (the vertex's direction, unturned, is inside the render's field), the turned place
 * is clamped to the render: its edge is stretched over what the turn uncovered. Where the panel never shows the render
 * (its corners beyond the eye's field) it stays black, as before.
 *
 * No Vulkan in here: test_warp_edge.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include <stdbool.h>

//! Whether an unturned direction (green's tangents tx, ty) lies within the render's field (tangents of its left, right,
//! bottom and top edges)
static inline bool
q1_warp_edge_seen(float tx, float ty, float tl, float tr, float td, float tu)
{
	return tx >= tl && tx <= tr && ty >= td && ty <= tu;
}

//! A texture coordinate of the render, clamped to it when its vertex is one the panel shows unturned (seen). A place
//! behind the eye (-10) is clamped too.
static inline float
q1_warp_edge_fill(float t, bool seen)
{
	if (!seen) {
		return t;
	}
	return t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
}
