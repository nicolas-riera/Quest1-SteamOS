// The gray level around each vertex of a camera's mesh (quest1_camera_ring.h, Q1CAM_VIEW_STEP): the mean of the 8 x 8 raw pixels there.
// Of 4 x 4 pixels it had enough of the sensor's noise left for lines on a bare wall (2026-12-17).
#pragma once

#include <stdint.h>
#include <string.h>

#include "quest1_camera_ring.h"

//! img: 640 x 480, a byte a pixel. out: Q1CAM_VIEW_COLS x Q1CAM_VIEW_ROWS values, 0..255
static inline void VertexGrays(const uint8_t *img, float *out)
{
	const int step = Q1CAM_VIEW_STEP, cols = Q1CAM_VIEW_COLS, rows = Q1CAM_VIEW_ROWS;
	for (int y = 0; y < rows; y++, out += cols) {
		int top = y * step - 4;
		top = top < 0 ? 0 : top > 480 - 8 ? 480 - 8 : top;
		uint16_t col[640];
		memset(col, 0, sizeof(col));
		for (int v = 0; v < 8; v++) {
			const uint8_t *q = img + (top + v) * 640;
			for (int x = 0; x < 640; x++)
				col[x] = (uint16_t)(col[x] + q[x]);
		}
		for (int x = 0; x < cols; x++) {
			int at = x * step - 4;
			at = at < 0 ? 0 : at > 640 - 8 ? 640 - 8 : at;
			const uint16_t *c = col + at;
			out[x] = (float)(c[0] + c[1] + c[2] + c[3] + c[4] + c[5] + c[6] + c[7]) * (1 / 64.0f);
		}
	}
}
