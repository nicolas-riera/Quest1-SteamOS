// The stereo depth as each of the four cameras sees it, for the provider's picture of each eye (../camtap/roomview_gpu.h):
// an inverse distance for every Q1CAM_VIEW_STEP-th raw pixel of each camera, and how much of the picture there to trust to that
// camera (docs/passthrough.md, "Each eye's own picture").
//
// Two depths make it:
//   - the 64 x 48 grid (StereoDense): smooth, steady, known everywhere, but 2.2 degrees a cell and seen from the head: on its
//     own it draws a hand's outline twice, as the camera is 8 cm from the eye;
//   - the bottom pair's disparity pictures: 1.2 x 2.3 degrees, in the very pictures the outline is cut from, but with holes.
// So the grid is the base, and what the pair measures (a 3 x 3 median of it, its near side a pixel wider, as a little of the room
// moving with the hand is better than a finger left on the wall) is laid over it: around a measured vertex the difference
// between the two fades out over the next few. The first version took one or the other vertex by vertex, and on the real
// cameras, far noisier than the rendered ones it was made with, the picture broke into blocks (2026-12-17).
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
#include "quest1_camera_ring.h"
#include "stereo_dense.h"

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
		float fade = 0.4f;       //!< how fast a measurement's say fades with the distance from it: the weight of "as the grid says"
		float keep = 0.5f;       //!< the share of the last value kept while a vertex changes by less than
		float keepMax = 0.12f;   //!< this (1 / m): noise; more is something that moved
		float same = 0.15f;      //!< two inverse distances this close (relative) are the same surface
		int reach = 2;           //!< a measurement counts once the picture before had the same within this many vertices
		int alike = 4;           //!< and this many of the 9 vertices around have it
		int hold = 3;            //!< and is kept for this many pictures without one
		float torn = 0.6f;       //!< a step of the inverse distance (1 / m, between neighbours) that halves the trust on its far side:
		                         //!< under that the cameras differ by 2 or 3 degrees at most, and a mix of them is a see-through ghost
		float sharp = 1.5f;      //!< how fast one camera gives way to another there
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
			w.dir.assign(kVerts * 3, 0), w.range.assign(kVerts, 3), w.at.assign(kVerts, -2), w.scale.assign(kVerts, 0);
			w.base.assign(kVerts, 1 / 3.0f), w.inv.assign(kVerts, 1 / 3.0f), w.out.assign(kVerts * 2, 65535);
			for (int i = 0; i < kVerts; i++)
				w.out[i * 2] = (uint16_t)(Q1CAM_VIEW_SCALE / 3);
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

	//! The rig's newest disparities and the grid (its cells' depths; gridFromHead: row-major 3x4, this frame set's head frame ->
	//! the grid's, null = the same) -> Vertices(). gridMoved: the grid is new, or the head turned since the last time this was
	//! said; else what was read from it still holds. moving: the head turned since the last update (over ~half a degree): what a
	//! vertex had before is then another place's.
	void Update(const StereoDenseRig &rig, const float *grid, const float *gridFromHead, bool gridMoved, bool moving)
	{
		for (int s = 0; s < 4; s++) {
			View &w = view_[s];
			if (gridMoved)
				for (int i = 0; i < kVerts; i++)
					if (w.at[i] != -2)
						FromGrid(grid, gridFromHead, w, i), w.base[i] = 1 / w.range[i];
			w.value.assign(kVerts, 0); // 0: nothing measured there
			if (s < 2) {
				Measured(rig, s ? rig.DisparityRight() : rig.Disparity(), s ? rig.HintRight() : rig.HintLeft(), w);
				for (int i = 0; i < kVerts; i++)
					if (w.at[i] >= 0)
						w.value[i] = w.disp[w.at[i]] * w.scale[i];
				Confirm(w, moving);
			} else {
				Carry(view_[s - 2], w);
			}
			Lay(w, s < 2);
			const float keep = moving ? 0 : params_.keep, most = params_.keepMax;
			for (int i = 0; i < kVerts; i++) {
				const float now = std::max(params_.farthest, std::min(7.99f, w.sum[i])), was = w.inv[i];
				w.inv[i] = fabsf(now - was) < most ? now + keep * (was - now) : now;
			}
			Trust(w);
			for (int i = 0; i < kVerts; i++)
				w.out[i * 2] = (uint16_t)(w.inv[i] * Q1CAM_VIEW_SCALE), w.out[i * 2 + 1] = (uint16_t)(w.trust[i] * 65535);
		}
	}

	//! by camera id: kVerts pairs, the inverse distance in 1 / Q1CAM_VIEW_SCALE per metre and the trust (65535 = 1)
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
		std::vector<int32_t> at;  //!< the vertex's pixel of the rectified picture; -1: outside it, -2: not needed
		std::vector<float> scale; //!< disparity (1/16 pixel) -> inverse distance, there
		std::vector<uint16_t> disp; //!< the camera's disparity picture, its near side widened
		std::vector<int32_t> from;  //!< top cameras: the bottom picture's points they may see
		std::vector<float> before, held; //!< the picture before's measurements, the last confirmed ones,
		std::vector<uint8_t> age;        //!< and how many pictures ago that was
		std::vector<float> value, sum, inv, trust; //!< per vertex: measured (0 = not), laid over the grid, kept, and how much to trust it
		std::vector<uint16_t> out;
	} view_[4];
	std::vector<uint16_t> raw_, mid_;
	std::vector<float> row_, splat_, lo_, hi_;
	std::vector<int32_t> alike_, seen_;
	struct Level
	{
		int w, h;
		std::vector<float> v, n, up;
	};
	std::vector<Level> levels_;
	Params params_;
	StereoDense::Params gp_;
	bool configured_ = false;

	static inline void Sort2(uint16_t &a, uint16_t &b)
	{
		const uint16_t lo = std::min(a, b), hi = std::max(a, b);
		a = lo, b = hi;
	}

	// disparities, guesses where there are none -> w.disp: the 3 x 3 median of what is known, then the near side a pixel wider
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
		for (int y = 0; y < H; y++) {
			const uint16_t *s = &mid_[y * W];
			uint16_t *o = &raw_[y * W];
			o[0] = s[0], o[W - 1] = s[W - 1];
			for (int x = 1; x + 1 < W; x++)
				o[x] = std::max(s[x], std::max(s[x - 1], s[x + 1]));
		}
		for (int y = 0; y < H; y++) {
			const uint16_t *b = &raw_[y * W], *a = y ? b - W : b, *c = y + 1 < H ? b + W : b, *known = &mid_[y * W];
			uint16_t *o = &w.disp[y * W];
			for (int x = 0; x < W; x++)
				o[x] = known[x] ? std::max(b[x], std::max(a[x], c[x])) : 0;
		}
	}

	// A wrong match is there in one picture and gone, or elsewhere, in the next; a surface stays, or moves by a vertex or two (a
	// hand at 1 m/s, 45 cm away: 4 degrees a picture). w.value keeps what the picture before had too, near there, and for a few
	// pictures what is not measured any more.
	void Confirm(View &w, bool moving)
	{
		if (w.before.size() != (size_t)kVerts)
			w.before = w.value, w.held.assign(kVerts, 0), w.age.assign(kVerts, 255);
		row_ = w.value;
		Like(row_, row_, 1, alike_), Like(row_, w.before, params_.reach, seen_);
		const int hold = moving ? 0 : params_.hold;
		for (int i = 0; i < kVerts; i++) {
			const bool ok = (row_[i] > 0) & (alike_[i] >= params_.alike) & (seen_[i] > 0);
			w.age[i] = ok ? 0 : (uint8_t)std::min(255, w.age[i] + 1);
			w.held[i] = ok ? row_[i] : w.held[i];
			w.value[i] = w.age[i] <= hold ? w.held[i] : 0;
		}
		w.before.swap(row_);
	}

	// per vertex, how many of b's vertices within `reach` of it (itself too) have the same distance as a's
	void Like(const std::vector<float> &a, const std::vector<float> &b, int reach, std::vector<int32_t> &count) const
	{
		const float lo = 1 - params_.same, hi = 1 + params_.same;
		count.assign(kVerts, 0);
		for (int dy = -reach; dy <= reach; dy++)
			for (int dx = -reach; dx <= reach; dx++)
				for (int y = std::max(0, -dy); y < kRows - std::max(0, dy); y++) {
					const int x0 = std::max(0, -dx), x1 = kCols - std::max(0, dx);
					const float *p = &a[y * kCols], *q = b.data() + (y + dy) * kCols + dx;
					int32_t *o = &count[y * kCols];
					for (int x = x0; x < x1; x++)
						o[x] += (q[x] > p[x] * lo) & (q[x] < p[x] * hi);
				}
	}

	// w.sum: the grid's inverse distances, with the difference to the measured ones carried over into the vertices around them,
	// less and less (push-pull: averaged down to a few vertices, then back up into what is not measured). Not in the top cameras
	// (spread = false): they only have a hand's points and nothing of the room behind it, and the whole room came nearer with it
	void Lay(View &w, bool spread)
	{
		w.sum = w.base;
		if (levels_.empty())
			for (int x = kCols, y = kRows;; x = (x + 1) / 2, y = (y + 1) / 2) {
				const size_t n = (size_t)x * y;
				levels_.push_back({x, y, std::vector<float>(n), std::vector<float>(n), std::vector<float>(n)});
				if (x <= 4 || y <= 4)
					break;
			}
		Level &l0 = levels_[0];
		bool any = false;
		for (int i = 0; i < kVerts; i++) {
			const bool known = w.value[i] > 0;
			l0.n[i] = known, l0.v[i] = known ? w.value[i] - w.base[i] : 0, any |= known;
		}
		if (!any)
			return;
		if (!spread) {
			for (int i = 0; i < kVerts; i++)
				w.sum[i] = w.value[i] > 0 ? w.value[i] : w.base[i];
			return;
		}
		const int top = (int)levels_.size() - 1;
		for (int k = 1; k <= top; k++) {
			const Level &a = levels_[k - 1];
			Level &b = levels_[k];
			std::fill(b.v.begin(), b.v.end(), 0.0f), std::fill(b.n.begin(), b.n.end(), 0.0f);
			for (int y = 0; y < a.h; y++)
				for (int x = 0; x < a.w; x++)
					b.v[y / 2 * b.w + x / 2] += a.v[y * a.w + x], b.n[y / 2 * b.w + x / 2] += a.n[y * a.w + x];
		}
		const float e = params_.fade;
		for (int k = top; k >= 0; k--) {
			Level &a = levels_[k];
			const float zero = e * (float)(1 << (2 * k));
			if (k == top) {
				for (size_t i = 0; i < a.up.size(); i++)
					a.up[i] = a.v[i] / (a.n[i] + zero);
				continue;
			}
			const Level &b = levels_[k + 1];
			const float coarse = zero * 4 + 0.25f;
			for (int y = 0; y < a.h; y++) {
				const float fy = std::max(0.0f, (y - 0.5f) / 2);
				const int y0 = (int)fy, y1 = std::min(b.h - 1, y0 + 1);
				const float *u0 = &b.up[(size_t)y0 * b.w], *u1 = &b.up[(size_t)y1 * b.w], gy = fy - y0;
				for (int x = 0; x < a.w; x++) {
					const float fx = std::max(0.0f, (x - 0.5f) / 2);
					const int x0 = (int)fx, x1 = std::min(b.w - 1, x0 + 1), i = y * a.w + x;
					const float gx = fx - x0, u = (u0[x0] * (1 - gx) + u0[x1] * gx) * (1 - gy) + (u1[x0] * (1 - gx) + u1[x1] * gx) * gy;
					a.up[i] = (a.v[i] + coarse * u) / (a.n[i] + coarse);
				}
			}
		}
		for (int i = 0; i < kVerts; i++)
			w.sum[i] = w.value[i] > 0 ? w.value[i] : w.base[i] + l0.up[i];
	}

	// w.trust: 1, less beside something nearer: there the mesh is pulled apart, between what this camera sees of the object and
	// what it sees past it, over something that it does not see. Spread over the next vertices: a camera gives way to
	// another little by little, never from one triangle to the next
	void Trust(View &w)
	{
		w.trust.resize(kVerts), row_.resize(kVerts), lo_.resize(kVerts), hi_.resize(kVerts);
		// the nearest and the farthest of the 5 x 5 around: what the object hides is that wide (a hand at 45 cm, 8 cm between the
		// eye and the camera: 4 vertices, less on its far side)
		lo_ = w.inv, hi_ = w.inv;
		for (int pass = 0; pass < 2; pass++) {
			for (int y = 0; y < kRows; y++) {
				const int a = (y ? y - 1 : y) * kCols, b = y * kCols, c = (y + 1 < kRows ? y + 1 : y) * kCols;
				for (int x = 0; x < kCols; x++)
					row_[b + x] = std::min(lo_[b + x], std::min(lo_[a + x], lo_[c + x])), w.trust[b + x] = std::max(hi_[b + x], std::max(hi_[a + x], hi_[c + x]));
			}
			for (int y = 0; y < kRows; y++) {
				const float *l = &row_[y * kCols], *h = &w.trust[y * kCols];
				float *lo = &lo_[y * kCols], *hi = &hi_[y * kCols];
				lo[0] = std::min(l[0], l[1]), hi[0] = std::max(h[0], h[1]);
				lo[kCols - 1] = std::min(l[kCols - 1], l[kCols - 2]), hi[kCols - 1] = std::max(h[kCols - 1], h[kCols - 2]);
				for (int x = 1; x + 1 < kCols; x++)
					lo[x] = std::min(l[x], std::min(l[x - 1], l[x + 1])), hi[x] = std::max(h[x], std::max(h[x - 1], h[x + 1]));
			}
		}
		const float per = 1 / params_.torn;
		for (int i = 0; i < kVerts; i++) {
			const float nearer = hi_[i] - w.inv[i], farther = w.inv[i] - lo_[i], step = farther > nearer ? 0 : nearer * per, s = step * step;
			w.trust[i] = 1 / (1 + s * s);
		}
		for (int pass = 0; pass < 2; pass++) { // 1 2 1, both ways
			for (int y = 0; y < kRows; y++) {
				const float *t = &w.trust[y * kCols];
				float *o = &row_[y * kCols];
				o[0] = t[0], o[kCols - 1] = t[kCols - 1];
				for (int x = 1; x + 1 < kCols; x++)
					o[x] = (t[x - 1] + 2 * t[x] + t[x + 1]) / 4;
			}
			for (int y = 0; y < kRows; y++) {
				const float *b = &row_[y * kCols], *a = y ? b - kCols : b, *c = y + 1 < kRows ? b + kCols : b;
				float *o = &w.trust[y * kCols];
				for (int x = 0; x < kCols; x++)
					o[x] = (a[x] + 2 * b[x] + c[x]) / 4;
			}
		}
		for (float &t : w.trust) {
			const float x = std::max(0.0f, std::min(1.0f, (t - 0.5f) * params_.sharp + 0.5f));
			t = x * x * (3 - 2 * x);
		}
	}

	// w.value: the near points of a bottom camera, where the top camera of its side sees them
	void Carry(const View &from, View &w)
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
			return;
		// a vertex wider on every side
		row_.assign(kVerts, 0);
		for (int y = 0; y < kRows; y++) {
			const float *v = &splat_[y * kCols];
			float *o = &row_[y * kCols];
			for (int x = 1; x + 1 < kCols; x++)
				o[x] = std::max(v[x], std::max(v[x - 1], v[x + 1]));
		}
		for (int y = 1; y + 1 < kRows; y++) {
			const float *v = &row_[y * kCols];
			float *o = &w.value[y * kCols];
			for (int x = 0; x < kCols; x++)
				o[x] = std::max(v[x], std::max(v[x - kCols], v[x + kCols]));
		}
	}

	// the distance along a vertex's ray to the grid's surface, from the last one on
	void FromGrid(const float *grid, const float *m, View &w, int i)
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
			if (fabsf(to - len) < 0.03f * len)
				break;
		}
	}
};
