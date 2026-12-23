// A surface through known values, from coarse to fine: between them every cell is the mean of its neighbours, by how strongly
// each two are linked. The passthrough's depth fills what it can't measure with it (stereo_dense.cpp, camera_views.h): the links
// are weak where the camera's picture changes, so that a bare wall gets the distance of the wall's other parts, and not that of
// the hand in front of it.
#pragma once

#include <stddef.h>

#include <algorithm>
#include <vector>

class Membrane
{
public:
	void Configure(int w, int h)
	{
		levels_.clear();
		for (int x = w, y = h;; x = (x + 1) / 2, y = (y + 1) / 2) {
			Level l;
			l.w = x, l.h = y;
			for (std::vector<float> *v : {&l.v, &l.n, &l.gx, &l.gy, &l.x, &l.b})
				v->assign((size_t)x * y, 0);
			l.row.assign(x, 0);
			levels_.push_back(l);
			if (x <= 4 || y <= 4)
				break;
		}
	}
	bool Configured() const { return !levels_.empty(); }
	float *Value() { return levels_[0].v.data(); }   //!< to fill: what is known of each cell, times its weight
	float *Weight() { return levels_[0].n.data(); }  //!< its weight, over 0 everywhere
	//! The links, from a gray level per cell (any scale): 1 between two alike, half at 0.64 x line apart, never under leak
	void Links(const float *gray, float line, float leak)
	{
		Level &l = levels_[0];
		const float per = 1 / line;
		const int W = l.w, H = l.h;
		inside_.resize((size_t)W * H);
		for (int y = 0; y < H; y++) {
			const float *g = gray + y * W;
			float *gx = &l.gx[y * W], *gy = &l.gy[y * W], *in = &inside_[y * W];
			for (int x = 0; x + 1 < W; x++) {
				const float a = (g[x + 1] - g[x]) * per, p = 1 / (1 + a * a);
				gx[x] = p * p + leak;
			}
			gx[W - 1] = 0;
			for (int x = 0; y + 1 < H && x < W; x++) {
				const float a = (g[x + W] - g[x]) * per, p = 1 / (1 + a * a);
				gy[x] = p * p + leak;
			}
			const float *down = y + 1 < H ? gy : gy - W, *up = y ? gy - W : gy;
			for (int x = 0; x < W; x++)
				in[x] = down[x] < up[x] ? down[x] : up[x];
			for (int x = 0; x + 1 < W; x++)
				in[x] = in[x] < gx[x] ? in[x] : gx[x];
			for (int x = 1; x < W; x++)
				in[x] = in[x] < gx[x - 1] ? in[x] : gx[x - 1];
		}
	}
	//! How far a cell is from any line of the picture (after Links): 1 = all its neighbours look like it, 0 = one does not at all.
	//! What is measured beside a line may be the other side's: the matcher's window is wider than a cell
	float Inside(int i) const { return inside_[i]; }
	const float *Solve(int passes)
	{
		const int top = (int)levels_.size() - 1;
		for (int k = 1; k <= top; k++) {
			const Level &a = levels_[k - 1];
			Level &b = levels_[k];
			for (std::vector<float> *v : {&b.v, &b.n, &b.gx, &b.gy})
				std::fill(v->begin(), v->end(), 0.0f);
			for (int y = 0; y < a.h; y++) { // two cells of a row at a time, without a branch: it runs four at a time then
				const float *v = &a.v[y * a.w], *n = &a.n[y * a.w], *gx = &a.gx[y * a.w], *gy = &a.gy[y * a.w];
				float *bv = &b.v[y / 2 * b.w], *bn = &b.n[y / 2 * b.w], *bx = &b.gx[y / 2 * b.w], *by = &b.gy[y / 2 * b.w];
				const int half = a.w / 2, last = a.w - 1;
				for (int x = 0; x < half; x++)
					bv[x] += v[2 * x] + v[2 * x + 1];
				for (int x = 0; x < half; x++)
					bn[x] += n[2 * x] + n[2 * x + 1];
				for (int x = 0; x < half; x++) // the two fine links across the line between two coarse cells
					bx[x] += 0.5f * gx[2 * x + 1];
				for (int x = 0; (y & 1) && x < half; x++)
					by[x] += 0.5f * (gy[2 * x] + gy[2 * x + 1]);
				if (a.w & 1)
					bv[half] += v[last], bn[half] += n[last], by[half] += y & 1 ? 0.5f * gy[last] : 0;
			}
		}
		for (int k = top; k >= 0; k--) {
			Level &a = levels_[k];
			if (k == top) {
				for (size_t i = 0; i < a.x.size(); i++)
					a.x[i] = a.v[i] / a.n[i];
			} else {
				const Level &c = levels_[k + 1];
				for (int y = 0; y < a.h; y++) {
					const float *from = &c.x[y / 2 * c.w];
					float *to = &a.x[y * a.w];
					for (int x = 0; x < a.w / 2; x++)
						to[2 * x] = from[x], to[2 * x + 1] = from[x];
					if (a.w & 1)
						to[a.w - 1] = from[a.w / 2];
				}
			}
			Whole(a);
			for (int pass = 0; pass < passes; pass++)
				Relax(a);
		}
		return levels_[0].x.data();
	}

private:
	struct Level
	{
		int w, h;
		std::vector<float> v, n, gx, gy, x; //!< what is known, its weight, the links to the right and down, the surface
		std::vector<float> b, row;         //!< 1 / (the weight and all the links of a cell); a row of sums
	};
	std::vector<Level> levels_;
	std::vector<float> inside_;

	static void Whole(Level &l)
	{
		const int W = l.w;
		for (int y = 0; y < l.h; y++) {
			l.gx[y * W + W - 1] = 0;
			const float *n = &l.n[y * W], *gx = &l.gx[y * W], *gd = &l.gy[y * W];
			float *b = &l.b[y * W];
			for (int i = 0; i < W; i++)
				b[i] = n[i] + gx[i];
			for (int i = 1; i < W; i++)
				b[i] += gx[i - 1];
			if (y + 1 < l.h)
				for (int i = 0; i < W; i++)
					b[i] += gd[i];
			if (y)
				for (int i = 0; i < W; i++)
					b[i] += gd[i - W];
			for (int i = 0; i < W; i++)
				b[i] = 1 / b[i];
		}
	}

	static void Relax(Level &l)
	{
		const int W = l.w;
		float *sum = l.row.data();
		for (int half = 0; half < 2; half++) // every other row, then the rows between with the new ones around them
			for (int y = half; y < l.h; y += 2) {
				const float *v = &l.v[y * W], *gx = &l.gx[y * W], *gd = &l.gy[y * W], *b = &l.b[y * W];
				float *x = &l.x[y * W];
				for (int i = 0; i < W; i++)
					sum[i] = v[i];
				for (int i = 0; i + 1 < W; i++)
					sum[i] += gx[i] * x[i + 1];
				if (y + 1 < l.h)
					for (int i = 0; i < W; i++)
						sum[i] += gd[i] * x[W + i];
				if (y)
					for (int i = 0; i < W; i++)
						sum[i] += gd[i - W] * x[i - W];
				float left = 0; // along the row, each with the new one before it
				for (int i = 0; i < W; i++)
					x[i] = sum[i] * b[i] + left, left = i + 1 < W ? gx[i] * x[i] * b[i + 1] : 0;
			}
	}
};
