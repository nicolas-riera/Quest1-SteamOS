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
//! `half`: half a pixel of the render, along this axis: the clamp is at the middle of its last pixel. Until 2026-12-30 it was at the render's very
//! edge, 0 or 1, where a tap is half that pixel and half the sampler's black border: all that a turn uncovered came out at half the edge's
//! stored value, over a game's or a stream's picture too (test_edge_fill.c).
static inline float
q1_warp_edge_fill(float t, bool seen, float half)
{
	if (!seen) {
		return t;
	}
	return t < half ? half : t > 1.0f - half ? 1.0f - half : t;
}

/*!
 * Steam Link VR's picture has an edge of its own, inside a frame that has none to show: the PC draws it for where the head
 * will be 50 to 80 ms later, and what the head turns more or less than that is black at the side. On sharp turns that is
 * 9 to 13 degrees (p99, simulated at 65 and 80 ms; docs/streaming.md, "The eyes' place while the head turns"), against the
 * 6 to 13 of the frames above in a minute of quick turns. Same answer: with the head where the PC drew it for, the
 * picture covers the whole frame (its projection is the headset's, to 1e-4), so a place within the frame and beyond the
 * picture is one the turn uncovered: it takes the picture's edge, up to 0.4 of the
 * view, which holds those turns (11 degrees are 0.31 of it at an eye's outer side, 52 degrees from its middle): a picture held for longer (a cut in the stream) with the head well away from it still
 * shows where it ends, instead of its edge drawn over half the view. What lies behind the eye
 * stays as it is.
 *
 * Until 2026-12-30 all of it was filled around or none, once a single place was further: a Quest game that is late (13 degrees to an eye's outer
 * side: 40 ms at 325 degrees a second) had all of the uncovered part go black in one frame, and come back in the next. Now the fill reaches less far
 * the further the picture is away (q1_warp_picture_reach), down to nothing when it is out of view, and the black comes in from the side. (Each vertex on
 * its own, filled or not, was a staircase with blocks of one colour, snapshots of 2026-12-24: beyond the reach a place goes on from the edge, without a step.)
 *
 * far: how far beyond the picture's view the furthest place is that shows some of the frame, in views.
 */
#define Q1_WARP_PICTURE_FILL 0.4f
static inline float
q1_warp_picture_reach(float far)
{
	const float left = (1.0f - far) * (Q1_WARP_PICTURE_FILL / (1.0f - Q1_WARP_PICTURE_FILL));
	return far <= Q1_WARP_PICTURE_FILL ? 1e9f : left > 0.0f ? left : 0.0f;
}

//! t: the place along one axis of the picture's view (0..1 of it). The edge is taken a texel inside (`texel`, of the view): next to a view in the
//! atlas is another one. reach: q1_warp_picture_reach's
static inline float
q1_warp_picture_fill(float t, float texel, float reach)
{
	const float under = texel - t - reach, over = t - (1.0f - texel) - reach;
	return t < texel ? texel - (under > 0.0f ? under : 0.0f) : t > 1.0f - texel ? 1.0f - texel + (over > 0.0f ? over : 0.0f) : t;
}
