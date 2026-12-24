// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_warp_cover.c: quest1_warp_cover.h on bent grids: no pixel of a free cell reads a part of the frame that something was drawn into,
// and the cells keep their triangles when they are sorted. Exits 0 when every check passes. Built and run by tests/test_native.py.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quest1_warp_cover.h"

#define G 24
#define NV ((G + 1) * (G + 1))
static float uv[NV][6];
static uint32_t mask[NV];
static uint16_t frame[NV], idx[G * G * 6], was[G * G * 6];
static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static float rnd(float a, float b) { return a + (b - a) * (float)rand() / (float)RAND_MAX; }
static int cells(const void *a, const void *b) { return memcmp(a, b, 6 * sizeof(uint16_t)); }

int main(void)
{
	unsigned free_cells = 0;
	for (int t = 0; t < 400; t++) {
		const float bend = rnd(-0.3f, 0.3f), chroma = rnd(0, 0.03f);
		for (int y = 0; y <= G; y++)
			for (int x = 0; x <= G; x++)
				for (int k = 0; k < 3; k++) {
					const float a = (float)x / G * 2 - 1, b = (float)y / G * 2 - 1, s = 1 + bend * (a * a + b * b) + chroma * (float)k;
					uv[y * (G + 1) + x][2 * k] = 0.5f + 0.5f * a * s;
					uv[y * (G + 1) + x][2 * k + 1] = 0.5f + 0.5f * b * s;
				}
		float cover[Q1D_COVERS][4];
		const uint32_t n = (uint32_t)(rand() % (Q1D_COVERS + 1));
		for (uint32_t c = 0; c < n; c++) {
			cover[c][0] = rnd(0, 1), cover[c][1] = rnd(0, 1);
			cover[c][2] = cover[c][0] + rnd(0, 0.4f), cover[c][3] = cover[c][1] + rnd(0, 0.4f);
		}
		uint32_t m = 0;
		for (int i = 0; i < NV; i++) {
			mask[i] = q1_cover_mask(uv[i], (const float(*)[4])cover, n);
			frame[i] = rand() % 50 ? 1u << 12 : 0;
		}
		for (int y = 0; y < G; y++)
			for (int x = 0; x < G; x++) {
				const uint16_t a = (uint16_t)(y * (G + 1) + x), b = a + 1, c = a + G + 1, d = c + 1, q[6] = {a, b, c, b, d, c};
				memcpy(idx + m, q, sizeof(q));
				m += 6;
			}
		memcpy(was, idx, sizeof(was));
		const uint32_t lo = q1_cover_split(mask, frame, n, idx, m);
		CHECK(lo % 6 == 0 && lo <= m);
		free_cells += lo / 6;
		for (uint32_t i = 0; i < m; i += 6) {
			const uint16_t *q = idx + i;
			const bool in = frame[q[0]] && frame[q[1]] && frame[q[2]] && frame[q[4]];
			CHECK(i >= lo || in);
			for (int s = 0; s < 12; s++) { // a point of one of its two triangles
				const uint16_t *v = q + 3 * (s & 1);
				float a = rnd(0, 1), b = rnd(0, 1);
				if (a + b > 1)
					a = 1 - a, b = 1 - b;
				bool hit = false;
				for (int k = 0; k < 3; k++) {
					const float u = uv[v[0]][2 * k] * (1 - a - b) + uv[v[1]][2 * k] * a + uv[v[2]][2 * k] * b;
					const float w = uv[v[0]][2 * k + 1] * (1 - a - b) + uv[v[1]][2 * k + 1] * a + uv[v[2]][2 * k + 1] * b;
					for (uint32_t c = 0; c < n; c++)
						hit |= u > cover[c][0] + 1e-5f && u < cover[c][2] - 1e-5f && w > cover[c][1] + 1e-5f && w < cover[c][3] - 1e-5f;
				}
				CHECK(!hit || i >= lo);
			}
		}
		if (n == 0) // nothing over the picture: every cell well inside the frame's buffer
			for (uint32_t i = lo; i < m; i += 6)
				CHECK(!(frame[idx[i]] && frame[idx[i + 1]] && frame[idx[i + 2]] && frame[idx[i + 4]]));
		qsort(idx, m / 6, 6 * sizeof(uint16_t), cells);
		qsort(was, m / 6, 6 * sizeof(uint16_t), cells);
		CHECK(memcmp(idx, was, sizeof(was)) == 0);
	}
	CHECK(free_cells > 400 * G * G / 4); // it is worth it
	CHECK(!q1_cover_free(0xffff, Q1D_COVER_ALL));
	if (!failed)
		printf("test_warp_cover: all checks passed\n");
	return failed;
}
