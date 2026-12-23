// The stereo depth as each of the four cameras sees it, for the provider's picture of each eye (../camtap/roomview_gpu.h):
// an inverse distance for every Q1CAM_VIEW_STEP-th raw pixel of each camera (docs/passthrough.md, "Each eye's own picture").
//
// Two depths make it:
//   - the 64 x 48 grid (StereoDense): smooth, steady, known everywhere, but 2.2 degrees a cell and seen from the head: on its
//     own it draws a hand's outline twice, as the camera is 8 cm from the eye;
//   - the bottom pair's disparity pictures: 1.2 x 2.3 degrees, in the very pictures the outline is cut from, but with holes.
// So what the pair measures (a 3 x 3 median of it) is laid over the grid, and between the two a membrane (membrane.h), torn where
// the camera's picture changes. The first version took one or the other vertex by vertex, and on the real cameras, far noisier than
// the rendered ones it was made with, the picture broke into blocks; the second let the difference between the two fade out
// around a measurement whatever was there, and the wall beside a raised hand came along with it (2026-12-17).
// The top cameras see a raised hand too, each alone (they look apart): they get the near points of the bottom camera of
// their side.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <vector>

#include "fast_atan2.h"
#include "membrane.h"
#include "quest1_camera_ring.h"
#include "stereo_dense.h"
#include "vertex_grays.h"

//! The direction (camera frame, z forward, unit) whose projection is the raw pixel (px, py): Newton over the angle's two
//! components, from the pinhole guess. False where the lens model does not reach the pixel, or folds back.
template <class Project>
bool FisheyeRay(const Project &project, double f, double cx, double cy, double px, double py, double d[3])
{
	double u = (px - cx) / f, v = (py - cy) / f;
	auto dir = [](double a, double b, double o[3]) {
		const double th = sqrt(a * a + b * b), s = th > 1e-9 ? sin(th) / th : 1;
		o[0] = a * s, o[1] = b * s, o[2] = cos(th);
	};
	for (int it = 0; it < 25; it++) {
		const double th = sqrt(u * u + v * v);
		if (th > 1.5) // keep the steps where the model is meant for
			u *= 1.5 / th, v *= 1.5 / th;
		double a[3], b[3], c[3], x, y, xu, yu, xv, yv;
		dir(u, v, a), dir(u + 1e-5, v, b), dir(u, v + 1e-5, c);
		if (!project(a, x, y) || !project(b, xu, yu) || !project(c, xv, yv))
			return false;
		const double j0 = (xu - x) / 1e-5, j1 = (xv - x) / 1e-5, j2 = (yu - y) / 1e-5, j3 = (yv - y) / 1e-5, det = j0 * j3 - j1 * j2;
		if (det < 0.02 * f * f) // the picture folds back from here on
			return false;
		const double ex = px - x, ey = py - y;
		if (fabs(ex) + fabs(ey) < 1e-4)
			return memcpy(d, a, sizeof(a)), true;
		u += (j3 * ex - j1 * ey) / det, v += (-j2 * ex + j0 * ey) / det;
	}
	return false;
}

class CameraViews
{
public:
	static const int kStep = Q1CAM_VIEW_STEP, kCols = Q1CAM_VIEW_COLS, kRows = Q1CAM_VIEW_ROWS, kVerts = kCols * kRows;
	struct Camera
	{
		double pos[3];                                                        //!< device frame
		std::function<bool(double px, double py, double dir[3])> ray;         //!< raw pixel -> device-frame direction
		std::function<bool(const double p[3], double &px, double &py)> project; //!< device-frame point -> raw pixel
	};
	struct Params
	{
		float nearInverse = 1;   //!< points nearer than 1 / this (metres) are carried into the top cameras
		float farthest = 1 / 30.0f;
		float line = 0.03f;      //!< a change of the picture (root of the gray level, 0..1) between two vertices that tears the membrane
		float leak = 0.03f;     //!< what still passes there
		float pull = 0.2f;       //!< how much the grid's distance counts where nothing is measured
		float pullKnown = 1.5f;  //!< and where the grid has it from a measurement, now or a moment ago
		float hard = 60;         //!< and a measurement: enough to stay what it is. With 4, a finger, a vertex wide, was averaged with the wall
		                         //!< measured on both its sides (fingers off by 1.0 degree in passthrough_sim's pop, 0.6 with this; 2026-12-23)
		float soft = 20;         //!< or one beside a line of the picture
		int passes = 3;
		float keep = 0.5f;       //!< the share of the last value kept while a vertex changes by less than
		float keepMax = 0.12f;   //!< this (1 / m): noise; more is something that moved
		float same = 0.15f;      //!< two inverse distances this close (relative) are the same surface
		int reach = 3;           //!< a measurement counts once the picture before had the same within this many vertices
		int alike = 4;           //!< and this many of the 9 vertices around have it
		int hold = 3;            //!< and is kept for this many pictures without one
	};

	//! cam: by camera id. left, right: the bottom pair's cameras as the rig has them; top[]: the top camera of each side.
	void Configure(const Camera cam[4], const StereoDenseRig &rig, int left, int right, int topLeft, int topRight, const StereoDense::Params &grid)
	{
		gp_ = grid;
		const int ids[4] = {left, right, topLeft, topRight};
		for (int s = 0; s < 4; s++) {
			View &w = view_[s];
			const Camera &c = cam[ids[s]];
			w.id = ids[s];
			for (int i = 0; i < 3; i++)
				w.pos[i] = (float)c.pos[i];
			w.dir.assign(kVerts * 3, 0), w.range.assign(kVerts, 3), w.at.assign(kVerts, -2), w.known.assign(kVerts, 0), w.scale.assign(kVerts, 0);
			w.base.assign(kVerts, 1 / 3.0f), w.inv.assign(kVerts, 1 / 3.0f), w.out.assign(kVerts, (uint16_t)(Q1CAM_VIEW_SCALE / 3));
			w.project = c.project;
			for (int i = 0; i < kVerts; i++) {
				double d[3];
				if (!c.ray(i % kCols * kStep, i / kCols * kStep, d))
					continue; // at -2: never drawn
				const double az = atan2(d[0], -d[2]) * 180 / M_PI, el = asin(std::max(-1.0, std::min(1.0, d[1]))) * 180 / M_PI;
				for (int k = 0; k < 3; k++)
					w.dir[i * 3 + k] = (float)d[k];
				if (fabs(az) > kWide || fabs(el) > kWide)
					continue; // no eye looks there: the default distance does
				w.at[i] = -1;
				double x, y;
				if (s < 2 && rig.Rectify(d, x, y) && x >= 1 && y >= 1 && x < rig.Width() - 1 && y < rig.Height() - 1) {
					w.at[i] = (int)y * rig.Width() + (int)x;
					const double u = (x - rig.Width() / 2.0) / rig.Focal(), v = (y - rig.Height() / 2.0) * rig.RowPixels() / rig.Focal();
					w.scale[i] = (float)(1 / (16 * rig.Focal() * rig.Baseline() * sqrt(1 + u * u + v * v)));
				}
			}
		}
		// where nothing is needed, or the lens shows nothing: as the nearest vertex that is needed, or the mesh has an edge there
		for (View &w : view_) {
			std::vector<int32_t> to(kVerts, -1), queue;
			for (int i = 0; i < kVerts; i++)
				if (w.at[i] != -2)
					to[i] = i, queue.push_back(i);
			for (size_t q = 0; q < queue.size(); q++) {
				const int i = queue[q], x = i % kCols, y = i / kCols;
				for (int j : {x ? i - 1 : -1, x + 1 < kCols ? i + 1 : -1, y ? i - kCols : -1, y + 1 < kRows ? i + kCols : -1})
					if (j >= 0 && to[j] < 0)
						to[j] = to[i], queue.push_back(j);
			}
			w.like.clear();
			for (int i = 0; i < kVerts; i++)
				if (w.at[i] == -2 && to[i] >= 0)
					w.like.push_back({i, to[i]});
		}
		configured_ = true;
		// the points of a bottom camera's picture, two to a vertex each way, that its top camera can see when near: the others are
		// not tried (Carry)
		for (int s = 0; s < 2; s++) {
			const View &b = view_[s];
			View &top = view_[s + 2];
			top.from.clear();
			for (int i = 0; i < 4 * kVerts; i++) {
				const float *d = &b.dir[((i / (2 * kCols) / 2) * kCols + i % (2 * kCols) / 2) * 3];
				bool sees = false;
				for (double z : {0.25, 1 / (double)params_.nearInverse}) {
					const double p[3] = {b.pos[0] + d[0] * z, b.pos[1] + d[1] * z, b.pos[2] + d[2] * z};
					double px, py;
					sees = sees || (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 0.5f && top.project(p, px, py) && px >= 0 && py >= 0 && px < 640 && py < 480);
				}
				if (sees)
					top.from.push_back(i);
			}
		}
	}
	bool Configured() const { return configured_; }

	//! For StereoDense::SetGrays: the root of the gray level where each cell of the grid is seen, at the depth it has (grid, as for
	//! Update), in the camera of its side that sees it farthest from its edge. img: the raw pictures, by camera id
	void CellGrays(const uint8_t *const byId[4], const float *grid, float *out) const
	{
		for (int r = 0; r < gp_.rows; r++)
			for (int c = 0; c < gp_.cols; c++) {
				const double az = (gp_.azMinDeg + (gp_.azMaxDeg - gp_.azMinDeg) * (c + 0.5) / gp_.cols) * M_PI / 180;
				const double el = (gp_.elMaxDeg - (gp_.elMaxDeg - gp_.elMinDeg) * (r + 0.5) / gp_.rows) * M_PI / 180, d = grid[r * gp_.cols + c];
				const double p[3] = {sin(az) * cos(el) * d, sin(el) * d, -cos(az) * cos(el) * d};
				double best = 0;
				float &o = out[r * gp_.cols + c];
				o = 0;
				for (int k = 0; k < 2 && best < 60; k++) { // the likelier of the two first: the bottom cameras look 40 degrees down
					const int s = (az < 0 ? 0 : 1) + ((el < -0.2) == (k == 0) ? 0 : 2);
					double x, y;
					if (!byId[view_[s].id] || !view_[s].project(p, x, y))
						continue;
					const double in = std::min(std::min(std::min(x, 639 - x), std::min(y, 479 - y)), 320 - hypot(x - 320, y - 240));
					if (in <= std::max(4.0, best))
						continue;
					best = in;
					int sum = 0;
					for (int v = -4; v < 4; v++)
						for (int u = -4; u < 4; u++)
							sum += byId[view_[s].id][((int)y + v) * 640 + (int)x + u];
					o = sqrtf(sum / (64 * 255.0f));
				}
			}
	}

	//! The rig's newest disparities and the grid (its cells' depths; gridFromHead: row-major 3x4, this frame set's head frame ->
	//! the grid's, null = the same) -> Vertices(). gridMoved: the grid is new, or the head turned since the last time this was
	//! said; else what was read from it still holds. moving: the head turned since the last update (over ~half a degree): what a
	//! vertex had before is then another place's.
	//! img: the raw pictures, by camera id (null = not there). known: per cell of the grid, whether it is measured (not filled)
	void Update(const StereoDenseRig &rig, const uint8_t *const byId[4], const float *grid, const uint8_t *known, const float *gridFromHead, bool gridMoved, bool moving)
	{
		const uint8_t *img[4];
		for (int s = 0; s < 4; s++)
			img[s] = byId[view_[s].id];
		for (int s = 0; s < 4; s++) {
			View &w = view_[s];
			if (gridMoved)
				Base(grid, known, gridFromHead, w);
			w.value.assign(kVerts, 0); // 0: nothing measured there
			if (s < 2) {
				Measured(rig, s ? rig.DisparityRight() : rig.Disparity(), s ? rig.HintRight() : rig.HintLeft(), w);
				for (int i = 0; i < kVerts; i++)
					if (w.at[i] >= 0)
						w.value[i] = w.disp[w.at[i]] * w.scale[i];
				Confirm(w, moving);
				Lay(w, img[s]);
			} else if (Carry(view_[s - 2], w)) {
				Lay(w, img[s]);
			} else { // nothing near carried into it: the membrane would give the grid's distance back (2026-12-17: a fifth of the work)
				w.sum = w.base;
			}
			const float keep = moving ? 0 : params_.keep, most = params_.keepMax;
			for (int i = 0; i < kVerts; i++) {
				const float now = std::max(params_.farthest, std::min(7.99f, w.sum[i])), was = w.inv[i];
				w.inv[i] = fabsf(now - was) < most ? now + keep * (was - now) : now;
			}
			for (const auto &l : w.like)
				w.inv[l.first] = w.inv[l.second];
			for (int i = 0; i < kVerts; i++)
				w.out[i] = (uint16_t)(w.inv[i] * Q1CAM_VIEW_SCALE);
		}
	}

	//! by camera id: the inverse distance at each vertex, in 1 / Q1CAM_VIEW_SCALE per metre
	const uint16_t *Vertices(int id) const
	{
		for (const View &w : view_)
			if (w.id == id)
				return w.out.data();
		return nullptr;
	}
	Params &Settings() { return params_; }
	void Reset()
	{
		for (View &w : view_)
			w.range.assign(kVerts, 3), w.base.assign(kVerts, 1 / 3.0f);
	}

private:
	static constexpr double kWide = 78; //!< degrees: the eyes' pictures show ~62, plus the parallax of the nearest points
	struct View
	{
		int id = -1;
		float pos[3] = {0, 0, 0};
		std::function<bool(const double p[3], double &px, double &py)> project;
		std::vector<float> dir;   //!< per vertex, unit, device frame
		std::vector<float> range; //!< per vertex, the grid's distance along it
		std::vector<float> base;  //!< and its inverse
		std::vector<uint8_t> known; //!< and whether that is measured
		std::vector<int32_t> at;  //!< the vertex's pixel of the rectified picture; -1: outside it, -2: not needed
		std::vector<float> scale; //!< disparity (1/16 pixel) -> inverse distance, there
		std::vector<uint16_t> disp; //!< the camera's disparity picture
		std::vector<std::pair<int32_t, int32_t>> like; //!< the vertices not needed, and the ones they copy
		std::vector<int32_t> from;  //!< top cameras: the bottom picture's points they may see
		std::vector<float> before, held; //!< the picture before's measurements, the last confirmed ones,
		std::vector<uint8_t> age;        //!< and how many pictures ago that was
		std::vector<float> value, sum, inv; //!< per vertex: measured (0 = not), laid over the grid, kept
		std::vector<uint16_t> out;
	} view_[4];
	std::vector<uint16_t> raw_, mid_;
	std::vector<float> row_, splat_;
	std::vector<int32_t> alike_, seen_;
	Membrane membrane_;
	Params params_;
	StereoDense::Params gp_;
	bool configured_ = false;

	static inline void Sort2(uint16_t &a, uint16_t &b)
	{
		const uint16_t lo = std::min(a, b), hi = std::max(a, b);
		a = lo, b = hi;
	}

	// disparities, guesses where there are none -> w.disp: the 3 x 3 median of what is known
	void Measured(const StereoDenseRig &rig, const uint16_t *disp, const uint16_t *hint, View &w)
	{
		const int W = rig.Width(), H = rig.Height(), n = W * H;
		raw_.resize(n), w.disp.resize(n);
		for (int i = 0; i < n; i++)
			raw_[i] = disp[i] ? disp[i] : hint[i];
		mid_ = raw_;
		for (int y = 1; y + 1 < H; y++) {
			const uint16_t *a = &raw_[(y - 1) * W], *b = a + W, *c = b + W;
			uint16_t *o = &mid_[y * W];
			for (int x = 1; x + 1 < W; x++) { // Smith's exchange network, a row at a time
				uint16_t p0 = a[x - 1], p1 = a[x], p2 = a[x + 1], p3 = b[x - 1], p4 = b[x], p5 = b[x + 1], p6 = c[x - 1], p7 = c[x], p8 = c[x + 1];
				Sort2(p1, p2), Sort2(p4, p5), Sort2(p7, p8), Sort2(p0, p1), Sort2(p3, p4), Sort2(p6, p7), Sort2(p1, p2), Sort2(p4, p5), Sort2(p7, p8);
				Sort2(p0, p3), Sort2(p5, p8), Sort2(p4, p7), Sort2(p3, p6), Sort2(p1, p4), Sort2(p2, p5), Sort2(p4, p7), Sort2(p4, p2), Sort2(p6, p4), Sort2(p4, p2);
				o[x] = p4;
			}
			for (int x = 1; x + 1 < W; x++) { // with unknown pixels (0) around: the known ones' median, if they are most of them
				const int zeros = !a[x - 1] + !a[x] + !a[x + 1] + !b[x - 1] + !b[x] + !b[x + 1] + !c[x - 1] + !c[x] + !c[x + 1];
				if (!zeros)
					continue;
				uint16_t p[9] = {a[x - 1], a[x], a[x + 1], b[x - 1], b[x], b[x + 1], c[x - 1], c[x], c[x + 1]};
				if (zeros < 5)
					std::sort(p, p + 9);
				o[x] = zeros < 5 ? p[zeros + (9 - zeros) / 2] : 0;
			}
		}
		w.disp = mid_;
	}

	// A wrong match is there in one picture and gone, or elsewhere, in the next; a surface stays, or moves by a vertex or two (a
	// hand at 1 m/s, 45 cm away: 4 degrees a picture). w.value keeps what the picture before had too, near there, and for a few
	// pictures what is not measured any more.
	void Confirm(View &w, bool moving)
	{
		if (w.before.size() != (size_t)kVerts)
			w.before = w.value, w.held.assign(kVerts, 0), w.age.assign(kVerts, 255);
		row_ = w.value;
		Like(row_, row_, 1, 1, alike_), Like(row_, w.before, params_.reach, 2, seen_);
		const int hold = moving ? 0 : params_.hold;
		for (int i = 0; i < kVerts; i++) {
			// what a thing hid until now was not there in the picture before, and its own old distance is no reason to wait (2026-12-23:
			// a hand taken away stayed for up to `hold` pictures)
			const bool shown = (w.age[i] <= hold) & (row_[i] < w.held[i] * (1 - params_.same));
			const bool ok = (row_[i] > 0) & (alike_[i] >= params_.alike) & ((seen_[i] > 0) | shown);
			w.age[i] = ok ? 0 : (uint8_t)std::min(255, w.age[i] + 1);
			w.held[i] = ok ? row_[i] : w.held[i];
			w.value[i] = w.age[i] <= hold ? w.held[i] : 0;
		}
		w.before.swap(row_);
	}

	// per vertex, how many of b's vertices within `reach` of it (every `step`-th: a surface is wider) have the same distance as a's
	void Like(const std::vector<float> &a, const std::vector<float> &b, int reach, int step, std::vector<int32_t> &count) const
	{
		const float lo = 1 - params_.same, hi = 1 + params_.same;
		count.assign(kVerts, 0);
		for (int dy = -reach; dy <= reach; dy += step)
			for (int dx = -reach; dx <= reach; dx += step)
				for (int y = std::max(0, -dy); y < kRows - std::max(0, dy); y++) {
					const int x0 = std::max(0, -dx), x1 = kCols - std::max(0, dx);
					const float *p = &a[y * kCols], *q = b.data() + (y + dy) * kCols + dx;
					int32_t *o = &count[y * kCols];
					for (int x = x0; x < x1; x++)
						o[x] += (q[x] > p[x] * lo) & (q[x] < p[x] * hi);
				}
	}

	// w.sum: what is measured, and between that a membrane that tears where the camera's picture changes: a bare wall has nothing
	// to measure, and beside a raised hand it took the hand's distance, up to the picture's top; now it gets the distance of
	// the wall it is a part of. With nothing measured around, the grid's. From coarse to fine, a few passes each.
	void Lay(View &w, const uint8_t *img)
	{
		if (!membrane_.Configured())
			membrane_.Configure(kCols, kRows);
		Grays(w, img);
		float *v = membrane_.Value(), *n = membrane_.Weight();
		membrane_.Links(row_.data(), params_.line, params_.leak);
		for (int i = 0; i < kVerts; i++) {
			const float in = membrane_.Inside(i);
			n[i] = w.value[i] > 0 ? params_.soft + (params_.hard - params_.soft) * in * in : w.known[i] ? params_.pullKnown : params_.pull;
			v[i] = n[i] * (w.value[i] > 0 ? w.value[i] : w.base[i]);
		}
		const float *x = membrane_.Solve(params_.passes);
		w.sum.assign(x, x + kVerts);
	}

	// row_: the root of the gray level at each vertex (the mean of the 8 x 8 pixels around), past the lens's light as the nearest
	void Grays(const View &w, const uint8_t *img)
	{
		row_.assign(kVerts, 0);
		if (!img)
			return;
		VertexGrays(img, row_.data());
		for (float &g : row_)
			g = sqrtf(g * (1 / 255.0f));
		for (const auto &l : w.like)
			row_[l.first] = row_[l.second];
	}

	// w.base: the grid's distance at each vertex. Exactly every other vertex each way, between them the mean of the inverse distances
	// around: the grid's cells are 2.2 degrees, the vertices 2.4 (this was a sixth of the work, 2026-12-17)
	void Base(const float *grid, const uint8_t *known, const float *m, View &w)
	{
		for (int y = 0; y < kRows; y += 2)
			for (int x = 0; x < kCols; x += 2)
				if (w.at[y * kCols + x] != -2)
					FromGrid(grid, known, m, w, y * kCols + x), w.base[y * kCols + x] = 1 / w.range[y * kCols + x];
		for (int y = 0; y < kRows; y++)
			for (int x = (y & 1) ? 0 : 1; x < kCols; x += (y & 1) ? 1 : 2) {
				const int i = y * kCols + x, x0 = x & ~1, y0 = y & ~1, x1 = std::min(kCols - 1, x0 + 2), y1 = std::min(kRows - 1, y0 + 2);
				if (w.at[i] == -2)
					continue;
				const int k[4] = {y0 * kCols + x0, y0 * kCols + x1, y1 * kCols + x0, y1 * kCols + x1};
				if (w.at[k[0]] == -2 || w.at[k[1]] == -2 || w.at[k[2]] == -2 || w.at[k[3]] == -2) {
					FromGrid(grid, known, m, w, i), w.base[i] = 1 / w.range[i];
					continue;
				}
				const float fx = (x - x0) * 0.5f, fy = (y - y0) * 0.5f;
				w.base[i] = (w.base[k[0]] * (1 - fx) + w.base[k[1]] * fx) * (1 - fy) + (w.base[k[2]] * (1 - fx) + w.base[k[3]] * fx) * fy;
				w.range[i] = 1 / w.base[i];
				w.known[i] = w.known[k[(fy > 0.5f ? 2 : 0) + (fx > 0.5f ? 1 : 0)]];
			}
	}

	// w.value: the near points of a bottom camera, where the top camera of its side sees them; false: none
	bool Carry(const View &from, View &w)
	{
		bool any = false;
		splat_.assign(kVerts, 0);
		for (int32_t i : w.from) { // a point every 4 raw pixels, between the vertices
			const int c = (i % (2 * kCols)) / 2, r = i / (2 * kCols) / 2, v = r * kCols + c;
			const float inv = from.value[v];
			if (inv < params_.nearInverse)
				continue;
			const float *a = &from.dir[v * 3], *b = i % 2 && c + 1 < kCols ? a + 3 : a, *e = i / (2 * kCols) % 2 && r + 1 < kRows ? a + kCols * 3 : a;
			double p[3];
			for (int k = 0; k < 3; k++)
				p[k] = from.pos[k] + (b[k] + e[k]) * 0.5f / inv;
			double px, py;
			if (!w.project(p, px, py) || px < 0 || py < 0)
				continue;
			const int vx = (int)(px / kStep + 0.5), vy = (int)(py / kStep + 0.5);
			if (vx >= kCols || vy >= kRows)
				continue;
			const float q[3] = {(float)p[0] - w.pos[0], (float)p[1] - w.pos[1], (float)p[2] - w.pos[2]};
			float &o = splat_[vy * kCols + vx];
			o = std::max(o, 1 / sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]));
			any = true;
		}
		if (!any)
			return false;
		// and the holes between them
		for (int y = 1; y + 1 < kRows; y++)
			for (int x = 1; x + 1 < kCols; x++) {
				const float *v = &splat_[y * kCols + x];
				float sum = 0;
				int n = 0;
				for (int k : {-kCols - 1, -kCols, -kCols + 1, -1, 1, kCols - 1, kCols, kCols + 1})
					sum += v[k], n += v[k] > 0;
				w.value[y * kCols + x] = v[0] > 0 ? v[0] : n >= 5 ? sum / n : 0;
			}
		return true;
	}

	// the distance along a vertex's ray to the grid's surface, from the last one on
	void FromGrid(const float *grid, const uint8_t *known, const float *m, View &w, int i)
	{
		const float *d = &w.dir[i * 3];
		for (int step = 0; step < 2; step++) {
			float p[3], r = w.range[i];
			for (int k = 0; k < 3; k++)
				p[k] = w.pos[k] + d[k] * r;
			if (m) {
				const float q[3] = {p[0], p[1], p[2]};
				for (int k = 0; k < 3; k++)
					p[k] = m[k * 4] * q[0] + m[k * 4 + 1] * q[1] + m[k * 4 + 2] * q[2] + m[k * 4 + 3];
			}
			const float h = p[0] * p[0] + p[2] * p[2], len = sqrtf(h + p[1] * p[1]);
			const float deg = (float)(180 / M_PI), az = FastAtan2(p[0], -p[2]) * deg, el = FastAtan2(p[1], sqrtf(h)) * deg;
			const float gx = (float)((az - gp_.azMinDeg) / (gp_.azMaxDeg - gp_.azMinDeg) * gp_.cols - 0.5);
			const float gy = (float)((gp_.elMaxDeg - el) / (gp_.elMaxDeg - gp_.elMinDeg) * gp_.rows - 0.5);
			const float to = q1cam_depth_at(grid, gp_.cols, gp_.rows, gx, gy);
			w.range[i] = std::max(0.15f, std::min(30.0f, r + to - len));
			const int c = (int)lroundf(gx), q = (int)lroundf(gy);
			w.known[i] = known && c >= 0 && q >= 0 && c < gp_.cols && q < gp_.rows && known[q * gp_.cols + c];
			if (fabsf(to - len) < 0.03f * len)
				break;
		}
	}
};
