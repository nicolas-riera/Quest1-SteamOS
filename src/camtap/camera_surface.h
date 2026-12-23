// The four cameras' meshes (an inverse distance per vertex, ../steamvr-quest1/camera_views.h) made into one soft surface around the
// head, for roomview_gpu.h; each camera's mesh then takes its distances from that surface.
//
// Soft: the depth is 2 degrees a vertex and often wrong by a vertex or two at the edge of things; fingers are thinner than that.
// Whatever cuts the cameras' pictures along such a depth makes holes in hands and leaves pieces of them on the desk (user, worn, three
// times, 2026-12-17; docs/passthrough.md, "One soft surface"). So nothing is cut. Near things are made a cell wider than they are: the
// picture of a hand lies whole, with a margin, on a part of the surface that has the hand's distance, and goes over to what is behind
// it around that, as steeply as it can without folding. What a wrong depth does then is to bend the room a bit beside a hand, not to
// break the hand.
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
#include <vector>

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
		int speck = 1;         //!< a near thing at most twice this many cells wide, and joined to nothing wider, is a wrong match, not a thing
		float edge = 0.4f;     //!< a cell beside one this much nearer (relative) gets its distance, fully from twice that: the depth's outline
		                       //!< may be a cell inside the thing's. A surface seen aslant does not come nearer by that much in a cell
		int reach = 2;         //!< things within arm's length get that many cells more: a moving finger is often not measured, and it lies then
		float within = 2;      //!< on the hand's distance all the same. Nearer than this (1 / m): from 60 cm on, a room's own furniture got it too
		                       //!< (passthrough_sim, model 5, 2026-12-23)
		float steepest = 0.4f; //!< and from there it goes over to what is behind by at most this much (1 / m) a cell. A camera b metres beside the
		                       //!< eye sees a point b times its inverse distance off (radians): where that changes faster than the direction
		                       //!< does, the surface folds over itself, and two neighbours are drawn the wrong way round. The other side's
		                       //!< cameras are 9 cm from an eye, its own 4: this is just past it for the first, half way for the second.
		                       //!< Until 2026-12-23 everything near was 5 cells wider, then smoothed over 4 each way, whatever its distance: that
		                       //!< alone put the room 0.9 degrees off with a perfect depth (passthrough_sim, model 4; docs/passthrough.md). A real surface is never as steep as this from
		                       //!< 9 cm up (1 / its distance a radian), so a desk stays as it is
		float nearer = 0.85f;  //!< the share of a change taken each picture, when something comes nearer
		float farther = 0.5f;  //!< and when it goes (0.25 until 2026-12-23: a hand taken away was seen for four pictures more),
		float calm = 0.12f;    //!< but of a small change, either way, this much: it is the depth's noise. Small: under
		float small = 0.1f, large = 0.4f; //!< the first of these (relative); from the second on it is something that moved. (With 0.25, 0.05 and
		                       //!< 0.25 the real cameras' picture moved twice as much with the head still, for nothing; 2026-12-23)
		float room = 1 / 3.0f; //!< where no camera says anything (1 / m)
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
		for (int c = 0; c < 4; c++) {
			const auto drawn = [&](int i) { return dir_[c][i][0] != 0 || dir_[c][i][1] != 0 || dir_[c][i][2] != 0; };
			splat_[c].clear(), exact_[c].clear(), between_[c].clear();
			for (int i = 0; i < kVerts; i++) {
				const int x = i % kCols, y = i / kCols, x0 = x & ~1, y0 = y & ~1, x1 = std::min(kCols - 1, x0 + 2), y1 = std::min(kRows - 1, y0 + 2);
				const bool even = x == x0 && y == y0;
				if (drawn(i) && (even || c % 2 == 0)) // (the top cameras, 1 and 3, every other vertex each way: theirs is the coarse grid's depth)
					splat_[c].push_back(i);
				const Between b{i, {y0 * kCols + x0, y0 * kCols + x1, y1 * kCols + x0, y1 * kCols + x1}, (x - x0) * 0.5f, (y - y0) * 0.5f};
				if (even || !(drawn(b.k[0]) && drawn(b.k[1]) && drawn(b.k[2]) && drawn(b.k[3]))) {
					if (drawn(i))
						exact_[c].push_back(i);
				} else
					between_[c].push_back(b);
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
		memcpy(base_, z_, sizeof(z_)); // no lone specks; a finger is as thin as one, but it is on a hand
		Extreme<false>(p_.speck), Extreme<true>(p_.speck);
		Rejoin(base_);
		memcpy(base_, z_, sizeof(z_)); // a cell around near things
		Extreme<true>(1);
		for (int i = 0; i < kSize * kSize; i++) {
			const float w = std::max(0.0f, std::min(1.0f, (z_[i] / base_[i] - 1 - p_.edge) / p_.edge));
			z_[i] = base_[i] + w * (z_[i] - base_[i]);
		}
		if (p_.reach > 0) {
			memcpy(base_, z_, sizeof(z_));
			for (float &v : z_)
				v = v > p_.within ? v : 0;
			Extreme<true>(p_.reach);
			for (int i = 0; i < kSize * kSize; i++)
				z_[i] = std::max(z_[i], base_[i]);
		}
		Slope(p_.steepest);
		Mean(1);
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
		Cell(d[0], d[1], d[2], x, y);
		return Value(map, x, y);
	}
	static float Value(const float *map, float x, float y)
	{
		x = std::max(0.0f, std::min(kSize - 1.001f, x)), y = std::max(0.0f, std::min(kSize - 1.001f, y));
		const int ix = (int)x, iy = (int)y;
		const float fx = x - ix, fy = y - iy, *k = &map[iy * kSize + ix];
		return (k[0] * (1 - fx) + k[1] * fx) * (1 - fy) + (k[kSize] * (1 - fx) + k[kSize + 1] * fx) * fy;
	}
	Params p_;
	float dir_[4][kVerts][3], pos_[4][3], range_[4][kVerts], cell_[kSize * kSize][3];
	float z_[kSize * kSize], t_[kSize * kSize], u_[kSize * kSize], n_[kSize * kSize], w_[kSize * kSize], base_[kSize * kSize], kept_[kSize * kSize] = {};
	uint16_t out_[4][kVerts], last_[4][kVerts];
	struct Between //!< a vertex between four others (Cast)
	{
		int at, k[4];
		float fx, fy;
	};
	std::vector<int> splat_[4], exact_[4]; //!< each camera's vertices that go into the surface, and those that Cast finds on it
	std::vector<Between> between_[4];
	int todo_[kVerts];
	float ax_[kVerts], ay_[kVerts], az_[kVerts], r_[kVerts], len_[kVerts], cx_[kSize * kSize], cy_[kSize * kSize];
	bool had_[4] = {}, settled_ = false;
	bool first_ = true;

	// a direction from the head -> its cell (x right, y down), continuous
	static void Cell(float dx, float dy, float dz, float &x, float &y)
	{
		const float side = sqrtf(dx * dx + dy * dy), k = FastAtan2(side, -dz) / (side + 1e-9f) * (1 / kCell);
		x = (kSize - 1) * 0.5f + dx * k, y = (kSize - 1) * 0.5f - dy * k;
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
			// the arithmetic in a loop of its own, so that it runs four at a time (the vertices one by one were two thirds of this class's time,
			// 2026-12-23)
			static const float same[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
			const float *t = m ? m : same;
			const int n = (int)splat_[c].size();
			for (int i = 0; i < n; i++) {
				const int v = splat_[c][i];
				const float r = Q1CAM_VIEW_SCALE / std::max<uint16_t>(1, vertex[c][v]); // (0, not there: 8 km away)
				ax_[i] = pos_[c][0] + dir_[c][v][0] * r, ay_[i] = pos_[c][1] + dir_[c][v][1] * r, az_[i] = pos_[c][2] + dir_[c][v][2] * r;
			}
			for (int i = 0; i < n; i++) {
				const float x = t[0] * ax_[i] + t[1] * ay_[i] + t[2] * az_[i], y = t[3] * ax_[i] + t[4] * ay_[i] + t[5] * az_[i], z = t[6] * ax_[i] + t[7] * ay_[i] + t[8] * az_[i];
				len_[i] = 1 / sqrtf(x * x + y * y + z * z);
				Cell(x, y, z, cx_[i], cy_[i]);
			}
			for (int i = 0; i < n; i++) {
				const int ix = (int)(cx_[i] + 0.5f), iy = (int)(cy_[i] + 0.5f);
				if (vertex[c][splat_[c][i]] && ix >= 0 && iy >= 0 && ix < kSize && iy < kSize && (k < 2 || !Near(ix, iy)))
					z_[iy * kSize + ix] = std::max(z_[iy * kSize + ix], len_[i]);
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
			const float d = z_[i] - kept_[i], much = fabsf(d) / std::max(z_[i], kept_[i]);
			const float moved = std::max(0.0f, std::min(1.0f, (much - p_.small) / (p_.large - p_.small)));
			kept_[i] += first_ ? d : d * (p_.calm + ((d > 0 ? p_.nearer : p_.farther) - p_.calm) * moved);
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
		for (int i = 0; i < kSize * kSize; i++) {
			const float *d = cell_[i];
			Cell(m[0] * d[0] + m[1] * d[1] + m[2] * d[2], m[3] * d[0] + m[4] * d[1] + m[5] * d[2], m[6] * d[0] + m[7] * d[1] + m[8] * d[2], cx_[i], cy_[i]);
		}
		for (float *map : {kept_, depthToo ? z_ : nullptr}) {
			if (!map)
				continue;
			for (int i = 0; i < kSize * kSize; i++)
				t_[i] = Value(map, cx_[i], cy_[i]);
			memcpy(map, t_, sizeof(t_));
		}
	}

	// each of camera c's vertices: where its ray meets the surface (from where it met it the last time). Exactly every other vertex each
	// way, between them the mean of the inverse distances around: the surface is smooth at that scale (4 times less work: these
	// were 2 ms of the 4 a picture on the headset)
	void Cast(int c)
	{
		int n = (int)exact_[c].size();
		std::copy(exact_[c].begin(), exact_[c].end(), todo_);
		for (int it = 0; it < 3 && n; it++) { // from where it met it the last time: mostly one step
			for (int i = 0; i < n; i++) {
				const int v = todo_[i];
				r_[i] = range_[c][v], ax_[i] = dir_[c][v][0], ay_[i] = dir_[c][v][1], az_[i] = dir_[c][v][2];
			}
			const float px = pos_[c][0], py = pos_[c][1], pz = pos_[c][2];
			for (int i = 0; i < n; i++) {
				const float x = px + ax_[i] * r_[i], y = py + ay_[i] * r_[i], z = pz + az_[i] * r_[i];
				len_[i] = sqrtf(x * x + y * y + z * z);
				Cell(x, y, z, cx_[i], cy_[i]);
			}
			int far = 0;
			for (int i = 0; i < n; i++) {
				const int v = todo_[i];
				const float to = 1 / std::max(Value(kept_, cx_[i], cy_[i]), 1 / 30.0f) - len_[i], r = std::max(0.1f, std::min(30.0f, r_[i] + to));
				range_[c][v] = r, out_[c][v] = (uint16_t)std::min(65535.0f, Q1CAM_VIEW_SCALE / r + 0.5f);
				if (fabsf(to) >= 0.02f * len_[i])
					todo_[far++] = v;
			}
			n = far;
		}
		for (const Between &b : between_[c]) {
			const uint16_t *o = out_[c];
			out_[c][b.at] = (uint16_t)((o[b.k[0]] * (1 - b.fx) + o[b.k[1]] * b.fx) * (1 - b.fy) + (o[b.k[2]] * (1 - b.fx) + o[b.k[3]] * b.fx) * b.fy + 0.5f);
		}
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

	// What is left of z_ after the opening grows back to what it was before it (all), as far as it is joined to it: one sweep down and
	// one up, each row from the one before and along itself
	void Rejoin(const float *all)
	{
		for (int k = 0; k < 2 * kSize; k++) {
			const int y = k < kSize ? k : 2 * kSize - 1 - k, from = k < kSize ? y - 1 : y + 1;
			float *z = &z_[y * kSize];
			const float *most = &all[y * kSize];
			if (from >= 0 && from < kSize) {
				const float *b = &z_[from * kSize];
				for (int x = 0; x < kSize; x++) {
					const float side = std::max(b[std::max(0, x - 1)], b[std::min(kSize - 1, x + 1)]);
					z[x] = std::max(z[x], std::min(most[x], std::max(b[x], side)));
				}
			}
			for (int x = 1; x < kSize; x++)
				z[x] = std::max(z[x], std::min(most[x], z[x - 1]));
			for (int x = kSize - 2; x >= 0; x--)
				z[x] = std::max(z[x], std::min(most[x], z[x + 1]));
		}
	}

	// z_ raised to where it falls by at most g a cell from anything nearer (1.41 g across a corner): the same two sweeps
	void Slope(float g)
	{
		const float corner = 1.41421356f * g;
		for (int k = 0; k < 2 * kSize; k++) {
			const int y = k < kSize ? k : 2 * kSize - 1 - k, from = k < kSize ? y - 1 : y + 1;
			float *z = &z_[y * kSize];
			if (from >= 0 && from < kSize) {
				const float *b = &z_[from * kSize];
				for (int x = 0; x < kSize; x++) {
					const float side = std::max(b[std::max(0, x - 1)], b[std::min(kSize - 1, x + 1)]);
					z[x] = std::max(z[x], std::max(b[x] - g, side - corner));
				}
			}
			for (int x = 1; x < kSize; x++)
				z[x] = std::max(z[x], z[x - 1] - g);
			for (int x = kSize - 2; x >= 0; x--)
				z[x] = std::max(z[x], z[x + 1] - g);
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
