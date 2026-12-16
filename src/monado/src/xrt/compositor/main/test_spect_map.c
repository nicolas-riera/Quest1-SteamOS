// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_spect_map.c: quest1_spect_map.h against the step by step projection the spectator's shader did per pixel until
// 2026-12-16. Exits 0 when every check passes. Built and run by tests/test_native.py.
#include <stdio.h>

#include "quest1_spect_map.h"

static float
larger(float worst, float d)
{
	d = d < 0 ? -d : d;
	return d > worst ? d : worst;
}

static void
step_by_step(int x, int y, const float o[2], const float s[2], const float t[4], const float R[3][3], const float h[9],
             const float uv[4], float q[2], float su[2])
{
	float u = o[0] + ((float)x + 0.5f) * s[0], v = o[1] + ((float)y + 0.5f) * s[1];
	float d[3] = {t[0] + (t[1] - t[0]) * u, t[2] + (t[3] - t[2]) * v, -1.0f}, r[3];
	for (int i = 0; i < 3; i++) {
		r[i] = R[i][0] * d[0] + R[i][1] * d[1] + R[i][2] * d[2];
	}
	float tx = r[0] / -r[2], ty = r[1] / -r[2];
	q[0] = (tx - t[0]) / (t[1] - t[0]);
	q[1] = (t[2] - ty) / (t[2] - t[3]);
	float nx = 2.0f * q[0] - 1.0f, ny = 1.0f - 2.0f * q[1], c[3];
	for (int i = 0; i < 3; i++) {
		c[i] = nx * h[i] + ny * h[3 + i] + h[6 + i];
	}
	su[0] = uv[0] + (uv[2] - uv[0]) * (0.5f + 0.5f * c[0] / c[2]);
	su[1] = uv[1] + (uv[3] - uv[1]) * (0.5f - 0.5f * c[1] / c[2]);
}

int
main(void)
{
	const float tan[4] = {-1.28f, 0.90f, 1.07f, -1.33f}, origin[2] = {0.05f, 0.2f}, scale[2] = {0.9f / 1280, 0.5f / 720};
	const float h[9] = {1.02f, 0.03f, 0.04f, -0.02f, 0.97f, -0.05f, 0.1f, -0.07f, 1.01f};
	const float uv[4] = {0.0f, 0.25f, 1.0f, 0.5f};
	float worst = 0.0f;
	for (int a = 0; a < 5; a++) {
		// a turn about an oblique axis: none, then up to 12 degrees
		const float t = 0.025f * (float)a, n[3] = {0.48f, 0.8f, 0.36f}; // t: half the angle's tangent
		const float c = (1 - t * t) / (1 + t * t), s = 2 * t / (1 + t * t);
		float R[3][3];
		for (int i = 0; i < 3; i++) {
			for (int j = 0; j < 3; j++) {
				static const int eps[3][3] = {{0, -3, 2}, {3, 0, -1}, {-2, 1, 0}}; // +-(axis + 1)
				int e = eps[i][j];
				float cross = e == 0 ? 0.0f : e > 0 ? n[e - 1] : -n[-e - 1];
				R[i][j] = n[i] * n[j] * (1 - c) + (i == j ? c : 0.0f) + s * cross;
			}
		}
		struct spect_map f, p;
		spect_map_frame(origin, scale, tan, R, &f);
		spect_map_stream(&f, h, uv, &p);
		for (int y = 0; y < 720; y += 89) {
			for (int x = 0; x < 1280; x += 91) {
				float q[2], su[2], qh[3], sh[3];
				step_by_step(x, y, origin, scale, tan, R, h, uv, q, su);
				for (int i = 0; i < 3; i++) {
					qh[i] = f.m[0][i] + (float)x * f.m[1][i] + (float)y * f.m[2][i];
					sh[i] = p.m[0][i] + (float)x * p.m[1][i] + (float)y * p.m[2][i];
				}
				for (int i = 0; i < 2; i++) {
					worst = larger(worst, qh[i] / qh[2] - q[i]);
					worst = larger(worst, sh[i] / sh[2] - su[i]);
				}
			}
		}
	}
	printf("test_spect_map: largest difference %.2e of the buffer\n", worst);
	return worst < 1e-5f ? 0 : 1; // 1500-1664 texels: under 2 % of one
}
