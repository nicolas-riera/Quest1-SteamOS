// Semi-global matching of one rectified stereo pair, one image row at a time (stereo_dense.cpp's matcher).
//
// Why not plain block matching (the matcher until 2026-12-17): every pixel chose its disparity alone, so a weakly textured
// surface matched nowhere, the tests dropped it and the grid filled it in from its surroundings. Semi-global matching adds
// up, along several paths through the picture, the cost of every disparity plus a price for changing it (p1 for one step,
// p2 for a jump, cheaper where the picture has an edge), so a surface takes the depth its textured parts agree on and an
// object keeps its outline. Numbers: docs/passthrough.md, "Semi-global matching".
//
// Cost: a census transform (is the neighbour darker than the centre by more than `censusMargin`, 24 neighbours of a 5x5
// window: no exposure difference matters, flat noise gives no bits), Hamming distance, summed over 3x3 pixels.
// Paths: from the left, the right, above and both upper diagonals: all that one pass from top to bottom can see. The
// three from below would need the whole cost volume in memory (1.2 MB) and a second pass, for 1 % more good pixels.
// The two cameras see different sides: a left pixel past the right one's picture at every disparity has the same cost for all of them, and
// a path that comes through such pixels brings nothing. Each row is worked on only where that is not so (Spans): about half of it
// (2026-12-23).
// The disparity is the innermost loop, 16 at a time. The NEON and the plain versions give the same bits
// (test_stereo_sgm.cpp checks them against a direct implementation).
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <vector>

#if defined(__ARM_NEON) && defined(__aarch64__)
#include <arm_neon.h>
#define SGM_NEON 1
#endif

class SgmMatcher
{
public:
	struct Params
	{
		int censusMargin = 2; //!< gray levels. With 1 (until 2026-12-23) the sensors' noise made bits on bare skin, and an arm's pieces were dropped
		                      //!< for not fitting
		int p1 = 10, p2 = 80; //!< one-step and jump penalties, in units of 4/9 of a census bit (p2 <= 80: 16-bit keys below)
		int p2min = 20;       //!< the jump's price at a strong picture edge (14 and 30 until 2026-12-23: a forearm kept the hand's distance)
		int p2slope = 7;      //!< and how much it falls per gray step between the two pixels
		float uniqueness = 0.05f; //!< (second best - best) / best must reach this, the second one outside +-1 step
		int margin = 15;          //!< and their difference this
		int lrTolerance = 1;      //!< left-right consistency, in disparity steps
	};
	static const int kNeutral = 10; //!< census distance where one of the two cameras sees nothing
	static const int kPlain = kNeutral * 9 / 4; //!< and its cost

	//! D (disparities 0 .. D-1) is rounded up to a multiple of 16, at most 64
	void Configure(const Params &p, int W, int H, int D)
	{
		p_ = p, W_ = W, H_ = H, K_ = std::max(1, std::min(4, (D + 15) / 16)), D_ = K_ * 16;
		for (int i = 0; i < 2; i++)
			census_[i].assign((size_t)3 * W * H, 0);
		for (int i = 0; i < 4; i++)
			pr_[i].assign(W + D_ + 32, 0);
		raw_.assign((size_t)3 * W * D_, 0), col_.assign((size_t)(W + 2) * D_, 0), cost_.assign((size_t)W * D_, 0);
		for (int i = 0; i < kPaths; i++)
			path_[i].assign((size_t)(W + 2) * Cell() + 16, 255), pathMin_[i].assign(W + 2, 0), jump_[i].assign(W, 0);
		sum_.assign((size_t)W * D_, 0), key_.assign(W, 0), sec_.assign(W, 0), rKey_.assign(W + D_, 0);
	}
	int Disparities() const { return D_; }

	//! left/right: W x H; inL/inR: nonzero where the camera sees the pixel. disp: Q4 disparity, 0 = none (left and right
	//! disagree); conf: 1..255, 0 = a guess: little texture, the paths carried it here from around; own: how badly the two
	//! pictures fit there by themselves, whatever the paths say (census distance over 3x3 pixels, 4 per bit and pixel / 9)
	void Run(const uint8_t *left, const uint8_t *right, const uint8_t *inL, const uint8_t *inR, uint16_t *disp, uint8_t *conf, uint8_t *own)
	{
		own_ = own;
		Census(left, census_[0].data()), Census(right, census_[1].data());
		Spans(inL, inR);
		switch (K_) {
		case 1: Rows<1>(left, inL, inR, disp, conf); break;
		case 2: Rows<2>(left, inL, inR, disp, conf); break;
		case 3: Rows<3>(left, inL, inR, disp, conf); break;
		default: Rows<4>(left, inL, inR, disp, conf); break;
		}
	}

private:
	Params p_;
	int W_ = 0, H_ = 0, D_ = 0, K_ = 0;
	// The running costs of each path, one cell of D values per pixel with 255 around it. Pixel x is cell x + 1; cells 0 and
	// W + 1 (outside the picture) stay all zero, which makes a path start with the pixel's own cost. The paths from above
	// and from the upper right are updated in place; the one from the upper left needs the old value of the cell just
	// written, so it has a previous and a current row.
	enum { kUp, kUpRight, kUpLeftA, kUpLeftB, kLine, kPaths };
	std::vector<uint8_t> path_[kPaths], pathMin_[kPaths];
	std::vector<uint8_t> jump_[kPaths]; // the jump's price per pixel: kUp, kUpRight, kUpLeftA, kLine (from x - 1)
	std::vector<uint8_t> census_[2];    // three planes of 8 bits
	std::vector<uint8_t> pr_[4];        // the right row mirrored: three census planes and the "seen" mask
	std::vector<uint8_t> raw_;          // census distances of the last three rows
	std::vector<uint8_t> col_, cost_;   // their sum, and that over three columns / 4
	std::vector<uint16_t> sum_;         // all paths, per pixel and disparity
	std::vector<uint16_t> key_, rKey_;  // the winner per left / right pixel: sum * 64 + disparity (sums stay below 1024)
	std::vector<uint16_t> sec_;         // the lowest sum outside +-1 step of the winner
	uint8_t *own_ = nullptr;            // Run's output

	struct Span
	{
		int from, to; //!< empty: from == to
	};
	std::vector<Span> span_, seen_, need_; // per row: the pixels worked on, those with a partner, those whose census distances are needed
	Span written_[kPaths] = {};            // where each path's cells are not all zero

	// The pixels of each row whose cost is not the same for every disparity: one with a partner within a pixel of it (the 3 x 3 sum), first
	// to last
	void Spans(const uint8_t *inL, const uint8_t *inR)
	{
		seen_.assign(H_, {0, 0}), span_.assign(H_, {0, 0}), need_.assign(H_, {0, 0});
		for (int y = 0; y < H_; y++) {
			const uint8_t *l = inL + (size_t)y * W_, *r = inR + (size_t)y * W_;
			for (int x = 0, last = -D_; x < W_; x++) { // last: the nearest pixel to the left that the right camera sees
				last = r[x] ? x : last;
				if (l[x] && x - last < D_)
					seen_[y] = {seen_[y].to ? seen_[y].from : x, x + 1};
			}
		}
		auto around = [&](const std::vector<Span> &of, std::vector<Span> &to) {
			for (int y = 0; y < H_; y++)
				for (int k = std::max(0, y - 1); k <= std::min(H_ - 1, y + 1); k++)
					if (of[k].from < of[k].to) {
						const Span a = {std::max(0, of[k].from - 1), std::min(W_, of[k].to + 1)};
						to[y] = to[y].from < to[y].to ? Span{std::min(to[y].from, a.from), std::max(to[y].to, a.to)} : a;
					}
		};
		around(seen_, span_), around(span_, need_);
	}
	// path i now has row span s: what it had outside is zero again
	void Written(int i, Span s)
	{
		const Span was = written_[i];
		written_[i] = s;
		if (s.from >= s.to)
			ClearCells(i, was.from, was.to);
		else
			ClearCells(i, was.from, std::min(was.to, s.from)), ClearCells(i, std::max(was.from, s.to), was.to);
	}

	uint8_t *PathCell(int i, int x) { return &path_[i][(size_t)(x + 1) * Cell() + 16]; }
	void ClearCells(int i, int from, int to)
	{
		for (int x = from; x < to; x++)
			memset(PathCell(i, x), 0, D_), pathMin_[i][x + 1] = 0;
	}
	size_t Cell() const { return (size_t)D_ + 16; }

	// Bit b of each o: whether n is under l there. On its own and with __restrict: written in place, the headset's own compiler, which
	// builds the releases, read the offsets again for every pixel in case o was over them, and did one pixel at a time. That was 31 % of
	// the depth's time there, and nothing in a bench built on the PC (perf on the headset, 2026-12-23)
	static __attribute__((noinline)) void Darker(const uint8_t *__restrict n, const uint8_t *__restrict l, int W, int b, uint8_t *__restrict o)
	{
		const uint8_t bit = (uint8_t)(1 << b);
		for (int x = 0; x < W; x++)
			o[x] |= (uint8_t)(n[x] < l[x] ? bit : 0);
	}

	void Census(const uint8_t *img, uint8_t *planes) const
	{
		static const int8_t off[24][2] = {{-2, -2}, {-1, -2}, {0, -2}, {1, -2}, {2, -2}, {-2, -1}, {-1, -1}, {0, -1},
		                                  {1, -1},  {2, -1},  {-2, 0}, {-1, 0}, {1, 0},  {2, 0},   {-2, 1},  {-1, 1},
		                                  {0, 1},   {1, 1},   {2, 1},  {-2, 2}, {-1, 2}, {0, 2},   {1, 2},   {2, 2}};
		const int W = W_, H = H_;
		const uint8_t m = (uint8_t)p_.censusMargin;
		std::vector<uint8_t> pad((size_t)5 * (W + 4)), lim(W);
		for (int y = 0; y < H; y++) {
			// the five rows of the window, the picture's edge repeated
			for (int k = 0; k < 5; k++) {
				const uint8_t *s = img + (size_t)std::max(0, std::min(H - 1, y + k - 2)) * W;
				uint8_t *d = &pad[(size_t)k * (W + 4)];
				memcpy(d + 2, s, W), d[0] = d[1] = s[0], d[W + 2] = d[W + 3] = s[W - 1];
			}
			const uint8_t *c = img + (size_t)y * W;
			for (int x = 0; x < W; x++)
				lim[x] = c[x] > m ? c[x] - m : 0; // darker by more than the margin: n < c - margin
			for (int p = 0; p < 3; p++) {
				uint8_t *o = planes + ((size_t)p * H + y) * W;
				memset(o, 0, W);
				for (int b = 0; b < 8; b++) {
					const int8_t *q = off[p * 8 + b];
					Darker(&pad[(size_t)(q[1] + 2) * (W + 4) + 2 + q[0]], lim.data(), W, b, o);
				}
			}
		}
	}

	// census distances of one row: out[x * D + d], left x against right x - d
	template <int K>
	void RawRow(int y, const uint8_t *inL, const uint8_t *inR, uint8_t *out)
	{
		const int W = W_, D = K * 16;
		const Span at_ = need_[y];
		const uint8_t *cl[3];
		for (int p = 0; p < 3; p++) {
			cl[p] = &census_[0][((size_t)p * H_ + y) * W];
			const uint8_t *s = &census_[1][((size_t)p * H_ + y) * W];
			for (int x = 0; x < W; x++)
				pr_[p][W - 1 - x] = s[x];
		}
		for (int x = 0; x < W; x++)
			pr_[3][W - 1 - x] = inR[(size_t)y * W + x] ? 255 : 0; // past the left edge (index W and up): stays 0
		for (int x = at_.from; x < at_.to; x++) {
			uint8_t *o = out + (size_t)x * D;
			if (!inL[(size_t)y * W + x]) {
				memset(o, kNeutral, D);
				continue;
			}
			const int at = W - 1 - x;
#if SGM_NEON
			const uint8x16_t a = vdupq_n_u8(cl[0][x]), b = vdupq_n_u8(cl[1][x]), c = vdupq_n_u8(cl[2][x]), nt = vdupq_n_u8(kNeutral);
			for (int k = 0; k < K; k++) {
				const int i = at + k * 16;
				uint8x16_t s = vaddq_u8(vaddq_u8(vcntq_u8(veorq_u8(a, vld1q_u8(&pr_[0][i]))), vcntq_u8(veorq_u8(b, vld1q_u8(&pr_[1][i])))),
				                        vcntq_u8(veorq_u8(c, vld1q_u8(&pr_[2][i]))));
				vst1q_u8(o + k * 16, vbslq_u8(vld1q_u8(&pr_[3][i]), s, nt));
			}
#else
			for (int d = 0; d < D; d++) {
				const int i = at + d;
				const uint32_t v = (uint32_t)(cl[0][x] ^ pr_[0][i]) << 16 | (uint32_t)(cl[1][x] ^ pr_[1][i]) << 8 | (uint32_t)(cl[2][x] ^ pr_[2][i]);
				o[d] = pr_[3][i] ? (uint8_t)__builtin_popcount(v) : (uint8_t)kNeutral;
			}
#endif
		}
	}

	// One step of N paths at one pixel: out = cost + min(prev[d], prev[d +- 1] + p1, prevMin + jump) - prevMin. out may be
	// prev. Cost <= 54 and jump <= 80: at most 134. Writes each path's minimum, and the sum of the paths to `sum` when N = 4.
	template <int K, int N>
	inline void Step(const uint8_t *cost, const uint8_t *const prev[N], const uint8_t *const prevMin[N], const uint8_t *const jump[N],
	                 uint8_t *const out[N], uint8_t *const outMin[N], uint16_t *sum) const
	{
#if SGM_NEON
		const uint8x16_t vp1 = vdupq_n_u8((uint8_t)p_.p1);
		uint8x16_t c[K], mn[4], t[4][K];
		for (int k = 0; k < K; k++)
			c[k] = vld1q_u8(cost + k * 16);
		for (int i = 0; i < N; i++) {
			const uint8x16_t vm = vld1q_dup_u8(prevMin[i]), vj = vaddq_u8(vm, vld1q_dup_u8(jump[i]));
			uint8x16_t v[K];
			for (int k = 0; k < K; k++) {
				const uint8_t *p = prev[i] + k * 16;
				const uint8x16_t side = vqaddq_u8(vminq_u8(vld1q_u8(p - 1), vld1q_u8(p + 1)), vp1);
				v[k] = vaddq_u8(vsubq_u8(vminq_u8(vminq_u8(vld1q_u8(p), side), vj), vm), c[k]);
			}
			mn[i] = v[0];
			for (int k = 0; k < K; k++)
				vst1q_u8(out[i] + k * 16, v[k]), mn[i] = vminq_u8(mn[i], v[k]), t[i][k] = v[k];
		}
		if (N == 4) {
			for (int k = 0; k < K; k++) {
				vst1q_u16(sum + k * 16, vaddq_u16(vaddl_u8(vget_low_u8(t[0][k]), vget_low_u8(t[1][k])),
				                                  vaddl_u8(vget_low_u8(t[2][k]), vget_low_u8(t[3][k]))));
				vst1q_u16(sum + k * 16 + 8, vaddq_u16(vaddl_high_u8(t[0][k], t[1][k]), vaddl_high_u8(t[2][k], t[3][k])));
			}
			uint8x16_t m = vpminq_u8(vpminq_u8(mn[0], mn[1]), vpminq_u8(mn[2], mn[3]));
			m = vpminq_u8(m, m), m = vpminq_u8(m, m);
			vst1q_lane_u8(outMin[0], m, 0), vst1q_lane_u8(outMin[1], m, 1), vst1q_lane_u8(outMin[2], m, 2), vst1q_lane_u8(outMin[3], m, 3);
		} else {
			for (int i = 0; i < N; i++)
				*outMin[i] = vminvq_u8(mn[i]);
		}
#else
		if (N == 4)
			memset(sum, 0, K * 16 * sizeof(uint16_t));
		for (int i = 0; i < N; i++) {
			const int m = *prevMin[i], j = m + *jump[i], p1 = p_.p1;
			int mn = 255, v[K * 16];
			for (int d = 0; d < K * 16; d++) {
				v[d] = std::min((int)prev[i][d], std::min((int)std::min(prev[i][d - 1], prev[i][d + 1]) + p1, j)) - m + cost[d];
				mn = std::min(mn, v[d]);
			}
			for (int d = 0; d < K * 16; d++) {
				out[i][d] = (uint8_t)v[d];
				if (N == 4)
					sum[d] = (uint16_t)(sum[d] + v[d]);
			}
			*outMin[i] = (uint8_t)mn;
		}
#endif
	}

	// the jump's price between the pixels of a row and those of `b`: p2 - p2slope per gray step, at least p2min
	void Jumps(const uint8_t *a, const uint8_t *b, int n, uint8_t *o) const
	{
		const uint8_t range = (uint8_t)std::max(0, p_.p2 - p_.p2min), slope = (uint8_t)std::max(1, p_.p2slope), top = (uint8_t)p_.p2;
		const uint8_t cap = (uint8_t)std::min(255 / slope, range / slope + 1);
		for (int x = 0; x < n; x++) {
			uint8_t g = (uint8_t)(a[x] > b[x] ? a[x] - b[x] : b[x] - a[x]);
			g = g < cap ? g : cap;
			uint8_t f = (uint8_t)(g * slope);
			o[x] = (uint8_t)(top - (f < range ? f : range));
		}
	}

	template <int K>
	void Rows(const uint8_t *left, const uint8_t *inL, const uint8_t *inR, uint16_t *disp, uint8_t *conf)
	{
		const int W = W_, H = H_, D = K * 16;
		memset(disp, 0, (size_t)W * H * sizeof(uint16_t)), memset(conf, 0, (size_t)W * H);
		RawRow<K>(0, inL, inR, &raw_[0]);
		if (H > 1)
			RawRow<K>(1, inL, inR, &raw_[(size_t)W * D]);
		for (int y = 0; y < H; y++) {
			const Span at = span_[y];
			// the 3x3 sum of the census distances (the picture's edge repeated), / 4
			if (y > 0 && y + 1 < H)
				RawRow<K>(y + 1, inL, inR, &raw_[(size_t)((y + 1) % 3) * W * D]);
			{
				const uint8_t *a = &raw_[(size_t)(std::max(0, y - 1) % 3) * W * D], *b = &raw_[(size_t)(y % 3) * W * D],
				              *c = &raw_[(size_t)(std::min(H - 1, y + 1) % 3) * W * D];
				uint8_t *s = &col_[D];
				const int first = std::max(0, at.from - 1), end = std::min(W, at.to + 1);
				for (int i = first * D, n = end * D; i < n; i++)
					s[i] = (uint8_t)(a[i] + b[i] + c[i]);
				if (first == 0)
					memcpy(&col_[0], s, D);
				if (end == W)
					memcpy(&col_[(size_t)(W + 1) * D], &col_[(size_t)W * D], D);
				uint8_t *o = cost_.data();
				for (int i = at.from * D, n = at.to * D; i < n; i++)
					o[i] = (uint8_t)((uint8_t)(s[i - D] + s[i] + s[i + D]) >> 2);
			}
			const uint8_t *img = left + (size_t)y * W, *up = y ? img - W : img;
			Jumps(img, up, W, &jump_[kUp][0]);
			Jumps(img, up + 1, W - 1, &jump_[kUpRight][0]);
			Jumps(img + 1, up, W - 1, &jump_[kUpLeftA][1]);
			Jumps(img + 1, img, W - 1, &jump_[kLine][1]);
			if (y == 0)
				for (int i = 0; i < kPaths; i++)
					ClearCells(i, -1, W + 1), written_[i] = {0, 0};
			// left to right: the path along the row and the three from the row above
			const int ul = kUpLeftA + (y & 1), ulPrev = kUpLeftA + (~y & 1);
			ClearCells(kLine, at.from - 1, at.from), ClearCells(kLine, at.to, at.to + 1); // (the path along the row starts at its ends)
			for (int x = at.from; x < at.to; x++) {
				const uint8_t *const prev[4] = {PathCell(kUp, x), PathCell(kUpRight, x + 1), PathCell(ulPrev, x - 1), PathCell(kLine, x - 1)};
				const uint8_t *const pmin[4] = {&pathMin_[kUp][x + 1], &pathMin_[kUpRight][x + 2], &pathMin_[ulPrev][x], &pathMin_[kLine][x]};
				const uint8_t *const jump[4] = {&jump_[kUp][x], &jump_[kUpRight][x], &jump_[kUpLeftA][x], &jump_[kLine][x]};
				uint8_t *const out[4] = {PathCell(kUp, x), PathCell(kUpRight, x), PathCell(ul, x), PathCell(kLine, x)};
				uint8_t *const omin[4] = {&pathMin_[kUp][x + 1], &pathMin_[kUpRight][x + 1], &pathMin_[ul][x + 1], &pathMin_[kLine][x + 1]};
				Step<K, 4>(&cost_[(size_t)x * D], prev, pmin, jump, out, omin, &sum_[(size_t)x * D]);
			}
			// right to left: the last path, then the sums are complete and the winners are taken
			for (int i : {(int)kUp, (int)kUpRight, ul})
				Written(i, at);
			// a right pixel's winner may be a left one outside the span, whose cost is the same for all disparities: kPlain on each of the five
			// paths, and the first such disparity
			for (int x = 0; x < W; x++) {
				const int d = x < at.from || x >= at.to ? 0 : at.to - x;
				rKey_[W - 1 - x] = d < D && x + d < W ? (uint16_t)(5 * kPlain << 6 | d) : (uint16_t)0xFFFF;
			}
			uint8_t flat = (uint8_t)p_.p2;
			for (int x = at.to - 1; x >= at.from; x--) {
				const uint8_t *const prev[1] = {PathCell(kLine, x + 1)}, *const pmin[1] = {&pathMin_[kLine][x + 2]};
				const uint8_t *const jump[1] = {x + 1 < W ? &jump_[kLine][x + 1] : &flat};
				uint8_t *const out[1] = {PathCell(kLine, x)}, *const omin[1] = {&pathMin_[kLine][x + 1]};
				Step<K, 1>(&cost_[(size_t)x * D], prev, pmin, jump, out, omin, nullptr);
				Winners<K>(&sum_[(size_t)x * D], out[0], x);
			}
			const uint8_t *il = inL + (size_t)y * W, *ir = inR + (size_t)y * W;
			uint16_t *od = disp + (size_t)y * W;
			uint8_t *oc = conf + (size_t)y * W;
			for (int x = at.from; x < at.to; x++) {
				const int d = key_[x] & 63, b = key_[x] >> 6, diff = sec_[x] - b;
				if (!il[x] || x - d < 0 || !ir[x - d] || abs((int)(rKey_[W - 1 - x + d] & 63) - d) > p_.lrTolerance)
					continue;
				float pos = (float)d;
				if (d > 0 && d < D - 1) {
					const uint16_t *q = &sum_[(size_t)x * D + d];
					const float a = q[-1], e = q[1], den = a - 2.0f * b + e;
					if (den > 0)
						pos += std::max(-0.5f, std::min(0.5f, 0.5f * (a - e) / den));
				}
				od[x] = (uint16_t)std::max(1.0f, pos * 16 + 0.5f);
				own_[(size_t)y * W + x] = cost_[(size_t)x * D + d];
				if (diff >= p_.margin && diff >= p_.uniqueness * b)
					oc[x] = (uint8_t)std::max(1.0f, std::min(255.0f, 255.0f * diff / (0.5f * b + 16)));
			}
		}
	}

	// Adds the last path to the sums of pixel x, then: the lowest sum (the first on ties), the lowest one outside +-1 step
	// of it, and each right pixel's own lowest (right x - d). A sum and its disparity travel as one key.
	template <int K>
	inline void Winners(uint16_t *s, const uint8_t *last, int x)
	{
		const int D = K * 16;
		uint16_t *rk = &rKey_[W_ - 1 - x];
#if SGM_NEON
		static const uint16_t kIndex[64] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
		                                    22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43,
		                                    44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63};
		uint16x8_t v[2 * K], at[2 * K], mn = vdupq_n_u16(0xFFFF);
		for (int k = 0; k < K; k++) {
			const uint8x16_t l = vld1q_u8(last + k * 16);
			v[2 * k] = vaddw_u8(vld1q_u16(s + k * 16), vget_low_u8(l));
			v[2 * k + 1] = vaddw_high_u8(vld1q_u16(s + k * 16 + 8), l);
		}
		for (int o = 0; o < 2 * K; o++) {
			at[o] = vld1q_u16(kIndex + o * 8);
			const uint16x8_t key = vsliq_n_u16(at[o], v[o], 6);
			vst1q_u16(s + o * 8, v[o]);
			mn = vminq_u16(mn, key);
			vst1q_u16(rk + o * 8, vminq_u16(vld1q_u16(rk + o * 8), key));
		}
		mn = vpminq_u16(mn, mn), mn = vpminq_u16(mn, mn), mn = vpminq_u16(mn, mn); // the lowest key in every lane
		vst1q_lane_u16(&key_[x], mn, 0);
		const uint16x8_t d = vandq_u16(mn, vdupq_n_u16(63)), one = vdupq_n_u16(1);
		uint16x8_t second = vdupq_n_u16(0xFFFF);
		for (int o = 0; o < 2 * K; o++)
			second = vminq_u16(second, vorrq_u16(v[o], vcleq_u16(vabdq_u16(at[o], d), one)));
		second = vpminq_u16(second, second), second = vpminq_u16(second, second), second = vpminq_u16(second, second);
		vst1q_lane_u16(&sec_[x], second, 0);
#else
		uint16_t best = 0xFFFF, sec = 0xFFFF;
		for (int d = 0; d < D; d++) {
			s[d] = (uint16_t)(s[d] + last[d]);
			const uint16_t key = (uint16_t)(s[d] << 6 | d);
			best = std::min(best, key), rk[d] = std::min(rk[d], key);
		}
		for (int d = 0; d < D; d++)
			if (abs(d - (best & 63)) > 1)
				sec = std::min(sec, s[d]);
		key_[x] = best, sec_[x] = sec;
#endif
		(void)D;
	}
};
