// wmr_blobs.h: the bright spots of a CONTROLLER frame, for the WMR controllers' LEDs (docs/wmr-controllers.md, "Our own
// tracker"). As Microsoft's detector does, connected pixels brighter than a threshold, against their own surroundings
// (its ContrastThreshold), with its limits on their size. Its 45 DN at gain 16 are 11 at our gain 4.
//
// Plain logic, no SteamVR: test_wmr_track.cpp.
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace q1blobs {

constexpr int kContrast = 11;  //!< DN above the surroundings; 8 to 16 tracked a recording as well, 22 lost a tenth of it
constexpr int kMaxArea = 150;  //!< px, Microsoft's MaxBlobSize; a lamp, a window
constexpr int kMaxSide = 18;   //!< px: a streak is no LED
constexpr int kMaxBackground = 70; //!< DN: in front of a window nothing is told apart

struct Blob
{
	float x, y;    //!< centroid (pixel centres at integers), weighted by the brightness above the threshold
	int area;
	int amplitude; //!< the peak above the surroundings
};

//! Finds the blobs of one 8-bit image at a time; keeps its buffers from one to the next
class Finder
{
public:
	void Find(const uint8_t *img, int w, int h, int stride, std::vector<Blob> &out)
	{
		out.clear();
		// the surroundings: the median of each tile, a few samples of it
		const int tw = (w + kTile - 1) / kTile, th = (h + kTile - 1) / kTile;
		bg.assign((size_t)tw * th, 0);
		uint8_t s[kTile * kTile / 16];
		for (int ty = 0; ty < th; ty++)
			for (int tx = 0; tx < tw; tx++) {
				int n = 0;
				for (int y = ty * kTile + 2; y < std::min(h, (ty + 1) * kTile); y += 4)
					for (int x = tx * kTile + 2; x < std::min(w, (tx + 1) * kTile); x += 4)
						s[n++] = img[(size_t)y * stride + x];
				if (n) {
					std::nth_element(s, s + n / 2, s + n);
					bg[(size_t)ty * tw + tx] = s[n / 2];
				}
			}
		// runs of bright pixels, joined with those of the row above
		runs.clear();
		parent.clear();
		size_t above = 0, aboveEnd = 0;
		for (int y = 0; y < h; y++) {
			const uint8_t *row = img + (size_t)y * stride;
			const size_t first = runs.size();
			int open = -1;
			for (int tx = 0; tx < tw; tx++) {
				const int x1 = std::min(w, (tx + 1) * kTile), thr = std::min(255, bg[(size_t)(y / kTile) * tw + tx] + kContrast);
				for (int x = tx * kTile; x < x1;) {
					const int e = std::min(x1, x + 16);
					uint8_t m = 0; // 16 dark pixels at a time: the frames are black but for the LEDs
					for (int i = x; i < e; i++)
						m = std::max(m, row[i]);
					if (m < thr) {
						if (open >= 0)
							Close(y, open, x - 1, above, aboveEnd), open = -1;
						x = e;
						continue;
					}
					for (; x < e; x++) {
						if (row[x] >= thr)
							open = open < 0 ? x : open;
						else if (open >= 0)
							Close(y, open, x - 1, above, aboveEnd), open = -1;
					}
				}
			}
			if (open >= 0)
				Close(y, open, w - 1, above, aboveEnd);
			above = first, aboveEnd = runs.size();
			if (runs.size() > 20000) // a lit room: nothing to find there, and no time to lose
				return;
		}
		acc.assign(parent.size(), Acc());
		for (const Run &r : runs) {
			Acc &a = acc[Root(r.label)];
			const uint8_t *row = img + (size_t)r.y * stride;
			for (int x = r.x0; x <= r.x1; x++) {
				const int b = bg[(size_t)(r.y / kTile) * tw + x / kTile];
				const float v = (float)(row[x] - b - kContrast + 1);
				a.sx += v * x, a.sy += v * r.y, a.sw += v;
				a.area++;
				if (row[x] > a.peak)
					a.peak = row[x], a.bg = b;
			}
			a.x0 = std::min(a.x0, r.x0), a.x1 = std::max(a.x1, r.x1), a.y0 = std::min(a.y0, r.y), a.y1 = std::max(a.y1, r.y);
		}
		for (const Acc &a : acc)
			if (a.area >= 2 && a.area <= kMaxArea && a.x1 - a.x0 < kMaxSide && a.y1 - a.y0 < kMaxSide && a.bg <= kMaxBackground)
				out.push_back({(float)(a.sx / a.sw), (float)(a.sy / a.sw), a.area, a.peak - a.bg});
	}

private:
	static constexpr int kTile = 32;
	struct Run
	{
		int y, x0, x1, label;
	};
	struct Acc
	{
		double sx = 0, sy = 0, sw = 0;
		int area = 0, peak = 0, bg = 0, x0 = 1 << 20, x1 = -1, y0 = 1 << 20, y1 = -1;
	};
	int Root(int a)
	{
		while (parent[a] != a)
			a = parent[a] = parent[parent[a]];
		return a;
	}
	void Close(int y, int x0, int x1, size_t above, size_t aboveEnd)
	{
		const int label = (int)parent.size();
		parent.push_back(label);
		for (size_t i = above; i < aboveEnd; i++)
			if (runs[i].x0 <= x1 + 1 && runs[i].x1 >= x0 - 1) {
				const int a = Root(runs[i].label), b = Root(label);
				if (a != b)
					parent[std::max(a, b)] = std::min(a, b);
			}
		runs.push_back({y, x0, x1, label});
	}
	std::vector<int> bg, parent;
	std::vector<Run> runs;
	std::vector<Acc> acc;
};

} // namespace q1blobs
