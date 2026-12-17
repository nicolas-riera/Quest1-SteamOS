// The four cameras' meshes (an inverse distance per vertex, ../steamvr-quest1/camera_views.h) made into one soft surface around the
// head, for roomview_gpu.h; each camera's mesh then takes its distances from that surface.
//
// Soft: the depth is 2 degrees a vertex and often wrong by a vertex or two at the edge of things; fingers are thinner than that.
// Whatever cuts the cameras' pictures along such a depth makes holes in hands and leaves pieces of them on the desk (user, worn, three
// times, 2026-12-17; docs/passthrough.md, "One soft surface"). So nothing is cut. Near things are made wider than they are: the
// picture of a hand lies whole, with a margin, on a part of the surface that has the hand's distance, and goes over to what is behind
// it around that. What a wrong depth does then is to bend the room a bit beside a hand, not to break the hand.
//
// One: each eye's picture is made of the four cameras, and two of their seams cross the middle of it (the bottom cameras look out and
// down, the top ones up). With a soft surface of each camera's own, two cameras put a thing at two places there, and as the head
// turned that changed from picture to picture: "jelly", "the middle of the view is strange", and the same at the top where the top
// cameras take over (user, worn, 2026-12-17). One surface puts a point at one place for all four.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>

#include "../steamvr-quest1/fast_atan2.h"
#include "../steamvr-quest1/quest1_camera_ring.h"

class HeadSurface
{
public:
	static const int kCols = Q1CAM_VIEW_COLS, kRows = Q1CAM_VIEW_ROWS, kVerts = kCols * kRows;
	static const int kSize = 96;               //!< the surface's cells each way, around the head
	static constexpr float kCell = 0.034f;     //!< radians a cell (as a camera's vertex), equidistant around straight ahead (-z)
	struct Params
	{
		int speck = 1;         //!< a near thing at most twice this many cells wide is a wrong match, not a thing
		int margin = 1;        //!< cells around a near thing that get its distance too: the depth's outline may be that much inside
		int ramp = 4;          //!< and then twice this many to go over to the distance behind it: a camera 8 cm from the eye sees a hand 30 cm
		                       //!< away 9 degrees off the wall behind it, and a steeper surface folds over itself
		float nearer = 0.7f;   //!< the share of a change taken each picture, when something comes nearer
		float farther = 0.25f; //!< and when it goes: what is seen of a moving hand keeps the hand's distance, and the depth's noise is not seen
		float room = 1 / 3.0f; //!< where no camera says anything (1 / m)
		float edge = 0.4f;     //!< the widened surface is taken where it is this much nearer (relative) than the depth, fully from twice that:
		                       //!< beside a near thing (a hand is 2 to 4 times nearer than the wall). Elsewhere the depth as it is: widened
		                       //!< everywhere, a desk seen aslant came nearer by its slope over 5 cells, two cameras put it at two places,
		                       //!< and at their seams the picture jumped as the head turned. A surface seen at 75 degrees changes by 40 %
		                       //!< over 5 cells
	};

	//! dir: each camera's kVerts unit directions (device frame, x right, y up, -z ahead; 0 0 0: not drawn); pos: their centres
	void Configure(const float (*const dir[4])[3], const float pos[4][3])
	{
		for (int c = 0; c < 4; c++) {
			memcpy(dir_[c], dir[c], sizeof(dir_[c]));
			memcpy(pos_[c], pos[c], sizeof(pos_[c]));
			for (int i = 0; i < kVerts; i++) {
				range_[c][i] = 3, out_[c][i] = (uint16_t)(Q1CAM_VIEW_SCALE * p_.room);
				// more than 83 degrees from straight ahead no eye sees (their pictures show 70 at most): not worked on, the room's
				// distance (the vertices are 80 % of the work)
				if (dir_[c][i][2] > -0.12f)
					dir_[c][i][0] = dir_[c][i][1] = dir_[c][i][2] = 0;
			}
		}
		for (int y = 0; y < kSize; y++) // each cell's direction, for Turn
			for (int x = 0; x < kSize; x++) {
				const float u = (x - (kSize - 1) * 0.5f) * kCell, v = ((kSize - 1) * 0.5f - y) * kCell, th = sqrtf(u * u + v * v);
				const float s = th > 1e-6f ? sinf(th) / th : 1;
				float *d = cell_[y * kSize + x];
				d[0] = u * s, d[1] = v * s, d[2] = -cosf(th);
			}
		first_ = true;
	}

	//! vertex: each camera's inverse distances (1 / Q1CAM_VIEW_SCALE per metre; null: not there). turn: row-major 3 x 3, this
	//! picture's head frame -> the last one's (null: the same). from: the head frame of the pictures that the depth was made from
	//! -> this picture's (null: the same). Then Vertices(c) are the surface's, in the same unit.
	//! The depth is often a picture late on the headset (18 a second for 28 pictures, 2026-12-17), and taken as it was, it put what
	//! was at a place a moment ago where the head had turned since: as the head turned the room wobbled, the most where two cameras
	//! meet, in the middle of each eye's picture (user, worn: "jelly", "it is empty in the middle of the left eye when I turn right").
	void Build(const uint16_t *const vertex[4], const float *turn, const float *from = nullptr)
	{
		const bool turned = turn && !first_ && turn[0] + turn[4] + turn[8] < 3 - 1e-5f; // by more than a fifth of a degree
		// the same depth as last time (the driver makes 18 a second for 28 pictures): only turned with the head, if it turned
		bool same = !first_;
		for (int c = 0; c < 4 && same; c++)
			same = vertex[c] ? had_[c] && !memcmp(last_[c], vertex[c], sizeof(last_[c])) : !had_[c];
		if (same && settled_) {
			if (turned) {
				Turn(turn);
				for (int c = 0; c < 4; c++)
					Cast(c);
			}
			return;
		}
		if (same) { // still on its way to it
			if (turned)
				Turn(turn);
			Follow();
			return;
		}
		for (int c = 0; c < 4; c++)
			if ((had_[c] = vertex[c] != nullptr))
				memcpy(last_[c], vertex[c], sizeof(last_[c]));
		Splat(vertex, from);
		Extreme<false>(p_.speck), Extreme<true>(p_.speck);
		memcpy(base_, z_, sizeof(z_));
		Extreme<true>(p_.margin + p_.ramp);
		const int a = (p_.ramp + 1) / 2; // two means, together as wide as the ramp: smooth at both ends
		Mean(a), Mean(p_.ramp - a);
		for (int i = 0; i < kSize * kSize; i++) { // the widened surface beside near things, going over to the depth as it is
			const float w = std::max(0.0f, std::min(1.0f, (z_[i] / base_[i] - 1 - p_.edge) / p_.edge));
			z_[i] = base_[i] + w * (z_[i] - base_[i]);
		}
		if (turned)
			Turn(turn, false);
		Follow();
	}
	const uint16_t *Vertices(int c) const { return out_[c]; }
	//! the surface's inverse distance (1 / m) in a direction from the head (device frame), between its cells
	float At(const float d[3]) const { return Sample(kept_, d); }
	void Reset() { first_ = true, had_[0] = had_[1] = had_[2] = had_[3] = false; }
	Params &Settings() { return p_; }

private:
	// a map's value in a direction from the head, between its cells
	static float Sample(const float *map, const float d[3])
	{
		float x, y;
		Cell(d, x, y);
		x = std::max(0.0f, std::min(kSize - 1.001f, x)), y = std::max(0.0f, std::min(kSize - 1.001f, y));
		const int ix = (int)x, iy = (int)y;
		const float fx = x - ix, fy = y - iy, *k = &map[iy * kSize + ix];
		return (k[0] * (1 - fx) + k[1] * fx) * (1 - fy) + (k[kSize] * (1 - fx) + k[kSize + 1] * fx) * fy;
	}
	Params p_;
	float dir_[4][kVerts][3], pos_[4][3], range_[4][kVerts], cell_[kSize * kSize][3];
	float z_[kSize * kSize], t_[kSize * kSize], u_[kSize * kSize], n_[kSize * kSize], w_[kSize * kSize], base_[kSize * kSize], kept_[kSize * kSize] = {};
	uint16_t out_[4][kVerts], last_[4][kVerts];
	bool had_[4] = {}, settled_ = false;
	bool first_ = true;

	// a direction from the head -> its cell (x right, y down), continuous
	static void Cell(const float d[3], float &x, float &y)
	{
		const float side = sqrtf(d[0] * d[0] + d[1] * d[1]), th = FastAtan2(side, -d[2]), k = side > 1e-6f ? th / side / kCell : 0;
		x = (kSize - 1) * 0.5f + d[0] * k, y = (kSize - 1) * 0.5f - d[1] * k;
	}

	// z_: the nearest of what the cameras see in each cell; the cells that none sees from what is around
	void Splat(const uint16_t *const vertex[4], const float *m)
	{
		std::fill(z_, z_ + kSize * kSize, 0.0f);
		// the bottom cameras first (0 and 2: their depth is measured by the pair, pixel by pixel); the top ones only where those see
		// nothing, as their own is the coarse grid's
		for (int k = 0; k < 4; k++) {
			const int c = k < 2 ? k * 2 : (k - 2) * 2 + 1;
			if (k == 2)
				memcpy(t_, z_, sizeof(z_));
			if (!vertex[c])
				continue;
			for (int i = 0; i < kVerts; i++) {
				const float *d = dir_[c][i];
				if (!vertex[c][i] || (d[0] == 0 && d[1] == 0 && d[2] == 0) || (k >= 2 && ((i % kCols) & 1 || (i / kCols) & 1)))
					continue; // (the top cameras every other vertex each way: theirs is the coarse grid's depth)
				const float r = Q1CAM_VIEW_SCALE / vertex[c][i], q[3] = {pos_[c][0] + d[0] * r, pos_[c][1] + d[1] * r, pos_[c][2] + d[2] * r};
				const float p[3] = {m ? m[0] * q[0] + m[1] * q[1] + m[2] * q[2] : q[0], m ? m[3] * q[0] + m[4] * q[1] + m[5] * q[2] : q[1],
				                    m ? m[6] * q[0] + m[7] * q[1] + m[8] * q[2] : q[2]};
				const float len = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
				float x, y;
				Cell(p, x, y);
				const int ix = (int)(x + 0.5f), iy = (int)(y + 0.5f);
				if (ix >= 0 && iy >= 0 && ix < kSize && iy < kSize && (k < 2 || !Near(ix, iy)))
					z_[iy * kSize + ix] = std::max(z_[iy * kSize + ix], 1 / len);
			}
		}
		// the gaps between the cameras' vertices: the mean of what is around, twice (sums over 3 x 3, a row and a column at a time)
		for (int pass = 0; pass < 2; pass++) {
			for (int i = 0; i < kSize * kSize; i++)
				n_[i] = z_[i] > 0 ? 1.0f : 0.0f;
			Box(z_, t_), Box(n_, u_);
			for (int i = 0; i < kSize * kSize; i++)
				z_[i] = z_[i] > 0 || u_[i] < 0.5f ? z_[i] : t_[i] / u_[i];
		}
		// what none of them sees: the nearest along the row, then along the column (a ring at a time took 3 ms of the 5)
		for (int y = 0; y < kSize; y++) {
			float *o = &z_[y * kSize];
			int last = -1;
			for (int x = 0; x < kSize; x++)
				if (o[x] > 0) {
					for (int k = last < 0 ? 0 : (last + x + 1) / 2; k < x; k++)
						o[k] = o[x];
					for (int k = last + 1; last >= 0 && k < (last + x + 1) / 2; k++)
						o[k] = o[last];
					last = x;
				}
			for (int k = last + 1; last >= 0 && k < kSize; k++)
				o[k] = o[last];
		}
		for (int x = 0; x < kSize; x++) {
			int last = -1;
			for (int y = 0; y < kSize; y++)
				if (z_[y * kSize + x] > 0) {
					for (int k = last < 0 ? 0 : (last + y + 1) / 2; k < y; k++)
						z_[k * kSize + x] = z_[y * kSize + x];
					for (int k = last + 1; last >= 0 && k < (last + y + 1) / 2; k++)
						z_[k * kSize + x] = z_[last * kSize + x];
					last = y;
				}
			for (int k = last < 0 ? 0 : last + 1; k < kSize; k++)
				z_[k * kSize + x] = last < 0 ? p_.room : z_[last * kSize + x];
		}
	}

	// o: the sum of v over the 3 x 3 cells around each (w_: scratch)
	void Box(const float *v, float *o)
	{
		for (int y = 0; y < kSize; y++) {
			const float *q = &v[y * kSize];
			float *w = &w_[y * kSize];
			w[0] = q[0] + q[1], w[kSize - 1] = q[kSize - 1] + q[kSize - 2];
			for (int x = 1; x + 1 < kSize; x++)
				w[x] = q[x - 1] + q[x] + q[x + 1];
		}
		for (int y = 0; y < kSize; y++) {
			const float *b = &w_[y * kSize], *a = y ? b - kSize : nullptr, *c = y + 1 < kSize ? b + kSize : nullptr;
			float *d = &o[y * kSize];
			for (int x = 0; x < kSize; x++)
				d[x] = b[x] + (a ? a[x] : 0) + (c ? c[x] : 0);
		}
	}

	// whether a bottom camera said something in or next to a cell (t_: what they said)
	bool Near(int x, int y) const
	{
		for (int v = std::max(0, y - 1); v <= std::min(kSize - 1, y + 1); v++)
			for (int u = std::max(0, x - 1); u <= std::min(kSize - 1, x + 1); u++)
				if (t_[v * kSize + u] > 0)
					return true;
		return false;
	}

	// kept_ a step nearer to z_, and the cameras' vertices from it
	void Follow()
	{
		float most = 0;
		for (int i = 0; i < kSize * kSize; i++) {
			const float d = z_[i] - kept_[i];
			kept_[i] += first_ ? d : d * (d > 0 ? p_.nearer : p_.farther);
			most = std::max(most, fabsf(d) / z_[i]);
		}
		settled_ = first_ || most < 0.01f;
		first_ = false;
		for (int c = 0; c < 4; c++)
			Cast(c);
	}

	// kept_ (and z_, the depth it goes to, unless that is new) in the last picture's head frame -> this one's
	void Turn(const float *m, bool depthToo = true)
	{
		for (float *map : {kept_, depthToo ? z_ : nullptr}) {
			if (!map)
				continue;
			for (int i = 0; i < kSize * kSize; i++) {
				const float *d = cell_[i];
				const float e[3] = {m[0] * d[0] + m[1] * d[1] + m[2] * d[2], m[3] * d[0] + m[4] * d[1] + m[5] * d[2], m[6] * d[0] + m[7] * d[1] + m[8] * d[2]};
				t_[i] = Sample(map, e);
			}
			memcpy(map, t_, sizeof(t_));
		}
	}

	// each of camera c's vertices: where its ray meets the surface (from where it met it the last time). Exactly every other vertex each
	// way, between them the mean of the inverse distances around: the surface is smooth at that scale (4 times less work: these
	// were 2 ms of the 4 a picture on the headset)
	void Cast(int c)
	{
		for (int y = 0; y < kRows; y += 2)
			for (int x = 0; x < kCols; x += 2)
				Exact(c, y * kCols + x);
		for (int y = 0; y < kRows; y++)
			for (int x = (y & 1) ? 0 : 1; x < kCols; x += (y & 1) ? 1 : 2) {
				const int i = y * kCols + x, x0 = x & ~1, y0 = y & ~1, x1 = std::min(kCols - 1, x0 + 2), y1 = std::min(kRows - 1, y0 + 2);
				const int k[4] = {y0 * kCols + x0, y0 * kCols + x1, y1 * kCols + x0, y1 * kCols + x1};
				bool all = true;
				for (int j : k)
					all = all && !(dir_[c][j][0] == 0 && dir_[c][j][1] == 0 && dir_[c][j][2] == 0);
				if (!all) {
					Exact(c, i);
					continue;
				}
				const float fx = (x - x0) * 0.5f, fy = (y - y0) * 0.5f;
				const float v = (out_[c][k[0]] * (1 - fx) + out_[c][k[1]] * fx) * (1 - fy) + (out_[c][k[2]] * (1 - fx) + out_[c][k[3]] * fx) * fy;
				out_[c][i] = (uint16_t)(v + 0.5f);
			}
	}
	void Exact(int c, int i)
	{
		const float *d = dir_[c][i];
		float &r = range_[c][i];
		if (d[0] == 0 && d[1] == 0 && d[2] == 0)
			return;
		for (int it = 0; it < 3; it++) { // from where it met it the last time: mostly one step
			const float p[3] = {pos_[c][0] + d[0] * r, pos_[c][1] + d[1] * r, pos_[c][2] + d[2] * r};
			const float len = sqrtf(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]), to = 1 / std::max(At(p), 1 / 30.0f) - len;
			r = std::max(0.1f, std::min(30.0f, r + to));
			if (fabsf(to) < 0.02f * len)
				break;
		}
		out_[c][i] = (uint16_t)std::min(65535.0f, Q1CAM_VIEW_SCALE / r + 0.5f);
	}

	// each value -> the most (or the least) within r cells each way
	template <bool kMost>
	void Extreme(int r)
	{
		const auto of = [](float a, float b) { return kMost ? (a > b ? a : b) : (a < b ? a : b); };
		for (; r > 0; r--) {
			for (int y = 0; y < kSize; y++) {
				const float *q = &z_[y * kSize];
				float *o = &t_[y * kSize];
				o[0] = of(q[0], q[1]), o[kSize - 1] = of(q[kSize - 1], q[kSize - 2]);
				for (int x = 1; x + 1 < kSize; x++)
					o[x] = of(q[x], of(q[x - 1], q[x + 1]));
			}
			for (int y = 0; y < kSize; y++) {
				const float *b = &t_[y * kSize], *a = y ? b - kSize : b, *c = y + 1 < kSize ? b + kSize : b;
				for (int x = 0; x < kSize; x++)
					z_[y * kSize + x] = of(b[x], of(a[x], c[x]));
			}
		}
	}

	// the mean over 2 r + 1 cells each way; past the edge the last ones
	void Mean(int r)
	{
		if (r < 1)
			return;
		const float k = 1.0f / (2 * r + 1);
		for (int y = 0; y < kSize; y++) {
			const float *q = &z_[y * kSize];
			float s = 0;
			for (int x = -r; x <= r; x++)
				s += q[std::max(0, x)];
			for (int x = 0; x < kSize; x++) {
				t_[y * kSize + x] = s * k;
				s += q[std::min(kSize - 1, x + r + 1)] - q[std::max(0, x - r)];
			}
		}
		for (int y = 0; y < kSize; y++) {
			float *o = &z_[y * kSize];
			std::fill(o, o + kSize, 0.0f);
			for (int v = y - r; v <= y + r; v++) {
				const float *q = &t_[std::max(0, std::min(kSize - 1, v)) * kSize];
				for (int x = 0; x < kSize; x++)
					o[x] += q[x] * k;
			}
		}
	}
};
