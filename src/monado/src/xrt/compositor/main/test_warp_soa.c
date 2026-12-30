// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_warp_soa.c: quest1_warp_soa.h gives what the functions for one vertex give (quest1_page.h, quest1_warp_cover.h), and what
// comp_window_mdp_warp.c did for the picture and its inner cells until 2026-12-24.
// Build: gcc -std=gnu11 -O2 test_warp_soa.c -o test_warp_soa -lm
#include "quest1_warp_soa.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c) && fails++ < 10) \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	} while (0)
#define N 1684 // the grid's 1681 vertices, and up to a multiple of four

static float
rnd(float a, float b)
{
	return a + (b - a) * (float)rand() / (float)RAND_MAX;
}

int
main(void)
{
	static float mesh[8 * N], out[8 * N];
	static struct q1_soa f, o;
	static struct q1_split grid; // every cell of the grid, and no lens
	static float dir[Q1_SPLIT_NV][6];
	q1_split_none(&grid, (const float(*)[6])dir);
	CHECK(grid.n == N && grid.grid == N - 3 && grid.start[41] == N - 3 && grid.start[7] == 7 * 41);
	static uint8_t page[N], inner[N];
	int core = 0, blend = 0; // places where the inset is alone, and where it may blend
	int filled = 0, left = 0; // rounds with all of the fill, and with a place too far for it
	srand(3);
	for (int i = 0; i < 100000; i++) {
		const float y = rnd(-2, 2), x = rnd(-2, 2);
		CHECK(fabsf(q1_atan2(y, x) - atan2f(y, x)) < 2e-6f);
	}
	CHECK(q1_atan2(0, 1) == 0 && fabsf(q1_atan2(1, 0) - 1.5707963f) < 1e-6f);
	for (int round = 0; round < 60; round++) {
		for (int i = 0; i < N; i++) {
			float *m = mesh + 8 * i;
			m[0] = rnd(-1, 1), m[1] = rnd(-1, 1);
			const float u = rnd(-0.2f, 1.2f), v = rnd(-0.2f, 1.2f);
			const int behind = rand() % 40 == 0;
			for (int k = 0; k < 3; k++) {
				m[2 + 2 * k] = behind ? -10 : u + rnd(-0.01f, 0.01f);
				m[3 + 2 * k] = behind ? -10 : v + rnd(-0.01f, 0.01f);
			}
		}
		struct q1d_stream_half sh = {.uv = {0, 0.25f, 1, 0.5f}, .inside = {0.5f, 0.375f, 0.5f, 0.12f}, .place = {0.3f, 0.3f, 0.7f, 0.45f}};
		for (int k = 0; k < 9; k++) {
			const float off = round % 2 ? 0.3f : 0.05f; // well away from the picture, or a turn
			sh.h[k] = (k % 4 == 0 ? 1 : 0) + rnd(-off, off);
		}
		for (int i = 0; i < N; i++) {
			for (int k = 0; k < 3; k++) {
				f.u[k][i] = mesh[8 * i + 2 + 2 * k], f.v[k][i] = mesh[8 * i + 3 + 2 * k];
			}
		}
		q1_soa_extremes(&f, N);
		static uint16_t well[N];
		q1_soa_well_in(&f, well, N);
		struct q1d_page_half p = {.rect = {0.2f, 0.4f, 0.7f, 0.8f}, .o = {rnd(-0.3f, 0.3f), rnd(-0.3f, 0.3f), rnd(1, 2)},
		                          .d = {{rnd(0.8f, 1.2f), rnd(-0.1f, 0.1f), rnd(-0.1f, 0.1f)},
		                                {rnd(-0.1f, 0.1f), rnd(0.8f, 1.2f), rnd(-0.1f, 0.1f)},
		                                {rnd(-0.2f, 0.2f), rnd(-0.2f, 0.2f), -1}},
		                          .radius = round & 1 ? rnd(1.2f, 3) : 0, .s = {0.5f, rnd(0.5f, 1.5f)}, .t = {0.5f, rnd(-2, -1)}};
		q1_soa_page_mask(&f, p.rect, 1216, 1344, page, N);
		q1_soa_page(&p, &f, &o, 0, N);
		for (int i = 0; i < N; i++) {
			CHECK(page[i] == q1_page_mask(mesh + 8 * i + 2, p.rect, 1216, 1344));
			bool in = true;
			for (int k = 2; k < 8; k++) {
				in &= mesh[8 * i + k] >= 0.002f && mesh[8 * i + k] <= 1.0f - 0.002f;
			}
			CHECK(well[i] == (in ? 1u << 12 : 0));
			for (int k = 0; k < 3; k++) {
				const float u = mesh[8 * i + 2 + 2 * k], v = mesh[8 * i + 3 + 2 * k];
				float uv[2];
				if (u > -5 && q1_page_uv(&p, u, v, uv, NULL)) {
					CHECK(fabsf(uv[0] - o.u[k][i]) < 1e-4f * (1 + fabsf(uv[0])) && fabsf(uv[1] - o.v[k][i]) < 1e-4f * (1 + fabsf(uv[1])));
				}
			}
		}
		const bool fill = round % 3 != 0;
		float far = 0; // (the furthest place says how far the fill reaches)
		q1_soa_picture(&sh, &f, &o, fill, N);
		q1_soa_inner(&o, &sh, inner, N);
		q1_soa_store(&grid, &o, out, 0, N);
		for (int i = 0; i < 3 * N && fill; i++) {
			const float u = mesh[8 * (i / 3) + 2 + 2 * (i % 3)], v = mesh[8 * (i / 3) + 3 + 2 * (i % 3)], *m = sh.h;
			const float x = 2 * u - 1, y = 1 - 2 * v, cw = x * m[2] + y * m[5] + m[8];
			if (u >= 0 && u <= 1 && v >= 0 && v <= 1) {
				const float fx = 0.5f + 0.5f * (x * m[0] + y * m[3] + m[6]) / cw, fy = 0.5f - 0.5f * (x * m[1] + y * m[4] + m[7]) / cw;
				far = cw > 1e-6f ? fmaxf(far, fmaxf(fmaxf(-fx, fx - 1), fmaxf(-fy, fy - 1))) : 10;
			}
		}
		const float reach = q1_warp_picture_reach(far);
		filled += fill && reach > 100, left += fill && reach < 100;
		for (int i = 0; i < N; i++) {
			CHECK(out[8 * i] == grid.x[i] && out[8 * i + 1] == grid.y[i]);
			uint8_t in = 0x3f; // (bit 5: where the sharp inset is alone, 80 % of its half size, the test's margin the code's)
			const float *q = sh.place, mu = (q[0] + q[2]) / 2, mv = (q[1] + q[3]) / 2, hu = (q[2] - q[0]) * 0.399f, hv = (q[3] - q[1]) * 0.399f;
			bool edge = false; // on the limit itself, where the last digit decides
			for (int k = 0; k < 3; k++) {
				const float u = mesh[8 * i + 2 + 2 * k], v = mesh[8 * i + 3 + 2 * k], *m = sh.h;
				float su = -10, sv = -10;
				const float x = 2 * u - 1, y = 1 - 2 * v;
				const float cx = x * m[0] + y * m[3] + m[6], cy = x * m[1] + y * m[4] + m[7], cw = x * m[2] + y * m[5] + m[8];
				if (u > -5 && cw > 1e-6f) {
					float fx = 0.5f + 0.5f * cx / cw, fy = 0.5f - 0.5f * cy / cw;
					if (fill) {
						fx = q1_warp_picture_fill(fx, 1.0f / 1024, reach), fy = q1_warp_picture_fill(fy, 1.0f / 1024, reach);
					}
					su = sh.uv[0] + (sh.uv[2] - sh.uv[0]) * fx;
					sv = sh.uv[1] + (sh.uv[3] - sh.uv[1]) * fy;
				}
				const float gu = out[8 * i + 2 + 2 * k], gv = out[8 * i + 3 + 2 * k];
				CHECK(fabsf(gu - su) < 1e-4f * (1 + fabsf(su)) && fabsf(gv - sv) < 1e-4f * (1 + fabsf(sv)));
				if (fabsf(gu - sh.inside[0]) >= sh.inside[2] || fabsf(gv - sh.inside[1]) >= sh.inside[3]) {
					in &= 0x3e;
				}
				if (fabsf(gu - mu) >= hu || fabsf(gv - mv) >= hv) {
					in &= 0x1f;
				}
				edge |= fabsf(fabsf(gu - mu) - hu) < 1e-5f || fabsf(fabsf(gv - mv) - hv) < 1e-5f;
				in &= (uint8_t)(33 | (gu <= sh.place[0]) << 1 | (gu >= sh.place[2]) << 2 | (gv <= sh.place[1]) << 3 | (gv >= sh.place[3]) << 4);
			}
			CHECK((inner[i] & 31) == (in & 31) && (edge || inner[i] == in));
			core += inner[i] >> 5, blend += (inner[i] & 0x1e) == 0 && inner[i] < 32;
		}
	}
	CHECK(filled > 5 && left > 5);
	CHECK(core > 100 && blend > 100);
	{ // how many texels a pixel: a panel of 1860x2048 texels over cells of 36x40 pixels, turned, with 2 texels a pixel
		static struct q1_soa d;
		static uint8_t m[N];
		const float c = cosf(0.3f) * 2, si = sinf(0.3f) * 2;
		for (int j = 0; j < 41; j++) {
			for (int i = 0; i < 41; i++) {
				const float x = 36.0f * (float)i, y = 40.0f * (float)j;
				d.u[1][j * 41 + i] = (x * c - y * si) / 1860, d.v[1][j * 41 + i] = (x * si + y * c) / 2048;
				m[j * 41 + i] = i > 10 && i < 20 && j > 5 && j < 15 ? 0x10 : 0;
			}
		}
		CHECK(fabsf(q1_soa_density(&grid, &d, m, 0, 41, 1860, 2048, 36 * 40) - 2) < 1e-2f);
		CHECK(fabsf(q1_soa_density(&grid, &d, m, 6, 5, 1860, 2048, 36 * 40) - 2) < 1e-2f);
		CHECK(q1_soa_density(&grid, &d, m, 20, 21, 1860, 2048, 36 * 40) == 0);
		CHECK(q1_soa_density(&grid, &d, m, 0, 0, 1860, 2048, 36 * 40) == 0);
	}
	// the rows a panel needs: every cell that is not beside it has its corners in them
	for (int round = 0; round < 2000; round++) {
		uint8_t m[N] = {0};
		const float a = rnd(-0.2f, 1), b = a + rnd(0, 0.5f), tilt = rnd(-0.1f, 0.1f);
		for (int j = 0; j < 41; j++) {
			for (int i = 0; i < 41; i++) {
				const float v = (float)j / 40 + tilt * (float)i / 40;
				m[j * 41 + i] = (uint8_t)((v <= a) << 2 | (v >= b) << 3 | (i < 5) | (i > 30) << 1);
			}
		}
		int from;
		const int n = q1_soa_rows(&grid, m, &from);
		CHECK(from >= 0 && from + n <= 41);
		for (int j = 0; j < 40; j++) {
			for (int i = 0; i < 40; i++) {
				const int k = j * 41 + i;
				if (((m[k] & m[k + 1] & m[k + 41] & m[k + 42]) & 0xf) == 0) {
					CHECK(j >= from && j + 2 <= from + n);
				}
			}
		}
	}
	if (!fails) {
		printf("test_warp_soa: all checks passed\n");
	}
	return fails != 0;
}
