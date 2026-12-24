// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_spect_page.c: quest1_spect_page.h: the cells cover the panel's part of the picture, and the texture coordinates between their
// corners are those of the panel. Exits 0 when every check passes. Built and run by tests/test_native.py.
#include <stdio.h>

#include "quest1_spect_page.h"

static const float eye_tan[4] = {-1.28f, 0.90f, 1.07f, -1.33f}; // left, right, up, down

//! A panel `curved` (radius 2 m) or flat, `dist` in front of the eye and turned by yaw, 1.6 m wide: as vrcompositor draws Steam's page
static bool
panel(struct q1d_page_half *p, bool curved, float dist, float yaw)
{
	const float c = cosf(yaw), s = sinf(yaw), w = 1.6f, h = 1.0f;
	const float model[16] = {c, 0, s, 0.05f, 0, 1, 0, 0.02f, -s, 0, c, -dist, 0, 0, 0, 1};
	const float view[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	const float l = eye_tan[0], r = eye_tan[1], u = eye_tan[2], d = eye_tan[3];
	const float proj[16] = {2 / (r - l), 0, (r + l) / (r - l), 0, 0, 2 / (u - d), (u + d) / (u - d), 0, 0, 0, -1, -0.1f, 0, 0, -1, 0};
	const float radius = 2.0f, span = w / radius;
	const struct q1_page_draw q = {
	    .model = model, .view = view, .proj = proj, .sy = h, .ty = 0, .sx = w, .tx = 0, .curved = curved, .radius = radius,
	    .span = span, .start = span / 2, .ax = 0.5f, .bx = 1, .ay = 0.5f, .by = -1, .uv0 = {0, 0}, .uv1 = {1, 1},
	};
	return q1_page_make(&q, 1500, 1664, p);
}

int
main(void)
{
	static float v[SPECT_CELLS_FLOATS];
	const float origin[2] = {0.05f, 0.2f}, scale[2] = {0.9f / SPECT_W, 0.9f * 1500 / 1664 * 9 / 16 / SPECT_H};
	int fails = 0;
	float worst = 0;
	for (int n = 0; n < 24; n++) {
		const bool curved = n & 1;
		const float yaw = 0.15f * (float)(n / 2 % 3 - 1), turn = 0.05f * (float)(n / 6 - 1);
		const float c = cosf(turn), s = sinf(turn);
		const float rot[3][3] = {{c, 0, s}, {0, 1, 0}, {-s, 0, c}};
		struct q1d_page_half p;
		struct spect_map m;
		if (!panel(&p, curved, 1.4f, yaw)) {
			fprintf(stderr, "case %d: no panel\n", n);
			return 1;
		}
		spect_map_frame(origin, scale, eye_tan, rot, &m);
		int r[4];
		const uint32_t nv = spect_page_cells(&p, &m, v, r);
		if (nv == 0 || nv > SPECT_CELLS_X * SPECT_CELLS_Y * 6 || r[0] % 4 || r[2] % 4 || r[1] % 2 || r[3] % 2 ||
		    nv != (uint32_t)((r[2] - r[0]) / SPECT_CELL * ((r[3] - r[1]) / SPECT_CELL) * 6)) {
			fprintf(stderr, "case %d: %u vertices, %d %d %d %d\n", n, nv, r[0], r[1], r[2], r[3]);
			fails++;
			continue;
		}
		int out = 0, seen = 0;
		for (int y = 0; y < SPECT_H; y += 3) {
			for (int x = 0; x < SPECT_W; x += 3) {
				float q[3], uv[2] = {0, 0};
				for (int k = 0; k < 3; k++) {
					q[k] = m.m[0][k] + (float)x * m.m[1][k] + (float)y * m.m[2][k];
				}
				const float fu = q[0] / q[2], fv = q[1] / q[2];
				if (!(fu >= p.rect[0] && fu <= p.rect[2] && fv >= p.rect[1] && fv <= p.rect[3])) {
					continue;
				}
				seen++;
				if (x < r[0] || x >= r[2] || y < r[1] || y >= r[3]) {
					out++;
					continue;
				}
				// the triangle it is in, as the GPU interpolates
				const int i = (x - r[0]) / SPECT_CELL, j = (y - r[1]) / SPECT_CELL, across = (r[2] - r[0]) / SPECT_CELL;
				const float *cell = v + (size_t)(j * across + i) * SPECT_CELL_FLOATS;
				const float a = ((float)((x - r[0]) % SPECT_CELL) + 0.5f) / SPECT_CELL;
				const float b = ((float)((y - r[1]) % SPECT_CELL) + 0.5f) / SPECT_CELL;
				float got[2];
				for (int k = 0; k < 2; k++) {
					const float c00 = cell[2 + k], c10 = cell[6 + k], c01 = cell[10 + k], c11 = cell[18 + k];
					got[k] = a + b <= 1 ? c00 + a * (c10 - c00) + b * (c01 - c00) : c11 + (1 - a) * (c01 - c11) + (1 - b) * (c10 - c11);
				}
				q1_page_uv(&p, fu, fv, uv, NULL);
				const float du = fabsf(got[0] - uv[0]) * SPECT_W, dv = fabsf(got[1] - uv[1]) * SPECT_H;
				worst = fmaxf(worst, fmaxf(du, dv));
			}
		}
		if (out || seen < 1000) {
			fprintf(stderr, "case %d: %d of %d pixels of the panel outside its cells\n", n, out, seen);
			fails++;
		}
	}
	// none, and one behind the head
	struct q1d_page_half p;
	struct spect_map m;
	int r[4];
	panel(&p, true, 1.4f, 0);
	const float back[3][3] = {{-1, 0, 0}, {0, 1, 0}, {0, 0, -1}};
	spect_map_frame(origin, scale, eye_tan, back, &m);
	fails += spect_page_cells(&p, &m, v, r) != 0;
	memset(&p, 0, sizeof(p));
	fails += spect_page_cells(&p, &m, v, r) != 0;
	fails += worst > 1.0f; // of a page of 1280x720 texels
	printf("the spectator's cells of a panel: %.2f texels off at most: %s\n", worst, fails ? "FAILED" : "ok");
	return fails != 0;
}
