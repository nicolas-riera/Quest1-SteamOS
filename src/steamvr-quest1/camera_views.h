// The stereo depth as each of the four cameras sees it, for the provider's picture of each eye (../camtap/roomview_gpu.h):
// an inverse distance for every Q1CAM_VIEW_STEP-th raw pixel of each camera (docs/passthrough.md, "Each eye's own picture").
//
// The 64 x 48 grid (StereoDense) is 2.2 degrees a cell seen from the head, and it was what cut a hand out of the room: its
// fingers were lost, its outline jumped from cell to cell. The bottom pair's disparity pictures have the hand at
// 1.2 x 2.3 degrees, in the very pictures the outline is cut from, so:
//   - the bottom cameras' vertices read their own disparity picture: lone values taken out (a 3 x 3 median), small changes
//     eased (a still room stays still), then the near side widened by a pixel, as a little of the room moving with the
//     hand is better than a finger left on the wall;
//   - the top cameras see a raised hand too, each alone (they look apart): they get the near points of the bottom camera of
//     their side;
//   - everything else (what no pair matches, above the bottom pair's view) comes from the grid.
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
		float ease = 0.35f;      //!< the share of a small change taken at each update (30 a second)
		float easeMax = 16;      //!< a change over this (1/16 pixel of disparity) is taken at once
		float nearInverse = 0.8f; //!< points nearer than 1 / this (metres) are carried into the top cameras
		float farthest = 1 / 30.0f;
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
			w.out.assign(kVerts, (uint16_t)(Q1CAM_VIEW_SCALE / 3));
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
	}
	bool Configured() const { return configured_; }

	//! The rig's newest disparities and the grid (its cells' depths; gridFromHead: row-major 3x4, this frame set's head frame ->
	//! the grid's, null = the same) -> Inverse(). both: the top cameras are done again too.
	void Update(const StereoDenseRig &rig, const float *grid, const float *gridFromHead, bool tops)
	{
		Steady(rig, rig.Disparity(), rig.HintLeft(), view_[0]);
		Steady(rig, rig.DisparityRight(), rig.HintRight(), view_[1]);
		for (int s = 0; s < (tops ? 4 : 2); s++) {
			View &w = view_[s];
			if (s >= 2)
				Carry(rig, view_[s - 2], w);
			for (int i = 0; i < kVerts; i++) {
				float inv = 0;
				if (s >= 2)
					inv = w.near_[i];
				else if (w.at[i] >= 0)
					inv = w.disp[w.at[i]] * w.scale[i];
				if (!(inv > 0)) {
					if (w.at[i] == -2)
						continue;
					inv = 1 / FromGrid(grid, gridFromHead, w, i);
				} else {
					w.range[i] = 1 / inv;
				}
				w.out[i] = (uint16_t)(std::max(params_.farthest, std::min(7.99f, inv)) * Q1CAM_VIEW_SCALE);
			}
		}
	}

	//! by camera id: kVerts values in 1 / Q1CAM_VIEW_SCALE per metre
	const uint16_t *Inverse(int id) const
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
			w.steady.clear(), w.range.assign(kVerts, 3);
	}

private:
	static constexpr double kWide = 78; //!< degrees: the eyes' pictures show ~62, plus the parallax of the nearest points
	struct View
	{
		int id = -1;
		float pos[3] = {0, 0, 0};
		std::function<bool(const double p[3], double &px, double &py)> project;
		std::vector<float> dir;     //!< per vertex, unit, device frame
		std::vector<float> range;   //!< per vertex, the last distance (where FromGrid starts)
		std::vector<int32_t> at;    //!< the vertex's pixel of the rectified picture; -1: outside it, -2: not needed
		std::vector<float> scale;   //!< disparity (1/16 pixel) -> inverse distance, there
		std::vector<uint16_t> steady, disp; //!< the camera's disparity picture: eased; and its near side widened
		std::vector<float> near_, splat;    //!< top cameras: per vertex, the nearest point carried there (inverse distance, 0 = none)
		std::vector<uint16_t> out;
	} view_[4];
	std::vector<uint16_t> raw_, mid_;
	Params params_;
	StereoDense::Params gp_;
	bool configured_ = false;

	static inline void Sort2(uint16_t &a, uint16_t &b)
	{
		const uint16_t lo = std::min(a, b), hi = std::max(a, b);
		a = lo, b = hi;
	}

	void Steady(const StereoDenseRig &rig, const uint16_t *disp, const uint16_t *hint, View &w)
	{
		const int W = rig.Width(), H = rig.Height(), n = W * H;
		raw_.resize(n), mid_.resize(n), w.disp.resize(n);
		for (int i = 0; i < n; i++)
			raw_[i] = disp[i] ? disp[i] : hint[i];
		// 3 x 3 median (Smith's exchange network, a row at a time). An unknown pixel (0) sorts as far away
		mid_ = raw_;
		for (int y = 1; y + 1 < H; y++) {
			const uint16_t *a = &raw_[(y - 1) * W], *b = a + W, *c = b + W;
			uint16_t *o = &mid_[y * W];
			for (int x = 1; x + 1 < W; x++) {
				uint16_t p0 = a[x - 1], p1 = a[x], p2 = a[x + 1], p3 = b[x - 1], p4 = b[x], p5 = b[x + 1], p6 = c[x - 1], p7 = c[x], p8 = c[x + 1];
				Sort2(p1, p2), Sort2(p4, p5), Sort2(p7, p8), Sort2(p0, p1), Sort2(p3, p4), Sort2(p6, p7), Sort2(p1, p2), Sort2(p4, p5), Sort2(p7, p8);
				Sort2(p0, p3), Sort2(p5, p8), Sort2(p4, p7), Sort2(p3, p6), Sort2(p1, p4), Sort2(p2, p5), Sort2(p4, p7), Sort2(p4, p2), Sort2(p6, p4), Sort2(p4, p2);
				o[x] = p4;
			}
		}
		if (w.steady.size() != (size_t)n)
			w.steady = mid_;
		const float ease = params_.ease, most = params_.easeMax;
		for (int i = 0; i < n; i++) {
			const float now = mid_[i], was = w.steady[i], d = now - was;
			const bool take = (d > most) | (d < -most) | (now == 0) | (was == 0);
			w.steady[i] = (uint16_t)(take ? now : was + ease * d + 0.5f);
		}
		// the near side a pixel wider, along the rows then across them
		for (int y = 0; y < H; y++) {
			const uint16_t *s = &w.steady[y * W];
			uint16_t *o = &raw_[y * W];
			o[0] = s[0], o[W - 1] = s[W - 1];
			for (int x = 1; x + 1 < W; x++)
				o[x] = std::max(s[x], std::max(s[x - 1], s[x + 1]));
		}
		for (int y = 0; y < H; y++) {
			const uint16_t *b = &raw_[y * W], *a = y ? b - W : b, *c = y + 1 < H ? b + W : b;
			uint16_t *o = &w.disp[y * W];
			for (int x = 0; x < W; x++)
				o[x] = std::max(b[x], std::max(a[x], c[x]));
		}
	}

	// the near points of a bottom camera, where the top camera of its side sees them
	void Carry(const StereoDenseRig &rig, const View &from, View &w)
	{
		const int W = rig.Width(), H = rig.Height();
		const float fb = (float)(rig.Focal() * rig.Baseline() * 16), most = params_.nearInverse * fb;
		w.splat.assign(kVerts, 0);
		for (int y = 0; y < H; y++) {
			const float *ray = rig.Rays(0) + (size_t)y * W * 3;
			for (int x = 0; x < W; x++) {
				const uint16_t d = from.disp[y * W + x];
				if (d < most) // (rectified depth, a little under the distance)
					continue;
				const float z = fb / d;
				const double p[3] = {from.pos[0] + ray[x] * z, from.pos[1] + ray[W + x] * z, from.pos[2] + ray[2 * W + x] * z};
				double px, py;
				if (!w.project(p, px, py))
					continue;
				const int vx = (int)(px / kStep + 0.5), vy = (int)(py / kStep + 0.5);
				if (px < 0 || py < 0 || vx >= kCols || vy >= kRows)
					continue;
				const float q[3] = {(float)p[0] - w.pos[0], (float)p[1] - w.pos[1], (float)p[2] - w.pos[2]};
				float &o = w.splat[vy * kCols + vx];
				o = std::max(o, 1 / sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]));
			}
		}
		w.near_.assign(kVerts, 0);
		for (int y = 0; y < kRows; y++)
			for (int x = 0; x < kCols; x++) {
				float v = 0;
				for (int yy = std::max(0, y - 1); yy <= std::min(kRows - 1, y + 1); yy++)
					for (int xx = std::max(0, x - 1); xx <= std::min(kCols - 1, x + 1); xx++)
						v = std::max(v, w.splat[yy * kCols + xx]);
				w.near_[y * kCols + x] = v;
			}
	}

	// the distance along a vertex's ray to the grid's surface: one step from the last one (an update is 1/30 s later)
	float FromGrid(const float *grid, const float *m, View &w, int i)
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
		return w.range[i];
	}
};
