// The semi-global matcher (stereo_sgm.h) against a direct implementation of the same formulas (plain loops over whole
// arrays, no row tricks, no NEON): the same bits are required, so the headset's NEON code and the plain code a PC runs are
// both checked by whoever runs this. Then two pictures with a known answer.
#include "stereo_sgm.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

static uint32_t seed = 1;
static uint32_t Rand() { return seed = seed * 1664525u + 1013904223u, seed >> 8; }

typedef std::vector<uint8_t> Img;

struct Direct
{
	int W, H, D;
	SgmMatcher::Params p;
	std::vector<int> cost, sum;

	int Census(const Img &a, int x, int y, int k) const
	{
		const int i = k < 4 ? k : k + 1, xx = std::max(0, std::min(W - 1, x + i % 3 - 1)), yy = std::max(0, std::min(H - 1, y + i / 3 - 1));
		return a[yy * W + xx] + p.censusMargin < a[y * W + x];
	}
	void Run(const Img &l, const Img &r, const Img &il, const Img &ir, std::vector<uint16_t> &disp, Img &conf)
	{
		std::vector<int> cl((size_t)W * H * 8), cr(cl.size()), raw((size_t)W * H * D);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++)
				for (int k = 0; k < 8; k++)
					cl[(y * W + x) * 8 + k] = Census(l, x, y, k), cr[(y * W + x) * 8 + k] = Census(r, x, y, k);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++)
				for (int d = 0; d < D; d++) {
					int n = SgmMatcher::kNeutral;
					if (x - d >= 0 && il[y * W + x] && ir[y * W + x - d]) {
						n = 0;
						for (int k = 0; k < 8; k++)
							n += 3 * (cl[(y * W + x) * 8 + k] != cr[(y * W + x - d) * 8 + k]);
					}
					raw[(y * W + x) * D + d] = n;
				}
		cost.assign(raw.size(), 0), sum.assign(raw.size(), 0);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++)
				for (int d = 0; d < D; d++) {
					int n = 0;
					for (int b = -1; b <= 1; b++)
						for (int a = -1; a <= 1; a++)
							n += raw[(std::max(0, std::min(H - 1, y + b)) * W + std::max(0, std::min(W - 1, x + a))) * D + d];
					cost[(y * W + x) * D + d] = n / 4;
				}
		const int dir[5][2] = {{1, 0}, {-1, 0}, {0, 1}, {1, 1}, {-1, 1}};
		for (const int *q : dir) {
			std::vector<int> path(raw.size()), low((size_t)W * H);
			for (int y = 0; y < H; y++)
				for (int n = 0; n < W; n++) {
					const int x = q[0] < 0 ? W - 1 - n : n, px = x - q[0], py = y - q[1], at = y * W + x, from = py * W + px;
					const bool start = px < 0 || px >= W || py < 0;
					const int jump = start ? 0 : std::max(p.p2min, p.p2 - p.p2slope * abs(l[at] - l[from]));
					low[at] = 1 << 20;
					for (int d = 0; d < D; d++) {
						int v = 0;
						if (!start) {
							v = std::min(path[from * D + d], low[from] + jump);
							if (d > 0)
								v = std::min(v, path[from * D + d - 1] + p.p1);
							if (d < D - 1)
								v = std::min(v, path[from * D + d + 1] + p.p1);
							v -= low[from];
						}
						path[at * D + d] = v + cost[at * D + d], low[at] = std::min(low[at], path[at * D + d]);
						sum[at * D + d] += path[at * D + d];
					}
				}
		}
		disp.assign((size_t)W * H, 0), conf.assign((size_t)W * H, 0);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				const int *s = &sum[(y * W + x) * D];
				int d = 0, second = 0xFFFF;
				for (int i = 1; i < D; i++)
					if (s[i] < s[d])
						d = i;
				for (int i = 0; i < D; i++)
					if (abs(i - d) > 1)
						second = std::min(second, s[i]);
				if (!il[y * W + x] || x - d < 0 || !ir[y * W + x - d])
					continue;
				int back = 0, best = 1 << 20; // the right pixel's own winner
				for (int i = 0; i < D && x - d + i < W; i++)
					if (sum[(y * W + x - d + i) * D + i] < best)
						best = sum[(y * W + x - d + i) * D + i], back = i;
				if (abs(back - d) > p.lrTolerance)
					continue;
				float pos = (float)d;
				if (d > 0 && d < D - 1 && s[d - 1] - 2 * s[d] + s[d + 1] > 0)
					pos += std::max(-0.5f, std::min(0.5f, 0.5f * (s[d - 1] - s[d + 1]) / (float)(s[d - 1] - 2 * s[d] + s[d + 1])));
				disp[y * W + x] = (uint16_t)std::max(1.0f, pos * 16 + 0.5f);
				const int diff = second - s[d];
				if (diff >= p.margin && diff >= p.uniqueness * s[d])
					conf[y * W + x] = (uint8_t)std::max(1.0f, std::min(255.0f, 255.0f * diff / (0.5f * s[d] + 16)));
			}
	}
};

// a textured pair: blocks at random disparities, gray noise of +-`noise`
static void MakePair(int W, int H, int D, int noise, Img &l, Img &r, Img &il, Img &ir)
{
	Img tex((size_t)(W + 64) * H);
	for (uint8_t &v : tex)
		v = (uint8_t)(Rand() % 5 ? 90 + Rand() % 40 : Rand());
	int at[8][8];
	for (auto &q : at)
		for (int &v : q)
			v = Rand() % D;
	l.assign((size_t)W * H, 0), r = l, il.assign((size_t)W * H, 255), ir = il;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			const int d = at[y * 8 / H][x * 8 / W];
			r[y * W + x] = (uint8_t)std::min(255, (int)tex[y * (W + 64) + x] + (int)(Rand() % (2 * noise + 1)));
			l[y * W + x] = (uint8_t)std::min(255, (int)tex[y * (W + 64) + std::max(0, x - d)] + (int)(Rand() % (2 * noise + 1)));
			if ((x - W / 2) * (x - W / 2) + (y - H / 2) * (y - H / 2) > W * W / 5)
				(x & 1 ? il : ir)[y * W + x] = 0;
		}
}

int main()
{
	bool same = true;
	int runs = 0;
	for (int c = 0; c < 12; c++) {
		Direct ref;
		ref.W = 40 + Rand() % 60, ref.H = 20 + Rand() % 30, ref.D = 16 * (1 + c % 4);
		if (c >= 8)
			ref.p.censusMargin = 1, ref.p.p1 = 9, ref.p.p2 = 60, ref.p.p2min = 20, ref.p.p2slope = 3, ref.p.margin = 0;
		Img l, r, il, ir, confA, confB((size_t)ref.W * ref.H), own((size_t)ref.W * ref.H);
		std::vector<uint16_t> a, b((size_t)ref.W * ref.H);
		SgmMatcher m;
		m.Configure(ref.p, ref.W, ref.H, ref.D - 3);
		same = same && m.Disparities() == ref.D;
		for (int k = 0; k < 2; k++, runs++) { // twice: nothing of a frame may stay in the next
			MakePair(ref.W, ref.H, ref.D, c % 3 * 2, l, r, il, ir);
			ref.Run(l, r, il, ir, a, confA);
			m.Run(l.data(), r.data(), il.data(), ir.data(), b.data(), confB.data(), own.data());
			same = same && a == b && confA == confB;
		}
	}
	printf("%d random pairs\n", runs);
	CHECK("the same disparities and confidences as the direct implementation, bit for bit", same);

	{ // a textured square 12 pixels nearer in front of a wall whose middle has no texture at all
		const int W = 96, H = 64;
		Img tex((size_t)(W + 32) * H), l((size_t)W * H), r(l), in((size_t)W * H, 255), conf((size_t)W * H), own((size_t)W * H);
		for (uint8_t &v : tex)
			v = (uint8_t)(60 + Rand() % 60);
		auto wall = [&](int x, int y) { return x > 24 && x < 72 && y > 8 && y < 56 ? 100 : tex[y * (W + 32) + x]; };
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				const bool front = y >= 24 && y < 40, inL = front && x >= 46 && x < 62, inR = front && x + 14 >= 46 && x + 14 < 62;
				l[y * W + x] = (uint8_t)(inL ? 130 + tex[y * (W + 32) + x] : wall(x, y));
				r[y * W + x] = (uint8_t)(inR ? 130 + tex[y * (W + 32) + x + 14] : wall(x + 2, y));
			}
		SgmMatcher m;
		m.Configure(SgmMatcher::Params(), W, H, 32);
		std::vector<uint16_t> d((size_t)W * H);
		m.Run(l.data(), r.data(), in.data(), in.data(), d.data(), conf.data(), own.data());
		int square = 0, squareOk = 0, flat = 0, flatWrong = 0, misfit = 0;
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				const int q = d[y * W + x];
				if (y >= 26 && y < 38 && x >= 48 && x < 60)
					square++, squareOk += abs(q - 14 * 16) <= 8 && conf[y * W + x], misfit += own[y * W + x];
				if (y > 12 && y < 20 && x > 30 && x < 66)
					flat++, flatWrong += conf[y * W + x] && abs(q - 2 * 16) > 16;
			}
		printf("square %d of %d, wrong in the flat part %d of %d\n", squareOk, square, flatWrong, flat);
		CHECK("the square in front has its own depth", squareOk > square * 9 / 10);
		CHECK("the two pictures fit there: under a census bit a pixel", misfit < square * 9 / 4);
		CHECK("where there is no texture, nothing wrong is claimed", flatWrong == 0);
	}
	{ // (2728 of 3744 with the 5x5 census and the prices until 2026-12-23) a forearm: 9 pixels wide, 8 pixels nearer than the wall at the top and 24 at the bottom, little texture, both pictures' noise
		const int W = 128, H = 60;
		Img tex((size_t)(W + 64) * H), l((size_t)W * H), r(l), in((size_t)W * H, 255), conf(l), own(l);
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W + 64; x++)
				tex[y * (W + 64) + x] = (uint8_t)(Rand() % 24);
		int right = 0, all = 0;
		for (int turn = 0; turn < 8; turn++) {
			auto arm = [&](int x, int y, int shift) { const int u = x + shift - 60 - y / 8; return u >= 0 && u < 9 ? 128 + tex[y * (W + 64) + 100 + u] / 6 : -1; };
			for (int y = 0; y < H; y++)
				for (int x = 0; x < W; x++) {
					const int d = 10 + y * 16 / H, a = arm(x, y, 0), b = arm(x, y, d);
					l[y * W + x] = (uint8_t)((a >= 0 ? a : 100 + tex[y * (W + 64) + x]) + Rand() % 4);
					r[y * W + x] = (uint8_t)((b >= 0 ? b : 100 + tex[y * (W + 64) + x + 2]) + Rand() % 4);
				}
			SgmMatcher m;
			m.Configure(SgmMatcher::Params(), W, H, 48);
			std::vector<uint16_t> d((size_t)W * H);
			m.Run(l.data(), r.data(), in.data(), in.data(), d.data(), conf.data(), own.data());
			for (int y = 4; y < H - 4; y++)
				for (int x = 0; x < W; x++)
					if (arm(x, y, 0) >= 0)
						all++, right += abs(d[y * W + x] - (10 + y * 16 / H) * 16) <= 16;
		}
		printf("a slanted forearm: %d of %d pixels right\n", right, all);
		CHECK("a slanted forearm is matched as it goes", right > all * 85 / 100);
	}
	return failed ? 1 : 0;
}
