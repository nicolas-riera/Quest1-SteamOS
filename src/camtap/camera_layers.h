// A camera's mesh (an inverse distance per vertex, ../steamvr-quest1/camera_views.h) cut into two surfaces along the edges of
// things, for roomview_gpu.h. A vertex is 8 raw pixels, 2 degrees: a mesh that goes from a desk to the wall behind it within one
// cell has teeth of that size along the edge, and drags the picture across the gap (user, worn, 2026-12-17, the edges of a desk
// and of an arm). So the cells around an edge are drawn twice, with the near surface's distance and with the far one's, each
// carried on past the edge; which pixel belongs to which is decided in the fragment shader (roomview_warp.frag), from the
// camera's own picture. What was hidden behind the near one then is a hole for the other cameras, or `fill`.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <utility>
#include <vector>

#include "../steamvr-quest1/quest1_camera_ring.h"
#include "../steamvr-quest1/vertex_grays.h"

class CameraLayers
{
public:
	static const int kStep = Q1CAM_VIEW_STEP, kCols = Q1CAM_VIEW_COLS, kRows = Q1CAM_VIEW_ROWS, kVerts = kCols * kRows;
	struct Vertex
	{
		uint16_t hi, lo, inv; //!< inverse distances (1 / Q1CAM_VIEW_SCALE per metre): the near surface's, the far one's, the mesh's own
		uint16_t fill;        //!< the far surface's gray level (65535 = white), carried on under the near one
	};
	struct Params
	{
		float step = 0.35f; //!< a change of the inverse distance (1 / m) over two vertices that is an edge: the cameras, 6 to 11 cm
		                    //!< from the eyes, place it 1 or 2 degrees off
		float contrast = 0.05f; //!< and only near where the picture changes too, by this much over two vertices (root of the gray level,
		                        //!< 0..1): on a bare wall a stretched picture does not show, and the holes of a wrong cut do
		int reach = 5;      //!< vertices that the far surface goes on for, under the near one: at 45 cm, a hand hides 4 of them from a camera
		int over = 5;       //!< and the near one over the far one: as far as the depth may be off. (As far as the other: beside a hand
		                    //!< the edge of the desk under it was lost over 13 degrees, its vertices on the far side of one edge and the near side of the other)
		float mixed = 0.05f; //!< a vertex this much farther (relative) than the near surface beside it is on its way to the far one
	};

	//! ok: the vertices that the lens reaches; lit: those where it lights the picture
	void Configure(const uint8_t *ok, const uint8_t *lit)
	{
		all_.clear(), cell_.clear(), dark_.clear();
		for (int y = 0; y + 1 < kRows; y++)
			for (int x = 0; x + 1 < kCols; x++) {
				const int a = y * kCols + x, b = a + kCols;
				if (!ok[a] || !ok[a + 1] || !ok[b] || !ok[b + 1])
					continue;
				cell_.push_back(a);
				all_.resize(all_.size() + 6);
				Cell(&all_[all_.size() - 6], a);
			}
		// past the lens's edge the picture is black, which is no edge of a thing: the gray of the nearest vertex that is lit
		std::vector<int> to(kVerts, -1), queue;
		for (int i = 0; i < kVerts; i++)
			if (lit[i])
				to[i] = i, queue.push_back(i);
		for (size_t q = 0; q < queue.size(); q++) {
			const int i = queue[q], x = i % kCols, y = i / kCols;
			for (int j : {x ? i - 1 : -1, x + 1 < kCols ? i + 1 : -1, y ? i - kCols : -1, y + 1 < kRows ? i + kCols : -1})
				if (j >= 0 && to[j] < 0)
					to[j] = to[i], queue.push_back(j), dark_.push_back({j, to[i]});
		}
	}

	//! vertex: kVerts inverse distances (camera_views.h); img: the raw picture (null = the one before)
	void Build(const uint16_t *vertex, const uint8_t *img)
	{
		const int n = kVerts;
		for (int i = 0; i < n; i++)
			z_[i] = vertex[i] * (1 / (float)Q1CAM_VIEW_SCALE);
		if (img)
			Grays(img);
		for (int y = 1; y + 1 < kRows; y++) { // a vertex alone with its distance is a mistake
			const float *a = &z_[(y - 1) * kCols], *b = a + kCols, *c = b + kCols;
			float *o = &a_[y * kCols];
			for (int x = 1; x + 1 < kCols; x++) {
				const float lo = Min(Min(Min(a[x - 1], a[x]), Min(a[x + 1], b[x - 1])), Min(Min(b[x + 1], c[x - 1]), Min(c[x], c[x + 1])));
				const float hi = Max(Max(Max(a[x - 1], a[x]), Max(a[x + 1], b[x - 1])), Max(Max(b[x + 1], c[x - 1]), Max(c[x], c[x + 1])));
				o[x] = Max(lo, Min(hi, b[x]));
			}
		}
		for (int y = 1; y + 1 < kRows; y++)
			memcpy(&z_[y * kCols + 1], &a_[y * kCols + 1], (kCols - 2) * sizeof(float));
		Extremes(root_, root_, lo3_, hi3_);
		for (int i = 0; i < n; i++)
			line_[i] = hi3_[i] - lo3_[i] > p_.contrast;
		Widen(line_), Widen(line_); // the depth may place it that far off
		Extremes(z_, z_, lo3_, hi3_), Extremes(lo3_, hi3_, lo5_, hi5_);
		// the vertices near an edge: which side each is on, where that is clear
		int edges = 0;
		for (int i = 0; i < n; i++)
			edges += zone_[i] = (hi3_[i] - lo3_[i] > p_.step) & line_[i];
		for (int k = 0; edges && k < p_.reach; k++)
			Widen(zone_);
		memset(state_, 0, sizeof(state_));
		memcpy(hi_, z_, sizeof(z_)), memcpy(lo_, z_, sizeof(z_)), memcpy(fill_, gray_, sizeof(gray_));
		list_.clear();
		for (int i = 0; edges && i < n; i++) {
			if (!zone_[i])
				continue;
			list_.push_back(i);
			const bool close = hi3_[i] - lo3_[i] > p_.step;
			const float h = close ? hi3_[i] : hi5_[i], l = close ? lo3_[i] : lo5_[i];
			if (h - l <= p_.step)
				continue;
			const float c = (z_[i] - l) / (h - l);
			state_[i] = c > 0.65f ? kHi : c < 0.35f || Surface(i) ? kLo : 0;
			state_[i] |= kEdge;
			// right at the edge the mesh is on its way from one surface to the other: each surface is as it is beside that
			if (close && state_[i] & kHi && h - z_[i] > p_.mixed * h)
				hi_[i] = h;
			if (close && state_[i] & kLo && !Surface(i))
				lo_[i] = l;
		}
		// outwards from there: the others are on the side they look like, and each surface goes on where it is not seen
		for (int pass = 0; pass <= p_.reach && !list_.empty(); pass++) {
			memcpy(now_, state_, sizeof(state_)), memcpy(around_, state_, sizeof(state_));
			Widen(around_); // which surfaces the neighbours know
			size_t left = 0;
			for (const int i : list_) {
				if ((now_[i] & (kHi | kLo)) == (kHi | kLo))
					continue;
				list_[left++] = i;
				if (!(around_[i] & ~now_[i] & (kHi | kLo)))
					continue;
				const int x = i % kCols, y = i / kCols;
				float h = 0, l = 0, g = 0;
				int nh = 0, nl = 0;
				for (int v = std::max(0, y - 1); v <= std::min(kRows - 1, y + 1); v++)
					for (int u = std::max(0, x - 1); u <= std::min(kCols - 1, x + 1); u++) {
						const int j = v * kCols + u;
						if (now_[j] & kHi)
							h += hi_[j], nh++;
						if (now_[j] & kLo)
							l += lo_[j], g += fill_[j], nl++;
					}
				if (!(now_[i] & kHi) && nh) {
					h /= nh;
					const bool other = (now_[i] & (kEdge | kLo)) || fabsf(h - z_[i]) > 0.7f * p_.step;
					if (other && pass < p_.over)
						hi_[i] = std::max(h, z_[i]);
					if (!other || pass < p_.over)
						state_[i] |= kHi;
				}
				if (!(now_[i] & kLo) && nl) {
					l /= nl;
					if ((now_[i] & kEdge) || fabsf(l - z_[i]) > 0.7f * p_.step || (now_[i] & kHi))
						lo_[i] = std::min(l, z_[i]), fill_[i] = g / nl;
					state_[i] |= kLo;
				}
			}
			list_.resize(left);
		}
		for (int i = 0; edges && i < n; i++)
			if ((state_[i] & (kHi | kLo)) != (kHi | kLo))
				zone_[i] = 0, hi_[i] = lo_[i] = z_[i];
		// the cells with two surfaces; where they meet those with one, the surface that is seen there must be the mesh's own
		if (edges) {
			memset(around_, 0, sizeof(around_));
			for (const int a : cell_)
				if (!(two_[a] = Two(a)))
					around_[a] = around_[a + 1] = around_[a + kCols] = around_[a + kCols + 1] = 1;
			for (int i = 0; i < n; i++)
				if (around_[i])
					(hi_[i] - z_[i] < z_[i] - lo_[i] ? hi_[i] : lo_[i]) = z_[i];
		}
		for (int i = 0; i < n; i++) {
			out_[i].hi = Pack(hi_[i]), out_[i].lo = Pack(lo_[i]);
			out_[i].inv = Pack(z_[i]), out_[i].fill = (uint16_t)(int)(fill_[i] * 257);
		}
		for (int i = 0; i < n; i++) {
			const uint32_t inv = Pack(z_[i]), gray = (uint32_t)(int)(root_[i] * 255 + 0.5f);
			const uint32_t h = out_[i].hi, l = out_[i].lo;
			dist_[i] = h >> 8 | (h & 255) << 8 | (l >> 8) << 16 | (l & 255) << 24;
			texel_[i] = inv >> 8 | (inv & 255) << 8 | gray << 16 | 0xFF000000u;
		}
		if (!edges) {
			whole_ = all_, split_.clear();
			return;
		}
		whole_.resize(all_.size()), split_.resize(all_.size());
		uint16_t *one = whole_.data(), *twice = split_.data();
		for (const int a : cell_) {
			uint16_t *&o = two_[a] ? twice : one;
			Cell(o, a), o += 6;
		}
		whole_.resize(one - whole_.data()), split_.resize(twice - split_.data());
	}
	const Vertex *Vertices() const { return out_; }
	//! RGBA8: the inverse distance (high byte, low byte) and the root of the gray level at each vertex, for the shader's vote
	const uint32_t *Texels() const { return texel_; }
	//! RGBA8: the two surfaces' inverse distances there (near: high, low byte; far: high, low byte)
	const uint32_t *Distances() const { return dist_; }
	//! triangles of the cells with one surface, and with two
	const std::vector<uint16_t> &Whole() const { return whole_; }
	const std::vector<uint16_t> &Split() const { return split_; }
	const std::vector<uint16_t> &All() const { return all_; } //!< and of all of them
	Params &Settings() { return p_; }

private:
	enum : uint8_t { kHi = 1, kLo = 2, kEdge = 4 }; //!< the near surface's distance is known there, the far one's; beside an edge
	Params p_;
	// (plain arrays, or the compiler does one vertex at a time: 0.75 ms a camera on a big core instead of 0.5)
	float z_[kVerts], gray_[kVerts] = {}, root_[kVerts] = {}, hi_[kVerts], lo_[kVerts], fill_[kVerts];
	float lo3_[kVerts], hi3_[kVerts], lo5_[kVerts], hi5_[kVerts], a_[kVerts], b_[kVerts];
	uint8_t line_[kVerts], zone_[kVerts], state_[kVerts], now_[kVerts], around_[kVerts], wide_[kVerts], two_[kVerts];
	uint32_t texel_[kVerts], dist_[kVerts];
	Vertex out_[kVerts];
	std::vector<int> list_, cell_;
	std::vector<std::pair<int, int>> dark_;
	std::vector<uint16_t> whole_, split_, all_;

	bool Two(int a) const
	{
		const int b = a + kCols;
		return zone_[a] && zone_[a + 1] && zone_[b] && zone_[b + 1] &&
		       Max(Max(hi_[a] - lo_[a], hi_[a + 1] - lo_[a + 1]), Max(hi_[b] - lo_[b], hi_[b + 1] - lo_[b + 1])) > 0.5f * p_.step;
	}

	// between the two: a surface of its own (a desk between a hand and the wall) or the mesh on its way from one to the other
	bool Surface(int i) const
	{
		const int x = i % kCols, y = i / kCols;
		int same = 0;
		for (int v = std::max(0, y - 1); v <= std::min(kRows - 1, y + 1); v++)
			for (int u = std::max(0, x - 1); u <= std::min(kCols - 1, x + 1); u++)
				same += fabsf(z_[v * kCols + u] - z_[i]) < 0.1f * z_[i];
		return same >= 5; // itself included
	}

	static void Cell(uint16_t *o, int a)
	{
		const uint16_t i = (uint16_t)a, b = (uint16_t)(a + kCols);
		o[0] = i, o[1] = i + 1, o[2] = b, o[3] = i + 1, o[4] = b + 1, o[5] = b;
	}

	static uint16_t Pack(float inv) { return (uint16_t)(int)Min(65535.0f, inv * (float)Q1CAM_VIEW_SCALE + 0.5f); }
	static inline float Min(float a, float b) { return a < b ? a : b; }
	static inline float Max(float a, float b) { return a > b ? a : b; }

	void Grays(const uint8_t *img)
	{
		VertexGrays(img, gray_);
		for (int i = 0; i < kVerts; i++)
			root_[i] = sqrtf(gray_[i] * (1 / 255.0f));
		for (const auto &d : dark_)
			gray_[d.first] = gray_[d.second], root_[d.first] = root_[d.second];
	}
	// the lowest of lo and the highest of hi over 3 x 3
	void Extremes(const float *lo, const float *hi, float *l, float *h)
	{
		for (int y = 0; y < kRows; y++) {
			const int a = (y ? y - 1 : y) * kCols, b = y * kCols, c = (y + 1 < kRows ? y + 1 : y) * kCols;
			for (int x = 0; x < kCols; x++)
				a_[b + x] = Min(lo[b + x], Min(lo[a + x], lo[c + x]));
			for (int x = 0; x < kCols; x++)
				b_[b + x] = Max(hi[b + x], Max(hi[a + x], hi[c + x]));
		}
		for (int y = 0; y < kRows; y++) {
			const float *p = &a_[y * kCols], *q = &b_[y * kCols];
			float *o = &l[y * kCols], *r = &h[y * kCols];
			o[0] = Min(p[0], p[1]), r[0] = Max(q[0], q[1]);
			o[kCols - 1] = Min(p[kCols - 1], p[kCols - 2]), r[kCols - 1] = Max(q[kCols - 1], q[kCols - 2]);
			for (int x = 1; x + 1 < kCols; x++)
				o[x] = Min(p[x], Min(p[x - 1], p[x + 1]));
			for (int x = 1; x + 1 < kCols; x++)
				r[x] = Max(q[x], Max(q[x - 1], q[x + 1]));
		}
	}
	void Widen(uint8_t *m)
	{
		for (int y = 0; y < kRows; y++) {
			const uint8_t *b = &m[y * kCols], *a = y ? b - kCols : b, *c = y + 1 < kRows ? b + kCols : b;
			for (int x = 0; x < kCols; x++)
				wide_[y * kCols + x] = a[x] | b[x] | c[x];
		}
		for (int y = 0; y < kRows; y++) {
			const uint8_t *b = &wide_[y * kCols];
			uint8_t *o = &m[y * kCols];
			o[0] = b[0] | b[1], o[kCols - 1] = b[kCols - 1] | b[kCols - 2];
			for (int x = 1; x + 1 < kCols; x++)
				o[x] = b[x - 1] | b[x] | b[x + 1];
		}
	}
};
