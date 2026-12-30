// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_ctrls.c: quest1_ctrls.h finds a place of the controllers' picture as the directions of both heads do, and the cells that show some of it.
// Build: gcc -std=gnu11 -O2 test_ctrls.c -o test_ctrls -lm
#include "quest1_ctrls.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c) && fails++ < 10) \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	} while (0)

#define GRID 40
#define NV ((GRID + 1) * (GRID + 1))

static float
rnd(float a, float b)
{
	return a + (b - a) * (float)rand() / (float)RAND_MAX;
}

static void
turned(float q[4], float most)
{
	const float a = rnd(-most, most) / 2, x = rnd(-1, 1), y = rnd(-1, 1), z = rnd(-1, 1), n = sqrtf(x * x + y * y + z * z);
	q[0] = x / n * sinf(a), q[1] = y / n * sinf(a), q[2] = z / n * sinf(a), q[3] = cosf(a);
}

//! v turned by q (or back)
static void
turn(const float q[4], int back, const float v[3], float o[3])
{
	const float x = back ? -q[0] : q[0], y = back ? -q[1] : q[1], z = back ? -q[2] : q[2], w = q[3];
	const float t[3] = {2 * (y * v[2] - z * v[1]), 2 * (z * v[0] - x * v[2]), 2 * (x * v[1] - y * v[0])};
	o[0] = v[0] + w * t[0] + y * t[2] - z * t[1];
	o[1] = v[1] + w * t[1] + z * t[0] - x * t[2];
	o[2] = v[2] + w * t[2] + x * t[1] - y * t[0];
}

int
main(void)
{
	static struct q1_soa at, on;
	for (int run = 0; run < 300; run++) {
		const float tan[4] = {-1.1f, 0.95f, 1.0f, -1.25f}; // (left, right, up, down)
		float world[4], little[4], from[4], to[4], h[9];
		turned(world, 3);
		turned(little, 0.2f);
		memcpy(from, world, sizeof(from));
		// to = world * little
		to[0] = world[3] * little[0] + world[0] * little[3] + world[1] * little[2] - world[2] * little[1];
		to[1] = world[3] * little[1] - world[0] * little[2] + world[1] * little[3] + world[2] * little[0];
		to[2] = world[3] * little[2] + world[0] * little[1] - world[1] * little[0] + world[2] * little[3];
		to[3] = world[3] * little[3] - world[0] * little[0] - world[1] * little[1] - world[2] * little[2];
		q1_ctrls_h(from, to, tan, h);
		for (int j = 0; j <= GRID; j++) {
			for (int i = 0; i <= GRID; i++) {
				for (int k = 0; k < 3; k++) {
					at.u[k][j * (GRID + 1) + i] = (float)i / GRID, at.v[k][j * (GRID + 1) + i] = (float)j / GRID;
				}
			}
		}
		struct q1d_stream_half where = {.uv = {0, 0, 1, 1}};
		memcpy(where.h, h, sizeof(h));
		q1_soa_picture(&where, &at, &on, false, (NV + 3) & ~3);
		for (int n = 0; n < NV; n++) { // each place, by its direction in the world
			const float d[3] = {tan[0] + at.u[0][n] * (tan[1] - tan[0]), tan[2] + at.v[0][n] * (tan[3] - tan[2]), -1};
			float w[3], e[3];
			turn(from, 0, d, w);
			turn(to, 1, w, e);
			if (e[2] > -0.1f) {
				continue;
			}
			CHECK(fabsf(on.u[0][n] - (e[0] / -e[2] - tan[0]) / (tan[1] - tan[0])) < 1e-3f);
			CHECK(fabsf(on.v[0][n] - (e[1] / -e[2] - tan[2]) / (tan[3] - tan[2])) < 1e-3f);
		}

		// something in one square of the picture: every cell that shows a point of it is drawn, and hardly more
		uint64_t cells[Q1D_CELL_ROWS] = {0};
		const float w = 1500, H = 1664;
		const int cx = rand() % 46, cy = rand() % 52;
		cells[cy] |= 1ull << cx;
		static uint16_t idx[GRID * GRID * 6];
		static uint16_t all[GRID * GRID * 6];
		for (int c = 0; c < GRID * GRID; c++) {
			const uint16_t a = (uint16_t)(c / GRID * (GRID + 1) + c % GRID), q[6] = {a, a + 1, a + GRID + 1, a + 1, a + GRID + 2, a + GRID + 1};
			memcpy(all + 6 * c, q, sizeof(q));
		}
		const uint32_t n = q1_ctrls_cells(&on, cells, w, H, all, 6 * GRID * GRID, idx);
		CHECK(n % 6 == 0 && n <= 6 * 12);
		for (int j = 0; j < GRID; j++) {
			for (int i = 0; i < GRID; i++) {
				const int a = j * (GRID + 1) + i;
				const float u = 0.25f * (on.u[0][a] + on.u[0][a + 1] + on.u[0][a + GRID + 1] + on.u[0][a + GRID + 2]) * w;
				const float v = 0.25f * (on.v[0][a] + on.v[0][a + 1] + on.v[0][a + GRID + 1] + on.v[0][a + GRID + 2]) * H;
				if (u < cx * Q1D_CELL || v < cy * Q1D_CELL || u > (cx + 1) * Q1D_CELL || v > (cy + 1) * Q1D_CELL || u > w || v > H) {
					continue;
				}
				bool there = false;
				for (uint32_t k = 0; k < n; k += 6) {
					there |= idx[k] == a && idx[k + 1] == a + 1 && idx[k + 2] == a + GRID + 1 && idx[k + 3] == a + 1 && idx[k + 4] == a + GRID + 2 && idx[k + 5] == a + GRID + 1;
				}
				CHECK(there);
			}
		}
		float used[4] = {0};
		CHECK(q1_ctrls_bounds(cells, w, H, used));
		CHECK(used[0] * w <= cx * Q1D_CELL && used[2] * w >= (cx + 1) * Q1D_CELL && used[1] * H <= cy * Q1D_CELL && used[3] * H >= (cy + 1) * Q1D_CELL);
		CHECK(used[2] * w - used[0] * w <= 3.1f * Q1D_CELL && used[3] * H - used[1] * H <= 3.1f * Q1D_CELL);
		memset(cells, 0, sizeof(cells));
		CHECK(q1_ctrls_cells(&on, cells, w, H, all, 6 * GRID * GRID, idx) == 0 && !q1_ctrls_bounds(cells, w, H, used));
		const float was = on.v[1][7];
		q1_ctrls_half(&on, 1, (NV + 3) & ~3);
		CHECK(fabsf(on.v[1][7] - 0.5f * (was + 1)) < 1e-6f);
	}
	printf(fails ? "%d checks failed\n" : "ok\n", fails);
	return fails != 0;
}
