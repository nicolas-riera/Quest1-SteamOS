// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_picture.c: quest1_picture.h places a picture as the whole chain of matrices does, and finds the eye that a view is of.
// Build: gcc -std=gnu11 -O2 test_picture.c -o test_picture -lm
#include "quest1_picture.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c) && fails++ < 10) \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	} while (0)

static float
rnd(float a, float b)
{
	return a + (b - a) * (float)rand() / (float)RAND_MAX;
}

//! A head somewhere in a room, turned anyhow
static void
head_at(float h[12])
{
	float q[4], n = 0;
	for (int i = 0; i < 4; i++) {
		q[i] = rnd(-1, 1), n += q[i] * q[i];
	}
	n = sqrtf(n);
	const float x = q[0] / n, y = q[1] / n, z = q[2] / n, w = q[3] / n;
	const float r[12] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), rnd(-2, 2),
	                     2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), rnd(0, 2),
	                     2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), rnd(-2, 2)};
	memcpy(h, r, sizeof(r));
}

int
main(void)
{
	srand(5);
	int seen = 0;
	for (int round = 0; round < 3000; round++) {
		float head[12], other[12], view[16], off[3], got[3];
		head_at(head), head_at(other);
		const float eye[3] = {rnd(-0.035f, 0.035f), rnd(-0.01f, 0.01f), rnd(-0.02f, 0.02f)};
		q1p_view(head, eye, view);
		// a point of the world before the eye: turned back by the head, from the eye's place
		const float p[3] = {rnd(-3, 3), rnd(-3, 3), rnd(-3, 3)};
		for (int c = 0; c < 3; c++) {
			float want = 0, is = view[12 + c];
			for (int r = 0; r < 3; r++) {
				float at = head[4 * r + 3];
				for (int k = 0; k < 3; k++) {
					at += head[4 * r + k] * eye[k];
				}
				want += head[4 * r + c] * (p[r] - at);
				is += p[r] * view[4 * r + c];
			}
			CHECK(fabsf(want - is) < 1e-4f);
		}
		CHECK(q1p_eye_of(view, head, got));
		CHECK(fabsf(got[0] - eye[0]) < 1e-5f && fabsf(got[1] - eye[1]) < 1e-5f && fabsf(got[2] - eye[2]) < 1e-5f);
		CHECK(!q1p_eye_of(view, other, off));
		// a frame's place to the picture's, against the matrices one after the other
		const float l = rnd(-1.4f, -0.7f), r = rnd(0.7f, 1.4f), t = rnd(0.8f, 1.4f), b = rnd(-1.4f, -0.8f), n = 0.1f, f = 100;
		const float proj[16] = {2 / (r - l), 0, 0, 0, 0, 2 / (t - b), 0, 0, (r + l) / (r - l), (t + b) / (t - b), -f / (f - n), -1, 0, 0, -f * n / (f - n), 0};
		float to_world[16], world[12], clip[12], h[9], a[16], all[16];
		for (int i = 0; i < 16; i++) {
			to_world[i] = rnd(-1, 1);
		}
		const float z = rnd(0, 1);
		q1p_world(to_world, z, world);
		q1p_clip(view, proj, clip);
		q1p_h(world, clip, h);
		q1p_mul(to_world, view, a);
		q1p_mul(a, proj, all);
		for (int k = 0; k < 8; k++) {
			const float x = rnd(-1, 1), y = rnd(-1, 1);
			static const int col[3] = {0, 1, 3};
			for (int c = 0; c < 3; c++) {
				const float want = x * all[col[c]] + y * all[4 + col[c]] + z * all[8 + col[c]] + all[12 + col[c]];
				const float is = x * h[c] + y * h[3 + c] + h[6 + c];
				CHECK(fabsf(want - is) < 1e-4f * (1 + fabsf(want)));
				seen++;
			}
		}
	}
	CHECK(seen > 1000);
	if (!fails) {
		printf("test_picture: all checks passed\n");
	}
	return fails != 0;
}
