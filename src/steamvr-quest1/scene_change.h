// Has a camera's picture changed since the last one the depth was computed from? (camera.cpp: a still head in front of a
// still room needs no new depth 15 times a second.) Block means, so the sensor's noise averages out, compared after
// taking out the overall brightness: the exposure and the mains flicker of lamps move every block alike.
#pragma once

#include <math.h>
#include <stdint.h>

#include <algorithm>

class SceneChange
{
public:
	static const int kCols = 20, kRows = 15; //!< 32 x 32 pixels a block on the 640 x 480 cameras
	static constexpr float kThreshold = 2; //!< gray levels of a block's mean (a still room, measured: under 1)

	//! true (and the picture becomes the reference) if any block changed, or the first time
	bool Update(const uint8_t *img, int w, int h, int stride)
	{
		float now[kCols * kRows], sum = 0;
		const int bw = w / kCols, bh = h / kRows;
		for (int r = 0; r < kRows; r++)
			for (int c = 0; c < kCols; c++) {
				uint32_t s = 0;
				int n = 0;
				for (int y = r * bh; y < (r + 1) * bh; y += 8) { // four rows are enough for a mean (128 pixels)
					const uint8_t *p = img + (size_t)y * stride + c * bw;
					for (int x = 0; x < bw; x++)
						s += p[x];
					n += bw;
				}
				now[r * kCols + c] = (float)s / std::max(1, n), sum += now[r * kCols + c];
			}
		const float gain = have_ && sum > 1 ? sum_ / sum : 1;
		bool changed = !have_;
		for (int i = 0; i < kCols * kRows && !changed; i++)
			changed = fabsf(now[i] * gain - ref_[i]) > kThreshold;
		if (changed)
			std::copy(now, now + kCols * kRows, ref_), sum_ = sum, have_ = true;
		return changed;
	}

private:
	float ref_[kCols * kRows] = {}, sum_ = 0;
	bool have_ = false;
};
