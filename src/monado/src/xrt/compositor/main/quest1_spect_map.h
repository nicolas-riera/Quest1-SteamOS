// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// quest1_spect_map.h: where the Remote Play spectator's pixels are read, as two homographies of the pixel's place
// (comp_window_mdp_spect.c; test_spect_map.c). Plain C, no dependency: tested off the headset.
//
// The spectator's pixel (x, y) looks along a direction of the head of the display time; turned into the head of the
// frame's render, it falls on the frame's buffer, and there on Steam Link VR's picture. Both are projective maps, so
// their products are too: one vec3 each, linear in x and y, and a division. The shader went through the tangents,
// the rotation, NDC and the picture's clip space for every pixel, 4 ms of GPU a frame with the rest of its work
// (2026-12-16).
#pragma once

//! m[0] + x * m[1] + y * m[2] for pixel (x, y): (u, v, w) homogeneous, w > 0 in front of the head
struct spect_map
{
	float m[3][3];
};

//! The frame's buffer coordinates. `origin` and `scale`: the crop's corner and an output pixel's size in the buffer's
//! coordinates; tan: the eye render's tangents (left, right, up, down); rot: display head -> render head.
static inline void
spect_map_frame(const float origin[2], const float scale[2], const float tan[4], const float rot[3][3],
                struct spect_map *out)
{
	const float w = tan[1] - tan[0], h = tan[3] - tan[2];
	const float u0 = origin[0] + 0.5f * scale[0], v0 = origin[1] + 0.5f * scale[1];
	const float dir[3][3] = {
	    {tan[0] + u0 * w, tan[2] + v0 * h, -1.0f}, // pixel (0, 0)
	    {scale[0] * w, 0.0f, 0.0f},                // one pixel right
	    {0.0f, scale[1] * h, 0.0f},                // one pixel down
	};
	for (int k = 0; k < 3; k++) {
		float r[3];
		for (int i = 0; i < 3; i++) {
			r[i] = rot[i][0] * dir[k][0] + rot[i][1] * dir[k][1] + rot[i][2] * dir[k][2];
		}
		out->m[k][0] = (r[0] + tan[0] * r[2]) / w;
		out->m[k][1] = (r[1] + tan[2] * r[2]) / h;
		out->m[k][2] = -r[2];
	}
}

//! The stream buffer's coordinates from the frame's: h and uv as in q1d_stream_half (quest1_direct_proto.h)
static inline void
spect_map_stream(const struct spect_map *frame, const float h[9], const float uv[4], struct spect_map *out)
{
	for (int k = 0; k < 3; k++) {
		const float *q = frame->m[k];
		const float x = 2.0f * q[0] - q[2], y = q[2] - 2.0f * q[1]; // the frame's NDC, times q[2]
		float c[3];
		for (int i = 0; i < 3; i++) {
			c[i] = x * h[i] + y * h[3 + i] + q[2] * h[6 + i];
		}
		out->m[k][0] = uv[0] * c[2] + (uv[2] - uv[0]) * 0.5f * (c[2] + c[0]);
		out->m[k][1] = uv[1] * c[2] + (uv[3] - uv[1]) * 0.5f * (c[2] - c[1]);
		out->m[k][2] = c[2];
	}
}
