// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// quest1_picture.h: Steam Link VR's newest picture under whatever frame of vrcompositor's there is (Q1D_PICTURE, quest1_direct_proto.h).
//
// A frame of vrcompositor's says how its buffer's (x, y) go to the world, a picture how the world goes to its own (x, y, w). Each comes when it is
// ready, and Monado puts the two together at its tick: the picture no longer waits for the frame it was to be in.
//
// 4x4 matrices are as vrcompositor's distortion pass reads them (quest1_compose.c): element (row i, column j) at [4 i + j], vectors are rows.
// No Vulkan in here: test_picture.c checks it on the PC (tests/test_native.py).
#pragma once
#include <math.h>
#include <stdbool.h>
#include <string.h>

//! r = a * b
static inline void
q1p_mul(const float *a, const float *b, float *r)
{
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 4; j++) {
			r[4 * i + j] = a[4 * i] * b[j] + a[4 * i + 1] * b[4 + j] + a[4 * i + 2] * b[8 + j] + a[4 * i + 3] * b[12 + j];
		}
	}
}

//! A frame's (x, y, 1) to the world's (X, Y, Z, W): `to_world` takes its (x, y, z, 1) there, at the depth z.
static inline void
q1p_world(const float to_world[16], float z, float out[12])
{
	for (int c = 0; c < 4; c++) {
		out[c] = to_world[c];
		out[4 + c] = to_world[4 + c];
		out[8 + c] = z * to_world[8 + c] + to_world[12 + c];
	}
}

//! The world to a picture's (x, y, w): its eye's view, then its projection
static inline void
q1p_clip(const float view[16], const float proj[16], float out[12])
{
	static const int col[3] = {0, 1, 3};
	float a[16];
	q1p_mul(view, proj, a);
	for (int r = 0; r < 4; r++) {
		for (int c = 0; c < 3; c++) {
			out[3 * r + c] = a[4 * r + col[c]];
		}
	}
}

//! The two together: q1d_stream_half::h
static inline void
q1p_h(const float world[12], const float clip[12], float h[9])
{
	for (int r = 0; r < 3; r++) {
		for (int c = 0; c < 3; c++) {
			h[3 * r + c] = world[4 * r] * clip[c] + world[4 * r + 1] * clip[3 + c] + world[4 * r + 2] * clip[6 + c] + world[4 * r + 3] * clip[9 + c];
		}
	}
}

//! The view of an eye that sits at `off` in the head's frame and looks as it does; `head`: HmdMatrix34_t, row-major, for column vectors
static inline void
q1p_view(const float head[12], const float off[3], float view[16])
{
	float at[3];
	for (int r = 0; r < 3; r++) {
		at[r] = head[4 * r + 3] + head[4 * r] * off[0] + head[4 * r + 1] * off[1] + head[4 * r + 2] * off[2];
	}
	for (int r = 0; r < 3; r++) {
		for (int c = 0; c < 3; c++) {
			view[4 * r + c] = head[4 * r + c]; // (rows: the inverse rotation of the columns' one)
		}
		view[4 * r + 3] = 0;
	}
	for (int c = 0; c < 3; c++) {
		view[12 + c] = -(at[0] * view[c] + at[1] * view[4 + c] + at[2] * view[8 + c]);
	}
	view[15] = 1;
}

//! Whether `view` is that of an eye of the head pose `head`; where the eye sits then, in `off`
static inline bool
q1p_eye_of(const float view[16], const float head[12], float off[3])
{
	float d = 0;
	for (int r = 0; r < 3; r++) {
		for (int c = 0; c < 3; c++) {
			const float x = view[4 * r + c] - head[4 * r + c];
			d += x * x;
		}
	}
	if (!(d < 1e-6f)) {
		return false;
	}
	float at[3]; // the eye's place: view's translation taken back
	for (int r = 0; r < 3; r++) {
		at[r] = -(view[12] * view[4 * r] + view[13] * view[4 * r + 1] + view[14] * view[4 * r + 2]) - head[4 * r + 3];
	}
	for (int c = 0; c < 3; c++) {
		off[c] = head[c] * at[0] + head[4 + c] * at[1] + head[8 + c] * at[2];
	}
	return off[0] * off[0] + off[1] * off[1] + off[2] * off[2] < 0.01f; // (10 cm: an eye of that head)
}
