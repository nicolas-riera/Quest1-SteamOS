// The gray level around each vertex of a camera's mesh (quest1_camera_ring.h, Q1CAM_VIEW_STEP): the mean of the 8 x 8 raw pixels there.
// Of 4 x 4 pixels it had enough of the sensor's noise left for lines on a bare wall (2026-12-17).
#pragma once

#include <stdint.h>
#include <string.h>

#include "quest1_camera_ring.h"

//! img: the camera's picture, 640 x 480, a byte a pixel, or one with every kHalf x kHalf pixels' mean (stereo_dense.h, HalfLeft: the same
//! values, for a quarter of the reading). out: Q1CAM_VIEW_COLS x Q1CAM_VIEW_ROWS values, 0..255
template <int kHalf>
static inline void VertexGrays(const uint8_t *img, float *out)
{
	const int W = 640 / kHalf, H = 480 / kHalf, n = 8 / kHalf, step = Q1CAM_VIEW_STEP / kHalf, cols = Q1CAM_VIEW_COLS, rows = Q1CAM_VIEW_ROWS;
	for (int y = 0; y < rows; y++, out += cols) {
		int top = y * step - n / 2;
		top = top < 0 ? 0 : top > H - n ? H - n : top;
		uint16_t col[640];
		memset(col, 0, sizeof(col));
		for (int v = 0; v < n; v++) {
			const uint8_t *q = img + (top + v) * W;
			for (int x = 0; x < W; x++)
				col[x] = (uint16_t)(col[x] + q[x]);
		}
		for (int x = 0; x < cols; x++) {
			int at = x * step - n / 2, sum = 0;
			at = at < 0 ? 0 : at > W - n ? W - n : at;
			for (int k = 0; k < n; k++)
				sum += col[at + k];
			out[x] = (float)sum * (1.0f / (n * n));
		}
	}
}
