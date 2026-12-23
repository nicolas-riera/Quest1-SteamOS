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
		int passes = 2;          //!< of the membrane, per level (3 until 2026-12-23: no difference since a measurement keeps its value)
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
			w.exact.clear(), w.between.clear();
			for (int i = 0; i < kVerts; i++) {
				const int x = i % kCols, y = i / kCols, x0 = x & ~1, y0 = y & ~1, x1 = std::min(kCols - 1, x0 + 2), y1 = std::min(kRows - 1, y0 + 2);
				const Between b{i, {y0 * kCols + x0, y0 * kCols + x1, y1 * kCols + x0, y1 * kCols + x1}, (x - x0) * 0.5f, (y - y0) * 0.5f};
				if (w.at[i] == -2)
					continue;
				if ((x == x0 && y == y0) || w.at[b.k[0]] == -2 || w.at[b.k[1]] == -2 || w.at[b.k[2]] == -2 || w.at[b.k[3]] == -2)
					w.exact.push_back(i);
				else
					w.between.push_back(b);
			}
			w.like.clear();
			for (int i = 0; i < kVerts; i++)
				if (w.at[i] == -2 && to[i] >= 0)
					w.like.push_back({i, to[i]});
		}
		// where each cell of the grid is seen, for a few inverse distances from 0 to kCellNear, by the likelier camera of its side and by the
		// other one: the bottom cameras look 40 degrees down
		cellAt_.resize((size_t)gp_.cols * gp_.rows * 2);
		for (int i = 0; i < gp_.cols * gp_.rows; i++) {
			const double az = (gp_.azMinDeg + (gp_.azMaxDeg - gp_.azMinDeg) * (i % gp_.cols + 0.5) / gp_.cols) * M_PI / 180;
			const double el = (gp_.elMaxDeg - (gp_.elMaxDeg - gp_.elMinDeg) * (i / gp_.cols + 0.5) / gp_.rows) * M_PI / 180;
			for (int which = 0; which < 2; which++) {
				Place &q = cellAt_[i * 2 + which];
				q.side = (az < 0 ? 0 : 1) + ((el < -0.2) == (which == 0) ? 0 : 2);
				for (int k = 0; k < kNodes; k++) {
					const double d = (kNodes - 1) / (kCellNear * std::max(1e-3, (double)k)), p[3] = {sin(az) * cos(el) * d, sin(el) * d, -cos(az) * cos(el) * d};
					double x, y;
					const bool in = view_[q.side].project(p, x, y) && x >= 0 && y >= 0 && x < 640 && y < 480;
					q.x[k] = in ? (int16_t)(x * 32) : -1, q.y[k] = in ? (int16_t)(y * 32) : -1;
				}
			}
		}
		configured_ = true;
		// The points of a bottom camera's picture, two to a vertex each way, that its top camera can see when near (Carry), and where it
		// sees them for a few inverse distances: between those the place in its picture is a straight line to a third of a pixel. The
		// lens's model for every point, every picture, was a quarter of this class's time (2026-12-23)
		for (int s = 0; s < 2; s++) {
			const View &b = view_[s];
			View &top = view_[s + 2];
			top.from.clear();
			for (int i = 0; i < 4 * kVerts; i++) {
				const int c = (i % (2 * kCols)) / 2, r = i / (2 * kCols) / 2, v = r * kCols + c;
				const float *a = &b.dir[v * 3], *q = i % 2 && c + 1 < kCols ? a + 3 : a, *e = i / (2 * kCols) % 2 && r + 1 < kRows ? a + kCols * 3 : a;
				if (a[0] * a[0] + a[1] * a[1] + a[2] * a[2] < 0.5f)
					continue;
				Seen n;
				n.vertex = v;
				bool sees = false;
				for (int k = 0; k < 3; k++)
					n.dir[k] = (q[k] + e[k]) * 0.5f;
				for (int k = 0; k < kNodes; k++) {
					const double inv = Node(k), p[3] = {b.pos[0] + n.dir[0] / inv, b.pos[1] + n.dir[1] / inv, b.pos[2] + n.dir[2] / inv};
					double px, py;
					const bool in = top.project(p, px, py) && px >= 0 && py >= 0 && px < 640 && py < 480;
					n.x[k] = in ? (int16_t)(px * 32) : -1, n.y[k] = in ? (int16_t)(py * 32) : -1;
					sees = sees || in;
				}
				if (sees)
					top.from.push_back(n);
			}
		}
	}
	bool Configured() const { return configured_; }

	//! For StereoDense::SetGrays: the root of the gray level where each cell of the grid is seen, at the depth it has (grid, as for
	//! Update), in the camera of its side that sees it farthest from its edge. img: the raw pictures, by camera id
	void CellGrays(const uint8_t *const byId[4], const float *grid, float *out) const
	{
		const float per = (kNodes - 1) / kCellNear;
		for (int i = 0, n = gp_.cols * gp_.rows; i < n; i++) {
			const float at = std::min(kNodes - 1.001f, per / grid[i]);
			const int k = (int)at;
			const float f = at - k;
			float best = 0;
			out[i] = 0;
			for (int which = 0; which < 2 && best < 60; which++) { // the likelier of the two first
				const Place &q = cellAt_[i * 2 + which];
				const uint8_t *img = byId[view_[q.side].id];
				if (!img || q.x[k] < 0 || q.x[k + 1] < 0)
					continue;
				const float x = (q.x[k] + (q.x[k + 1] - q.x[k]) * f) * (1 / 32.0f), y = (q.y[k] + (q.y[k + 1] - q.y[k]) * f) * (1 / 32.0f);
				const float in = std::min(std::min(std::min(x, 639 - x), std::min(y, 479 - y)), 320 - sqrtf((x - 320) * (x - 320) + (y - 240) * (y - 240)));
				if (in <= std::max(4.0f, best))
					continue;
				best = in;
				int sum = 0;
				for (int v = -4; v < 4; v++)
					for (int u = -4; u < 4; u++)
						sum += img[((int)y + v) * 640 + (int)x + u];
				out[i] = sqrtf(sum / (64 * 255.0f));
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
		if (gridMoved) {
			grid_.resize((size_t)gp_.cols * gp_.rows);
			for (size_t i = 0; i < grid_.size(); i++)
				grid_[i] = 1 / grid[i];
		}
		for (int s = 0; s < 4; s++) {
			View &w = view_[s];
			if (gridMoved)
				Base(known, gridFromHead, w);
			w.value.assign(kVerts, 0); // 0: nothing measured there
			if (s < 2) {
				Measured(rig, s ? rig.DisparityRight() : rig.Disparity(), s ? rig.HintRight() : rig.HintLeft(), w);
				for (int i = 0; i < kVerts; i++)
					if (w.at[i] >= 0)
						w.value[i] = w.disp[w.at[i]] * w.scale[i];
				Confirm(w, moving);
				Lay(w, img[s] ? s ? rig.HalfRight() : rig.HalfLeft() : nullptr, true);
			} else if (Carry(view_[s - 2], w)) {
				Lay(w, img[s], false);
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
	static const int kNodes = 5;
	//! the k-th inverse distance of Seen's places, from nearInverse to the nearest there is (8 per metre)
	float Node(int k) const { return params_.nearInverse + (8 - params_.nearInverse) * k / (kNodes - 1); }
	struct Seen //!< a point of a bottom camera's picture, in the top camera of its side
	{
		int32_t vertex; //!< the bottom vertex whose distance it has
		float dir[3];   //!< its direction from the bottom camera
		int16_t x[kNodes], y[kNodes]; //!< where the top camera sees it at each Node, in 1/32 pixel; -1: outside
	};
	static constexpr float kCellNear = 4; //!< 1 / m: the grid's cells are 25 cm away at least
	struct Place //!< where a camera sees a cell of the grid, at kNodes inverse distances, in 1/32 pixel; -1: outside
	{
		int16_t side, x[kNodes], y[kNodes];
	};
	std::vector<Place> cellAt_; //!< two a cell (CellGrays)
	struct Between //!< a vertex between four others (Base)
	{
		int32_t at, k[4];
		float fx, fy;
	};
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
		std::vector<int32_t> exact;   //!< the vertices that Base finds on the grid's surface,
		std::vector<Between> between; //!< and those that it puts between them
		std::vector<Seen> from;     //!< top cameras: the bottom picture's points they may see
		std::vector<float> before, held; //!< the picture before's measurements, the last confirmed ones,
		std::vector<uint8_t> age;        //!< and how many pictures ago that was
		std::vector<float> value, sum, inv; //!< per vertex: measured (0 = not), laid over the grid, kept
		std::vector<uint16_t> out;
	} view_[4];
	std::vector<uint16_t> raw_, mid_, zeros_;
	std::vector<float> row_, splat_, grid_; //!< grid_: the grid's cells, inverse distances
	std::vector<int32_t> alike_, seen_, todo_;
	std::vector<float> ray_; //!< FromGrid's: positions, places in the grid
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
		raw_.resize(n), w.disp.resize(n), zeros_.resize(2 * W);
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
			// with unknown pixels (0) around: the known ones' median, if they are most of them
			uint16_t *zeros = zeros_.data();
			for (int x = 0; x < W; x++)
				zeros[x] = (uint16_t)((a[x] == 0) + (b[x] == 0) + (c[x] == 0));
			for (int x = 1; x + 1 < W; x++)
				zeros[W + x] = (uint16_t)(zeros[x - 1] + zeros[x] + zeros[x + 1]);
			for (int x = 1; x + 1 < W; x++)
				o[x] = zeros[W + x] < 5 ? o[x] : 0;
			for (int x = 1; x + 1 < W; x++)
				if (const int z = zeros[W + x]; z && z < 5) {
					uint16_t p[9] = {a[x - 1], a[x], a[x + 1], b[x - 1], b[x], b[x + 1], c[x - 1], c[x], c[x + 1]};
					std::sort(p, p + 9);
					o[x] = p[z + (9 - z) / 2];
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
	// img: the camera's picture (half: the pair's half-size one of it, a quarter of the reading)
	void Lay(View &w, const uint8_t *img, bool half)
	{
		if (!membrane_.Configured())
			membrane_.Configure(kCols, kRows);
		Grays(w, img, half);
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
	void Grays(const View &w, const uint8_t *img, bool half)
	{
		row_.assign(kVerts, 0);
		if (!img)
			return;
		if (half)
			VertexGrays<2>(img, row_.data());
		else
			VertexGrays<1>(img, row_.data());
		for (float &g : row_)
			g = sqrtf(g * (1 / 255.0f));
		for (const auto &l : w.like)
			row_[l.first] = row_[l.second];
	}

	// w.base: the grid's distance at each vertex. Exactly every other vertex each way, between them the mean of the inverse distances
	// around: the grid's cells are 2.2 degrees, the vertices 2.4 (this was a sixth of the work, 2026-12-17)
	void Base(const uint8_t *known, const float *m, View &w)
	{
		FromGrid(known, m, w, w.exact);
		for (const Between &b : w.between) {
			const float *v = w.base.data();
			w.base[b.at] = (v[b.k[0]] * (1 - b.fx) + v[b.k[1]] * b.fx) * (1 - b.fy) + (v[b.k[2]] * (1 - b.fx) + v[b.k[3]] * b.fx) * b.fy;
			w.known[b.at] = w.known[b.k[(b.fy > 0.5f ? 2 : 0) + (b.fx > 0.5f ? 1 : 0)]];
		}
	}

	// w.value: the near points of a bottom camera, where the top camera of its side sees them; false: none
	bool Carry(const View &from, View &w)
	{
		bool any = false;
		splat_.assign(kVerts, 0);
		const float per = (kNodes - 1) / (8 - params_.nearInverse), off[3] = {from.pos[0] - w.pos[0], from.pos[1] - w.pos[1], from.pos[2] - w.pos[2]};
		for (const Seen &n : w.from) { // a point every 4 raw pixels, between the vertices
			const float inv = from.value[n.vertex];
			if (inv < params_.nearInverse)
				continue;
			const float at = (inv - params_.nearInverse) * per;
			const int k = std::min(kNodes - 2, (int)at);
			if (n.x[k] < 0 || n.x[k + 1] < 0)
				continue;
			const float f = std::min(1.0f, at - k), px = (n.x[k] + (n.x[k + 1] - n.x[k]) * f) * (1 / 32.0f), py = (n.y[k] + (n.y[k + 1] - n.y[k]) * f) * (1 / 32.0f);
			const int vx = (int)(px * (1.0f / kStep) + 0.5f), vy = (int)(py * (1.0f / kStep) + 0.5f);
			if (vx >= kCols || vy >= kRows)
				continue;
			const float z = 1 / inv, q[3] = {off[0] + n.dir[0] * z, off[1] + n.dir[1] * z, off[2] + n.dir[2] * z};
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

	// the distances along the vertices' rays to the grid's surface, from the last ones on: a step, and another one where that was a large
	// one. The arithmetic in loops of its own, so that it runs four at a time (a quarter of this class's time one by one, 2026-12-23)
	void FromGrid(const uint8_t *known, const float *m, View &w, const std::vector<int32_t> &which)
	{
		static const float same[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
		m = m ? m : same;
		const float deg = (float)(180 / M_PI), perCol = (float)(deg * gp_.cols / (gp_.azMaxDeg - gp_.azMinDeg)), perRow = (float)(deg * gp_.rows / (gp_.elMaxDeg - gp_.elMinDeg));
		const float left = (float)(gp_.azMinDeg / deg), top = (float)(gp_.elMaxDeg / deg);
		// the camera in the grid's frame
		const float o0 = m[0] * w.pos[0] + m[1] * w.pos[1] + m[2] * w.pos[2] + m[3], o1 = m[4] * w.pos[0] + m[5] * w.pos[1] + m[6] * w.pos[2] + m[7];
		const float o2 = m[8] * w.pos[0] + m[9] * w.pos[1] + m[10] * w.pos[2] + m[11];
		todo_ = which;
		for (int step = 0; step < 2 && !todo_.empty(); step++) {
			const int n = (int)todo_.size();
			ray_.resize((size_t)n * 7);
			float *x = ray_.data(), *y = x + n, *z = y + n, *r = z + n, *gx = r + n, *gy = gx + n, *len = gy + n;
			for (int k = 0; k < n; k++) {
				const float *d = &w.dir[todo_[k] * 3];
				x[k] = d[0], y[k] = d[1], z[k] = d[2], r[k] = w.range[todo_[k]];
			}
			const float m0 = m[0], m1 = m[1], m2 = m[2], m4 = m[4], m5 = m[5], m6 = m[6], m8 = m[8], m9 = m[9], m10 = m[10];
#pragma GCC ivdep // (seven parts of one array)
			for (int k = 0; k < n; k++) {
				const float a = x[k] * r[k], b = y[k] * r[k], c = z[k] * r[k];
				const float px = o0 + m0 * a + m1 * b + m2 * c, py = o1 + m4 * a + m5 * b + m6 * c, pz = o2 + m8 * a + m9 * b + m10 * c;
				const float h = px * px + pz * pz;
				len[k] = sqrtf(h + py * py);
				gx[k] = (FastAtan2(px, -pz) - left) * perCol - 0.5f, gy[k] = (top - FastAtan2(py, sqrtf(h))) * perRow - 0.5f;
			}
			int far = 0;
			for (int k = 0; k < n; k++) {
				const int i = todo_[k], c = (int)(gx[k] + 1.5f) - 1, q = (int)(gy[k] + 1.5f) - 1; // rounded, from -1 up
				const float to = 1 / q1cam_inverse_at(grid_.data(), gp_.cols, gp_.rows, gx[k], gy[k]);
				w.range[i] = std::max(0.15f, std::min(30.0f, r[k] + to - len[k])), w.base[i] = 1 / w.range[i];
				w.known[i] = known && c >= 0 && q >= 0 && c < gp_.cols && q < gp_.rows && known[q * gp_.cols + c];
				if (fabsf(to - len[k]) >= 0.03f * len[k])
					todo_[far++] = i;
			}
			todo_.resize(far);
		}
	}
};
