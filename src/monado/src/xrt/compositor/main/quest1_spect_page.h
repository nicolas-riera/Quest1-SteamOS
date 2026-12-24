// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The cells of the spectator's picture that show a panel left out of the frame (quest1_page.h), for
 * quest1_spect_gpu.h. No Monado and no Vulkan in here: test_spect_page.c (tests/test_native.py).
 */
#pragma once

#include "quest1_page.h"
#include "quest1_spect_map.h"

//! A cell's side in luma pixels: whole pixels of the target (4 across) and of the chroma (2 down). The panel's texture
//! coordinates are linear in between
#define SPECT_CELL 40
#define SPECT_W 1280
#define SPECT_H 720
#define SPECT_CELLS_X (SPECT_W / SPECT_CELL)
#define SPECT_CELLS_Y (SPECT_H / SPECT_CELL)
//! Six vertices a cell: x, y (0..1 over the picture), then the panel's texture coordinates
#define SPECT_CELL_FLOATS (6 * 4)
#define SPECT_CELLS_FLOATS (SPECT_CELLS_X * SPECT_CELLS_Y * SPECT_CELL_FLOATS)

//! Writes the cells around the panel p, seen through `map`, to `out` (SPECT_CELLS_FLOATS at most, in order: the memory may be
//! write-combined) and the pixels they cover to rect (x0, y0, x1, y1). Returns how many vertices, 0: it is not in the picture.
static inline uint32_t
spect_page_cells(const struct q1d_page_half *p, const struct spect_map *map, float *out, int rect[4])
{
	float at[SPECT_CELLS_Y + 1][SPECT_CELLS_X + 1][2];
	uint8_t side[SPECT_CELLS_Y + 1][SPECT_CELLS_X + 1]; // the panel's edges it lies beyond
	rect[0] = rect[1] = rect[2] = rect[3] = 0;
	if (!(p->rect[2] > p->rect[0] && p->rect[3] > p->rect[1])) {
		return 0;
	}
	for (int j = 0; j <= SPECT_CELLS_Y; j++) {
		for (int i = 0; i <= SPECT_CELLS_X; i++) {
			// (a pixel's middle is at a whole number for the map, at a half for the rasterizer)
			const float x = (float)(i * SPECT_CELL) - 0.5f, y = (float)(j * SPECT_CELL) - 0.5f;
			float q[3], uv[2] = {0, 0};
			for (int k = 0; k < 3; k++) {
				q[k] = map->m[0][k] + x * map->m[1][k] + y * map->m[2][k];
			}
			at[j][i][0] = at[j][i][1] = 0;
			side[j][i] = 1; // (behind the eye)
			if (q[2] > 0.05f) {
				const float u = q[0] / q[2], v = q[1] / q[2];
				side[j][i] = (uint8_t)((u < p->rect[0]) | (u > p->rect[2]) << 1 | (v < p->rect[1]) << 2 | (v > p->rect[3]) << 3);
				if (q1_page_uv(p, u, v, uv, NULL)) {
					at[j][i][0] = uv[0], at[j][i][1] = uv[1];
				}
			}
		}
	}
	int i0 = SPECT_CELLS_X, j0 = SPECT_CELLS_Y, i1 = 0, j1 = 0;
	for (int j = 0; j < SPECT_CELLS_Y; j++) {
		for (int i = 0; i < SPECT_CELLS_X; i++) {
			if ((side[j][i] & side[j][i + 1] & side[j + 1][i] & side[j + 1][i + 1]) == 0) {
				i0 = i < i0 ? i : i0, i1 = i + 1 > i1 ? i + 1 : i1;
				j0 = j < j0 ? j : j0, j1 = j + 1 > j1 ? j + 1 : j1;
			}
		}
	}
	uint32_t n = 0;
	for (int j = j0; j < j1; j++) {
		for (int i = i0; i < i1; i++) {
			static const uint8_t corner[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
			for (int k = 0; k < 6; k++, n++) {
				const int cx = i + corner[k][0], cy = j + corner[k][1];
				*out++ = (float)cx / SPECT_CELLS_X;
				*out++ = (float)cy / SPECT_CELLS_Y;
				*out++ = at[cy][cx][0];
				*out++ = at[cy][cx][1];
			}
		}
	}
	if (n > 0) {
		rect[0] = i0 * SPECT_CELL, rect[1] = j0 * SPECT_CELL, rect[2] = i1 * SPECT_CELL, rect[3] = j1 * SPECT_CELL;
	}
	return n;
}
