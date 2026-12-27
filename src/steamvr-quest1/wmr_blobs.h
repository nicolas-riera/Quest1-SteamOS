// wmr_blobs.h: the bright spots of a CONTROLLER frame, for the WMR controllers' LEDs (docs/wmr-controllers.md, "Our own
// tracker"). As Microsoft's detector does, connected pixels brighter than a threshold, against their own surroundings
// (its ContrastThreshold), with its limits on their size. Its 45 DN at gain 16 are 11 at our gain 4.
//
// In daylight the room itself shows (50 to 70 DN at 400 us, gain 4; 4 at night) and its grain passed for LEDs: 1000 to 1300
// spots a frame set, 100 ms and more to look through, nothing found (2026-12-20, the first try on the headset; the recording
// the tracker was made with was taken at night). So the threshold follows each tile's own noise, a spot must stand alone
// (darker all around it), and only the brightest are kept.
//
// Plain logic, no SteamVR: test_wmr_track.cpp.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace q1blobs {

constexpr int kContrast = 11;  //!< DN above the surroundings; 8 to 16 tracked a recording as well, 22 lost a tenth of it
constexpr int kMaxArea = 150;  //!< px, Microsoft's MaxBlobSize; a lamp, a window
constexpr int kMaxSide = 18;   //!< px: a streak is no LED
constexpr double kNoise = 4.5; //!< and above the surroundings' noise, in standard deviations
constexpr int kMaxBlobs = 60;  //!< an image, the brightest: two controllers show 40 LEDs at most

struct Blob
{
	float x, y;    //!< centroid (pixel centres at integers), weighted by the brightness above the threshold
	int area;
	int amplitude; //!< the peak above the surroundings
};

//! The largest spot that may be a LED
struct Limits
{
	int area = kMaxArea, side = kMaxSide;
};

//! The k-th smallest of n bytes (k from 0), by counting: what std::nth_element gives, faster on the headset (2026-12-20:
//! the two medians of each tile took 19 % of the optical thread). count: 256 zeros, left so.
inline int KthByCount(const uint8_t *v, int n, int k, uint16_t count[256])
{
	for (int i = 0; i < n; i++)
		count[v[i]]++;
	int at = 0, seen = 0;
	for (; at < 255; at++)
		if ((seen += count[at]) > k)
			break;
	for (int i = 0; i < n; i++)
		count[v[i]] = 0;
	return at;
}

//! The median of n bytes (the (n/2)-th smallest) and their median absolute deviation from it, as two KthByCount give
//! them (v is overwritten). Most tiles are even: more than half the samples within 1 of the median, so the deviation is 0
//! or 1, read from the first count without a second one.
inline void MedianSpread(uint8_t *v, int n, uint16_t count[256], int &median, int &spread)
{
	const int k = n / 2;
	for (int i = 0; i < n; i++)
		count[v[i]]++;
	int at = 0, seen = 0;
	for (; at < 255; at++)
		if ((seen += count[at]) > k)
			break;
	const int same = count[at], near = same + (at > 0 ? count[at - 1] : 0) + (at < 255 ? count[at + 1] : 0);
	for (int i = 0; i < n; i++)
		count[v[i]] = 0;
	median = at;
	if (near > k) {
		spread = same > k ? 0 : 1;
		return;
	}
	for (int i = 0; i < n; i++)
		v[i] = (uint8_t)abs(v[i] - at);
	spread = KthByCount(v, n, k, count);
}

//! Finds the blobs of one 8-bit image at a time; keeps its buffers from one to the next
class Finder
{
public:
	void Find(const uint8_t *img, int w, int h, int stride, std::vector<Blob> &out, const Limits &most = Limits())
	{
		out.clear();
		// the surroundings: the median of each tile, a few samples of it
		const int tw = (w + kTile - 1) / kTile, th = (h + kTile - 1) / kTile;
		bg.assign((size_t)tw * th, 0);
		over.assign((size_t)tw * th, kContrast);
		uint8_t s[kTile * kTile / 16];
		for (int ty = 0; ty < th; ty++)
			for (int tx = 0; tx < tw; tx++) {
				int n = 0;
				for (int y = ty * kTile + 2; y < std::min(h, (ty + 1) * kTile); y += 4)
					for (int x = tx * kTile + 2; x < std::min(w, (tx + 1) * kTile); x += 4)
						s[n++] = img[(size_t)y * stride + x];
				if (n) {
					int m, spread;
					MedianSpread(s, n, count, m, spread);
					bg[(size_t)ty * tw + tx] = m;
					// the median deviation is 0.67 of the standard one; half a DN for its rounding
					over[(size_t)ty * tw + tx] = std::max(kContrast, (int)(kNoise * 1.48 * (spread + 0.5)));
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
				const int x1 = std::min(w, (tx + 1) * kTile), tile = (y / kTile) * tw + tx, thr = std::min(255, bg[tile] + over[tile]);
				for (int x = tx * kTile; x < x1;) {
					const int e = std::min(x1, x + 16);
					uint8_t m = 0; // 16 dark pixels at a time: the frames are black but for the LEDs
#if defined(__aarch64__)
					if (e - x == 16)
						m = vmaxvq_u8(vld1q_u8(row + x)); // one instruction for the 16
					else
#endif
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
				const int tile = r.y / kTile * tw + x / kTile, b = bg[tile];
				const float v = (float)(std::max(1, row[x] - b - over[tile] + 1));
				a.sx += v * x, a.sy += v * r.y, a.sw += v;
				a.area++;
				if (row[x] > a.peak)
					a.peak = row[x], a.bg = b;
			}
			a.x0 = std::min(a.x0, r.x0), a.x1 = std::max(a.x1, r.x1), a.y0 = std::min(a.y0, r.y), a.y1 = std::max(a.y1, r.y);
		}
		for (const Acc &a : acc)
			if (a.area >= 2 && a.area <= most.area && a.x1 - a.x0 < most.side && a.y1 - a.y0 < most.side) {
				const int around = Around(img, w, h, stride, a);
				if (a.peak - around >= kContrast)
					out.push_back({(float)(a.sx / a.sw), (float)(a.sy / a.sw), a.area, a.peak - a.bg});
			}
		if ((int)out.size() > kMaxBlobs) {
			std::nth_element(out.begin(), out.begin() + kMaxBlobs, out.end(),
			                 [](const Blob &a, const Blob &b) { return a.amplitude > b.amplitude; });
			out.resize(kMaxBlobs);
		}
	}

private:
	static constexpr int kTile = 32;
	uint16_t count[256] = {};
	struct Run
	{
		int y, x0, x1, label;
	};
	struct Acc
	{
		double sx = 0, sy = 0, sw = 0;
		int area = 0, peak = 0, bg = 0, x0 = 1 << 20, x1 = -1, y0 = 1 << 20, y1 = -1;
	};
	//! The brightest but one of 8 pixels around a spot, 2 px outside it: an edge, a glow, a texture is bright on some
	//! side, a LED on none (but for a neighbouring one)
	static int Around(const uint8_t *img, int w, int h, int stride, const Acc &a)
	{
		const int x[3] = {std::max(0, a.x0 - 3), (a.x0 + a.x1) / 2, std::min(w - 1, a.x1 + 3)};
		const int y[3] = {std::max(0, a.y0 - 3), (a.y0 + a.y1) / 2, std::min(h - 1, a.y1 + 3)};
		int first = 0, second = 0;
		for (int i = 0; i < 9; i++) {
			if (i == 4)
				continue;
			const int v = img[(size_t)y[i / 3] * stride + x[i % 3]];
			if (v > first)
				second = first, first = v;
			else if (v > second)
				second = v;
		}
		return second;
	}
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
	std::vector<int> bg, over, parent;
	std::vector<Run> runs;
	std::vector<Acc> acc;
};

} // namespace q1blobs
