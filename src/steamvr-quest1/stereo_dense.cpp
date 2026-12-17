#include "stereo_dense.h"

#include <math.h>
#include <string.h>

#include <algorithm>
#include <chrono>

#include "fast_atan2.h"
#include "stereo_sgm.h"

namespace
{
double NowMs()
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

inline double Dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline void Cross(const double a[3], const double b[3], double o[3])
{
	o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}
inline bool Normalize(double v[3])
{
	double n = sqrt(Dot(v, v));
	if (n < 1e-12)
		return false;
	v[0] /= n, v[1] /= n, v[2] /= n;
	return true;
}
} // namespace

// ---- StereoDenseRig ------------------------------------------------------------------------------------------------

StereoDenseRig::StereoDenseRig() {}
StereoDenseRig::~StereoDenseRig() {}

bool StereoDenseRig::Configure(const Params &p, ProjectFn left, ProjectFn right, const double tl[3], const double tr[3],
                               const double viewDir[3], int imageW, int imageH)
{
	params_ = p;
	if (!left || !right || p.rectW < 64 || p.rectH < 32 || p.rowPixels < 1 || p.focal <= 1 || p.nearM <= 0 || imageW < 64 ||
	    imageH < 64)
		return false;
	pixels_ = 0;
	W_ = p.rectW, H_ = p.rectH, rawW_ = imageW, rawH_ = imageH;
	double b[3] = {tr[0] - tl[0], tr[1] - tl[1], tr[2] - tl[2]};
	B_ = sqrt(Dot(b, b));
	if (B_ < 0.01)
		return false;
	memcpy(tl_, tl, sizeof(tl_)), memcpy(tr_, tr, sizeof(tr_));
	for (int i = 0; i < 3; i++)
		ex_[i] = b[i] / B_;
	double z[3] = {viewDir[0], viewDir[1], viewDir[2]};
	double zb = Dot(z, ex_);
	for (int i = 0; i < 3; i++)
		z[i] -= zb * ex_[i];
	if (!Normalize(z))
		return false;
	memcpy(ez_, z, sizeof(ez_));
	Cross(ez_, ex_, ey_); // x right, y down, z forward
	cx_ = W_ / 2.0, cy_ = H_ / 2.0, fx_ = p.focal, fy_ = p.focal / p.rowPixels;
	matcher_.reset(new SgmMatcher);
	matcher_->Configure(SgmMatcher::Params(), W_, H_, std::min(p.maxDisparities, (int)ceil(p.focal * B_ / p.nearM) + 2));
	D_ = matcher_->Disparities();

	const int hw = rawW_ / 2, hh = rawH_ / 2;
	for (int side = 0; side < 2; side++) {
		Map &m = side ? mapR_ : mapL_;
		const ProjectFn &fn = side ? right : left;
		const double *t = side ? tr : tl;
		const int taps = H_ * p.rowPixels;
		m.idx.assign((size_t)W_ * taps, -1);
		m.wx.assign((size_t)W_ * taps, 0);
		m.wy.assign((size_t)W_ * taps, 0);
		for (int y = 0; y < taps; y++)
			for (int x = 0; x < W_; x++) {
				double u = (x + 0.5 - cx_) / p.focal, v = (y + 0.5 - taps / 2.0) / p.focal, dir[3], pt[3];
				for (int i = 0; i < 3; i++)
					dir[i] = u * ex_[i] + v * ey_[i] + ez_[i];
				Normalize(dir);
				for (int i = 0; i < 3; i++)
					pt[i] = t[i] + 1000 * dir[i]; // a far point: the direction as seen from this camera
				double px, py;
				if (!fn(pt, px, py))
					continue;
				// raw pixel centres at integers; the half-size image's pixel k covers raw 2k and 2k+1
				double hx = (px - 0.5) / 2, hy = (py - 0.5) / 2;
				int x0 = (int)floor(hx), y0 = (int)floor(hy);
				if (x0 < 0 || y0 < 0 || x0 + 1 >= hw || y0 + 1 >= hh)
					continue;
				size_t i = (size_t)y * W_ + x;
				m.idx[i] = y0 * hw + x0;
				m.wx[i] = (uint8_t)std::min(255.0, (hx - x0) * 256);
				m.wy[i] = (uint8_t)std::min(255.0, (hy - y0) * 256);
			}
		std::vector<uint8_t> &in = side ? inR_ : inL_; // every tap must see something
		in.assign((size_t)W_ * H_, 1);
		for (int i = 0; i < W_ * taps; i++)
			if (m.idx[i] < 0)
				in[(size_t)(i / W_ / p.rowPixels) * W_ + i % W_] = 0;
	}
	hl_.assign((size_t)hw * hh, 0), hr_.assign((size_t)hw * hh, 0);
	rl_.assign((size_t)W_ * H_, 0), rr_.assign((size_t)W_ * H_, 0);
	line_.assign(W_, 0);
	disp_.assign((size_t)W_ * H_, 0), conf_.assign((size_t)W_ * H_, 0), own_.assign((size_t)W_ * H_, 0);
	stats_ = Stats();
	rays_.resize((size_t)W_ * H_ * p.rowPixels * 3);
	for (int t = 0; t < p.rowPixels; t++)
		for (int y = 0; y < H_; y++)
			for (int x = 0; x < W_; x++)
				for (int i = 0; i < 3; i++)
					rays_[((size_t)t * H_ + y) * W_ * 3 + i * W_ + x] = (float)(ex_[i] * (x + 0.5 - cx_) / p.focal +
					                                                        ey_[i] * (y * p.rowPixels + t + 0.5 - H_ * p.rowPixels / 2.0) / p.focal + ez_[i]);
	for (int i = 0; i < 3; i++)
		origin_[i] = (float)tl_[i], originR_[i] = (float)tr_[i];
	for (size_t i = 0, n = (size_t)W_ * H_; i < n; i++)
		pixels_ += inL_[i] && inR_[i];
	return true;
}

void StereoDenseRig::Direction(double x, double y, double d[3]) const
{
	double u = (x - cx_) / params_.focal, v = (y - cy_) / fy_;
	for (int i = 0; i < 3; i++)
		d[i] = u * ex_[i] + v * ey_[i] + ez_[i];
	Normalize(d);
}

bool StereoDenseRig::Rectify(const double d[3], double &x, double &y) const
{
	const double z = Dot(d, ez_);
	if (z <= 1e-3)
		return false;
	x = cx_ + params_.focal * Dot(d, ex_) / z, y = cy_ + fy_ * Dot(d, ey_) / z;
	return true;
}

void StereoDenseRig::Unproject(double x, double y, double disparity, double p[3]) const
{
	double Z = params_.focal * B_ / disparity, X = (x - cx_) / params_.focal * Z, Y = (y - cy_) / fy_ * Z;
	for (int i = 0; i < 3; i++)
		p[i] = tl_[i] + ex_[i] * X + ey_[i] * Y + ez_[i] * Z;
}

bool StereoDenseRig::Compute(const uint8_t *left, const uint8_t *right, int stride)
{
	if (!left || !right || W_ == 0)
		return false;
	stats_ = Stats();
	const int hw = rawW_ / 2, hh = rawH_ / 2;
	double t0 = NowMs();
	for (int side = 0; side < 2; side++) {
		const uint8_t *src = side ? right : left;
		uint8_t *h = side ? hr_.data() : hl_.data();
		for (int y = 0; y < hh; y++) {
			const uint8_t *a = src + (size_t)2 * y * stride, *b = a + stride;
			uint8_t *o = h + (size_t)y * hw;
			for (int x = 0; x < hw; x++)
				o[x] = (uint8_t)((a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2);
		}
		const Map &m = side ? mapR_ : mapL_;
		uint8_t *out = side ? rr_.data() : rl_.data();
		const uint8_t *in = side ? inR_.data() : inL_.data();
		const int taps = params_.rowPixels, div = 65536 * taps;
		for (int y = 0; y < H_; y++, in += W_, out += W_) {
			std::fill(line_.begin(), line_.end(), div / 2);
			for (int t = 0; t < taps; t++) {
				const size_t at = (size_t)(y * taps + t) * W_;
				const int32_t *idx = &m.idx[at];
				const uint8_t *mx = &m.wx[at], *my = &m.wy[at];
				for (int x = 0; x < W_; x++) {
					if (!in[x])
						continue;
					const uint8_t *q = h + idx[x];
					const int wx = mx[x], wy = my[x];
					const int top = q[0] * (256 - wx) + q[1] * wx, bot = q[hw] * (256 - wx) + q[hw + 1] * wx;
					line_[x] += top * (256 - wy) + bot * wy;
				}
			}
			for (int x = 0; x < W_; x++)
				out[x] = in[x] ? (uint8_t)(line_[x] / div) : 0;
		}
	}
	double t1 = NowMs();

	matcher_->Run(rl_.data(), rr_.data(), inL_.data(), inR_.data(), disp_.data(), conf_.data(), own_.data());
	double t2 = NowMs();
	// guesses (no texture of their own) are no measurements: they only help where nothing else is known (FillRows)
	all_ = disp_;
	for (size_t i = 0, n = (size_t)W_ * H_; i < n; i++)
		if (!conf_[i])
			disp_[i] = 0;
	// at the ends of the range is also what is past them, on whatever looks a bit alike
	const double one = params_.focal * B_ * 16;
	const uint16_t most = (uint16_t)std::min(65535.0, one / params_.nearestM), least = (uint16_t)(one / params_.farthestM);
	for (size_t i = 0, n = (size_t)W_ * H_; i < n; i++)
		if (all_[i] > most || all_[i] < least)
			all_[i] = disp_[i] = 0;
	Alike();
	DropSpeckles(disp_, params_.speckleMin);
	DropSpeckles(all_, params_.guessMin);
	for (size_t i = 0, n = (size_t)W_ * H_; i < n; i++)
		conf_[i] = disp_[i] ? conf_[i] : 0;
	FillRows();
	double t3 = NowMs();
	stats_.pixels = pixels_;
	for (size_t i = 0, n = (size_t)W_ * H_; i < n; i++)
		stats_.matched += disp_[i] != 0;
	stats_.msRectify = t1 - t0, stats_.msMatch = t2 - t1, stats_.msFilter = t3 - t2;
	return true;
}

// Per measured pixel, how much the two pictures vary together over the 7 x 3 pixels around (cov_), and how much they vary at all
// (var_): over a whole piece their ratio is its correlation. A bare wall or a blown-out desk has nothing but the sensors'
// own noise there, and the matcher finds a disparity where the noises happen to fit: on the headset such pieces stayed for seconds,
// 20 cm in front of the wall, with a correlation of 0.4 to 0.5 where real ones have 0.67 to 0.97 (2026-12-17).
void StereoDenseRig::Alike()
{
	const int W = W_, H = H_;
	cov_.assign((size_t)W * H, 0), var_.assign((size_t)W * H, 0);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			const size_t i = (size_t)y * W + x;
			if (!all_[i])
				continue;
			const int d = (all_[i] + 8) >> 4, x0 = std::max(d, x - 3), n1 = std::min(W, x + 4) - x0;
			if (x0 - d < 0 || n1 < 4)
				continue;
			int n = 0, a = 0, b = 0, aa = 0, bb = 0, ab = 0;
			for (int v = std::max(0, y - 1); v <= std::min(H - 1, y + 1); v++) {
				const uint8_t *l = &rl_[(size_t)v * W + x0], *r = &rr_[(size_t)v * W + x0 - d];
				for (int k = 0; k < n1; k++)
					a += l[k], b += r[k], aa += l[k] * l[k], bb += r[k] * r[k], ab += l[k] * r[k];
				n += n1;
			}
			const float per = 1.0f / n, va = aa - a * per * a, vb = bb - b * per * b;
			cov_[i] = ab - a * per * b, var_[i] = sqrtf(std::max(0.0f, va) * std::max(0.0f, vb));
		}
}

// Connected pieces of similar disparity (neighbours <= 1 px apart) with fewer than `least` pixels are dropped. Row by
// row in runs of pixels, joined to the runs above them (union-find): a pixel is looked at twice, not five times.
void StereoDenseRig::DropSpeckles(std::vector<uint16_t> &disp, int least)
{
	const int W = W_, H = H_, alone = (int)(params_.focal * B_ * 16 / params_.aloneM);
	runs_.clear();
	auto root = [&](int i) {
		while (runs_[i].parent != i)
			i = runs_[i].parent = runs_[runs_[i].parent].parent;
		return i;
	};
	size_t above = 0, aboveEnd = 0; // the runs of the previous row
	for (int y = 0; y < H; y++) {
		const uint16_t *d = &disp[(size_t)y * W], *u = y ? d - W : nullptr;
		const size_t first = runs_.size();
		for (int x = 0; x < W;) {
			if (!d[x]) {
				x++;
				continue;
			}
			const int from = x++;
			while (x < W && d[x] && abs((int)d[x] - (int)d[x - 1]) <= 16)
				x++;
			const int me = (int)runs_.size();
			int own = 0, low = 65535;
			float cov = 0, var = 0;
			for (int i = from; i < x; i++) {
				const size_t at = (size_t)y * W + i;
				own += own_[at], cov += cov_[at], var += var_[at], low = std::min(low, (int)d[i]);
			}
			runs_.push_back({y, from, x, me, x - from, own, low, cov, var});
			while (above < aboveEnd && runs_[above].to <= from)
				above++;
			for (size_t k = above; k < aboveEnd && runs_[k].from < x; k++) {
				const int a = std::max(from, runs_[k].from), b = std::min(x, runs_[k].to);
				for (int i = a; i < b; i++)
					if (abs((int)d[i] - (int)u[i]) <= 16) {
						const int p = root((int)k), q = root(me);
						if (p != q)
							runs_[q].parent = p, runs_[p].size += runs_[q].size, runs_[p].own += runs_[q].own, runs_[p].least = std::min(runs_[p].least, runs_[q].least), runs_[p].cov += runs_[q].cov, runs_[p].var += runs_[q].var;
						break;
					}
			}
		}
		above = first, aboveEnd = runs_.size();
	}
	for (int i = 0; i < (int)runs_.size(); i++)
		if (const Run &all = runs_[root(i)]; all.size < least || all.own > (params_.fitSmall + (params_.fitLarge - params_.fitSmall) * std::min(1.0f, all.size / 200.0f)) * all.size ||
		    all.cov < params_.alike * all.var || all.least > alone) {
			const size_t at = (size_t)runs_[i].y * W;
			std::fill(&disp[at + runs_[i].from], &disp[at + runs_[i].to], 0);
		}
}

// The gaps. The matcher's guesses fill some of them. Then, along the rows of each camera's picture:
// - between two ends at about the same distance: the surface goes on;
// - between a near end and a far one, as wide as the step between the two (that many pixels are seen by one camera only): what
//   the object hides. The left camera does not see what is behind a hand from its side, the right one does and the head may, but
//   nothing matches there: without this the grid filled that strip (7-11 degrees beside a hand at 45 cm, dense_eval's error
//   map, 2026-12-17) with a ramp from the hand to the room, and the room's picture bent around the hand. It takes the
//   farther end: what is hidden is behind, never in front;
// - anything else is unknown. (Every gap took its farther end at first: on a real white desk the rows made streaks, each its own.)
void StereoDenseRig::FillRows()
{
	const int W = W_, H = H_;
	hintL_.assign((size_t)W * H, 0), hintR_.assign((size_t)W * H, 0), dispR_.assign((size_t)W * H, 0), allR_.assign((size_t)W * H, 0);
	auto toRight = [&](const uint16_t *l, uint16_t *r) { // the nearest wins
		for (int x = 0; x < W; x++) {
			const int to = x - ((l[x] + 8) >> 4);
			if (l[x] && to >= 0)
				r[to] = std::max(r[to], l[x]);
		}
	};
	const int other = params_.other;
	auto gaps = [&](const uint16_t *d, const uint16_t *all, const uint8_t *in, const uint8_t *img, uint16_t *out) {
		for (int x = 0, last = -1; x < W; x++) {
			const int b = d[x] ? d[x] : all[x];
			if (!b)
				continue;
			if (!d[x])
				out[x] = (uint16_t)b;
			const int gap = x - last - 1;
			if (last >= 0 && gap > 0 && gap <= params_.maxGap) {
				const int a = d[last] ? d[last] : all[last], step = abs(a - b);
				int lo = std::min(img[last], img[x]), hi = std::max(img[last], img[x]);
				if (step <= 24) {
					bool same = true; // something else in between: not the surface going on (a hand in front of a curtain)
					for (int k = last + 1; k < x && gap > 3; k++)
						same = same && img[k] >= lo - other && img[k] <= hi + other;
					if (same)
					for (int k = last + 1; k < x; k++)
						if (in[k])
							out[k] = (uint16_t)(a + (b - a) * (k - last) / (x - last));
				} else if (gap <= step / 16 + 4) {
					for (int k = last + 1; k < x; k++)
						if (in[k])
							out[k] = (uint16_t)std::min(a, b);
				}
			}
			last = x;
		}
	};
	for (int y = 0; y < H; y++) {
		const size_t at = (size_t)y * W;
		toRight(&disp_[at], &dispR_[at]), toRight(&all_[at], &allR_[at]);
		gaps(&disp_[at], &all_[at], &inL_[at], &rl_[at], &hintL_[at]);
		gaps(&dispR_[at], &allR_[at], &inR_[at], &rr_[at], &hintR_[at]);
	}
}

// ---- StereoDense ---------------------------------------------------------------------------------------------------

void StereoDense::Configure(const Params &p)
{
	params_ = p;
	const int cells = p.cols * p.rows;
	dirs_.assign(cells * 3, 0);
	for (int r = 0; r < p.rows; r++)
		for (int c = 0; c < p.cols; c++) {
			double az = (p.azMinDeg + (p.azMaxDeg - p.azMinDeg) * (c + 0.5) / p.cols) * M_PI / 180;
			double el = (p.elMaxDeg - (p.elMaxDeg - p.elMinDeg) * (r + 0.5) / p.rows) * M_PI / 180;
			double *d = &dirs_[(r * p.cols + c) * 3];
			d[0] = sin(az) * cos(el), d[1] = sin(el), d[2] = -cos(az) * cos(el);
		}
	azMin_ = (float)(p.azMinDeg * M_PI / 180), elMax_ = (float)(p.elMaxDeg * M_PI / 180);
	azScale_ = (float)(p.cols / ((p.azMaxDeg - p.azMinDeg) * M_PI / 180)), elScale_ = (float)(p.rows / ((p.elMaxDeg - p.elMinDeg) * M_PI / 180));
	depth_.assign(cells, (float)p.defaultDepthM);
	for (std::vector<float> *v : {&conf_, &inv_, &var_, &prevInv_, &prevVar_, &prevFill_, &out_, &prevOut_, &pend_, &hint_, &measZ_, &measV_, &measQ_,
	                              &predInv_, &predVar_, &predAge_, &predFill_, &predOut_, &predPend_})
		v->assign(cells, 0);
	for (std::vector<float> *v : {&age_, &prevAge_, &pendAge_, &predPendAge_})
		v->assign(cells, kOld);
	src_.assign(cells, 0), has_.assign(cells, 0), solid_.assign(cells, 0);
	cellStart_.assign(cells + 1, 0), sumW_.assign(p.cols, 0), sumV_.assign(p.cols, 0);
	haveHistory_ = false;
}

void StereoDense::ResetHistory() { haveHistory_ = false, haveOut_ = false; }

void StereoDense::SetPose(const double *m)
{
	if (!m) {
		havePose_ = false;
		return;
	}
	memcpy(pose_, m, sizeof(pose_));
	havePose_ = true;
}

void StereoDense::SetFloor(const double *plane)
{
	haveFloor_ = plane != nullptr;
	if (plane)
		memcpy(floor_, plane, sizeof(floor_));
}

int StereoDense::CellOf(float x, float y, float z) const
{
	const float az = FastAtan2(x, -z), el = FastAtan2(y, sqrtf(x * x + z * z));
	const float c = (az - azMin_) * azScale_, r = (elMax_ - el) * elScale_;
	if (!(c >= 0 && c < params_.cols && r >= 0 && r < params_.rows))
		return -1;
	return (int)r * params_.cols + (int)c;
}

// CellOf for n points at once, without a branch so that it runs four at a time: the pixels `at` (disparities `disp`, Q4) of
// a row whose rays' x components start at `ray`, then their y, then their z (W each). cell -1 = outside the grid or the range.
void StereoDense::RowCells(const int32_t *at, const float *disp, int n, const float *ray, int W, const float *o, float fb)
{
	const float nearM = (float)params_.nearM, farM = (float)params_.farM, azMin = azMin_, azS = azScale_, elMax = elMax_, elS = elScale_;
	const float cols = (float)params_.cols, rows = (float)params_.rows, o0 = o[0], o1 = o[1], o2 = o[2];
	const int C = params_.cols;
	float *X = rowX_.data(), *Y = X + W, *Z = Y + W, *range = rowR_.data();
	int32_t *cell = rowCell_.data();
	for (int i = 0; i < n; i++)
		X[i] = ray[at[i]], Y[i] = ray[W + at[i]], Z[i] = ray[2 * W + at[i]];
	for (int i = 0; i < n; i++) {
		const float z = fb / disp[i], px = o0 + X[i] * z, py = o1 + Y[i] * z, pz = o2 + Z[i] * z;
		const float h = px * px + pz * pz, r = sqrtf(h + py * py);
		const float c = (FastAtan2(px, -pz) - azMin) * azS, q = (elMax - FastAtan2(py, sqrtf(h))) * elS;
		const int k = (int)q * C + (int)c;
		const bool in = (c >= 0) & (c < cols) & (q >= 0) & (q < rows) & (r >= nearM) & (r <= farM);
		cell[i] = in ? k : -1;
		range[i] = r;
	}
}

// 1. Every valid pixel of every fresh rig -> (cell, range), sorted by cell.
void StereoDense::Collect()
{
	const int cells = params_.cols * params_.rows;
	sampleCell_.clear(), sampleR_.clear();
	std::fill(hint_.begin(), hint_.end(), 0.0f);
	for (size_t ri = 0; ri < rigs_.size(); ri++) {
		if (!rigFresh_[ri])
			continue;
		const StereoDenseRig &rig = *rigs_[ri];
		const float fb = (float)(rig.Focal() * rig.Baseline() * 16);
		const int W = rig.Width(), H = rig.Height();
		rowCell_.resize(W), rowR_.resize(W), rowAt_.resize(W), rowD_.resize(W), rowX_.resize(3 * W);
		auto each = [&](const uint16_t *disp, const float *o, int taps, auto &&use) {
			for (int y = 0; y < H; y++, disp += W) {
				int n = 0;
				for (int x = 0; x < W; x++)
					if (disp[x])
						rowAt_[n] = x, rowD_[n++] = disp[x];
				// a pixel of a tall row is one sample per raw row it averages
				for (int t = 0; n && t < taps; t++) {
					RowCells(rowAt_.data(), rowD_.data(), n, rig.Rays(t) + (size_t)y * W * 3, W, o, fb);
					for (int i = 0; i < n; i++)
						if (rowCell_[i] >= 0)
							use(rowCell_[i], rowR_[i]);
				}
			}
		};
		each(rig.Disparity(), rig.Origin(), rig.RowPixels(), [&](int cell, float r) { sampleCell_.push_back(cell), sampleR_.push_back(r); });
		const auto hint = [&](int cell, float r) { hint_[cell] = hint_[cell] > 0 ? std::min(hint_[cell], 1 / r) : 1 / r; };
		each(rig.HintLeft(), rig.Origin(), 1, hint), each(rig.HintRight(), rig.OriginRight(), 1, hint);
	}
	std::fill(cellStart_.begin(), cellStart_.end(), 0);
	for (int32_t c : sampleCell_)
		cellStart_[c + 1]++;
	for (int i = 0; i < cells; i++)
		cellStart_[i + 1] += cellStart_[i];
	fill_.assign(cellStart_.begin(), cellStart_.end() - 1);
	sorted_.resize(sampleR_.size());
	for (size_t i = 0; i < sampleCell_.size(); i++)
		sorted_[fill_[sampleCell_[i]]++] = sampleR_[i];
}

// 2. One measurement per cell that has enough samples: inverse range (0 = none), its variance, its quality 0..1.
void StereoDense::Measure()
{
	const Params &p = params_;
	const int C = p.cols, R = p.rows, cells = C * R;
	for (int j = 0; j < cells; j++) {
		float *s = sorted_.data() + cellStart_[j];
		const int n = cellStart_[j + 1] - cellStart_[j];
		measZ_[j] = 0, solid_[j] = 0;
		if (n < p.minSamples)
			continue;
		std::sort(s, s + n);
		const float rlow = s[std::min(n - 1, (int)(p.foregroundQuantile * n))], r25 = s[n / 4], r75 = s[std::min(n - 1, (3 * n) / 4)], med = s[n / 2];
		// the low quantile is biased by the sample count and the noise (a few noisy samples always have a low one): follow it
		// only as far as it sits clearly below the median (a real nearer surface in the cell), else take the median
		const float w = std::min(1.0f, std::max(0.0f, ((med - rlow) / med - (float)p.edgeBiasMin) / (float)p.edgeBiasRamp));
		const float rq = med + (rlow - med) * w, spread = (r75 - r25) / std::max(0.1f, med);
		const float cn = std::min(1.0f, (n - p.minSamples + 1) / 6.0f), cs = std::max(0.0f, 1.0f - spread / 0.5f);
		measQ_[j] = cn * (0.4f + 0.6f * cs);
		measZ_[j] = 1.0f / rq;
		const float sig = (float)p.fuseNoise * measZ_[j] / (0.3f + 0.7f * measQ_[j]);
		measV_[j] = sig * sig;
	}
	// solid: enough of the neighbours measure the same surface in the same update (a wrong match stands alone)
	const float gate = (float)p.fuseGate;
	for (int r = 0; r < R; r++)
		for (int c = 0; c < C; c++) {
			const int j = r * C + c;
			const float z = measZ_[j];
			if (z <= 0)
				continue;
			int same = 0;
			for (int rr = std::max(0, r - 1); rr <= std::min(R - 1, r + 1); rr++)
				for (int cc = std::max(0, c - 1); cc <= std::min(C - 1, c + 1); cc++) {
					const float v = measZ_[rr * C + cc];
					same += v > 0 && fabsf(v - z) < gate * std::max(v, z);
				}
			solid_[j] = same > p.solidNeighbours; // itself included in the count
		}
}

// 3. What the previous update's cells look like from the head's new pose (inverse warp).
void StereoDense::Predict(float dt)
{
	const Params &p = params_;
	const int cells = p.cols * p.rows;
	std::fill(predInv_.begin(), predInv_.end(), 0.0f), std::fill(predFill_.begin(), predFill_.end(), 0.0f);
	std::fill(predOut_.begin(), predOut_.end(), 0.0f), std::fill(predPend_.begin(), predPend_.end(), 0.0f);
	std::fill(predPendAge_.begin(), predPendAge_.end(), kOld);
	motion_ = 1;
	if (!predicting_) {
		if (haveOut_)
			predOut_ = prevOut_; // no pose: against the same cell
		return;
	}
	// M = cur^-1 * prev maps a previous device-frame point to the current device frame
	float M[9], t[3];
	for (int r = 0; r < 3; r++) {
		for (int c = 0; c < 3; c++)
			M[r * 3 + c] = (float)(pose_[r] * prevPose_[c] + pose_[4 + r] * prevPose_[4 + c] + pose_[8 + r] * prevPose_[8 + c]);
		t[r] = (float)(pose_[r] * (prevPose_[3] - pose_[3]) + pose_[4 + r] * (prevPose_[7] - pose_[7]) + pose_[8 + r] * (prevPose_[11] - pose_[11]));
	}
	{ // 0 = the head is still, 1 = it moves (7 degrees a second or 20 cm a second)
		const float ang = acosf(std::max(-1.0f, std::min(1.0f, (M[0] + M[4] + M[8] - 1) / 2)));
		const float tl = sqrtf(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
		motion_ = std::min(1.0f, std::max(ang / 0.12f, tl / 0.2f) / dt);
	}
	// With the head (nearly) still the scene in the device frame is static: what changes from one update to the next is
	// noise. Measured on the table, 2026-12-01 (dark room, ~70 fresh cells an update): the mesh moved 3.5 % an update,
	// measured cells 4.4 %, and ~60 cells an update switched between measured and filled with a 55 % jump each. So
	// while still: a quarter of the process noise, measured cells kept 4x longer, and switches between measured and
	// filled blended instead of jumped.
	const float still = 1 - motion_, ageStep = dt * (still > 0.5f ? 0.25f : 1.0f);
	const float q = (float)p.processNoise * (1 - 0.75f * still) * sqrtf(dt / 0.1f);
	const float nearM = (float)p.nearM, farM = (float)p.farM * 1.5f;
	for (int j = 0; j < cells; j++) {
		// the cell's direction seen from the previous frame: M^T d
		const double *d = &dirs_[j * 3];
		const float dx = (float)d[0], dy = (float)d[1], dz = (float)d[2];
		const float px = M[0] * dx + M[3] * dy + M[6] * dz, py = M[1] * dx + M[4] * dy + M[7] * dz, pz = M[2] * dx + M[5] * dy + M[8] * dz;
		const int i = CellOf(px, py, pz);
		if (i < 0)
			continue;
		// range r along p in the old frame -> range in the new one: |M p r + t| = |d r + t| (M p = d)
		auto warp = [&](float inv) -> float {
			if (inv <= 0)
				return 0;
			const float r = 1 / inv, x = dx * r + t[0], y = dy * r + t[1], z = dz * r + t[2], n = sqrtf(x * x + y * y + z * z);
			return n < nearM || n > farM ? 0.0f : 1 / n;
		};
		// the previous output and a pending measurement move with the head too: the smoothing and the confirmation below
		// work while the head moves (user, 2026-12-01: moving brought the artifacts back when both were off)
		if (haveOut_)
			predOut_[j] = warp(prevOut_[i]);
		if (pendAge_[i] < kOld && (predPend_[j] = warp(pend_[i])) > 0)
			predPendAge_[j] = pendAge_[i] + dt;
		if (prevInv_[i] > 0 && prevAge_[i] <= (float)p.maxAge) {
			predInv_[j] = warp(prevInv_[i]);
			const float g = q * predInv_[j];
			predVar_[j] = prevVar_[i] + g * g, predAge_[j] = prevAge_[i] + ageStep;
		} else {
			predFill_[j] = warp(prevFill_[i]); // a carried membrane value, not a measurement
		}
	}
}

// 4. Measurement against prediction, cell by cell.
void StereoDense::Fuse()
{
	const Params &p = params_;
	const int cells = p.cols * p.rows;
	const float gate = (float)p.fuseGate;
	pend_.swap(predPend_), pendAge_.swap(predPendAge_);
	for (int j = 0; j < cells; j++) {
		float z = measZ_[j];
		const float pred = predInv_[j];
		bool meas = z > 0;
		const bool agrees = meas && pred > 0 && fabsf(z - pred) < gate * std::max(z, pred);
		// A measurement that disagrees with what the cell holds (fused or filled) is taken at once when its neighbours
		// measure the same surface, else only once a second one agrees with it (pend_). User, worn, 2026-12-01: still, "some
		// parts of the image distort, then come back, then do it again": a lone wrong match replaced the cell, was carried,
		// and the membrane spread it. 2026-12-17: every change used to wait for that second look, one or two updates late,
		// and a hand moving at 0.5 m/s had left the cell by then: 84-99 % of a moving hand's cells were wrong.
		if (meas && !agrees && (pred > 0 || predFill_[j] > 0) && !solid_[j]) {
			if (pendAge_[j] < (float)p.confirmAge && pend_[j] > 0 && fabsf(z - pend_[j]) < gate * std::max(z, pend_[j])) {
				z = 0.5f * (z + pend_[j]);
				pend_[j] = 0, pendAge_[j] = kOld;
				stats_.confirmed++;
			} else {
				pend_[j] = z, pendAge_[j] = 0;
				meas = false; // held: the cell keeps its prediction or its fill
				stats_.held++;
			}
		} else if (meas) {
			pend_[j] = 0, pendAge_[j] = kOld;
		}
		has_[j] = 1;
		if (meas && agrees) {
			const float K = predVar_[j] / (predVar_[j] + measV_[j]);
			// deadband: an innovation within the measurement's own noise is mostly noise; let it through quadratically
			float e = z - pred;
			const float sg = sqrtf(measV_[j]) * (float)p.deadband;
			if (fabsf(e) < sg)
				e *= fabsf(e) / sg;
			inv_[j] = pred + K * e, var_[j] = (1 - K) * predVar_[j];
			src_[j] = kFused, age_[j] = 0, conf_[j] = std::min(1.0f, measQ_[j] + 0.2f), stats_.fused++;
		} else if (meas) {
			inv_[j] = z, var_[j] = measV_[j], src_[j] = kMeasured, age_[j] = 0, conf_[j] = measQ_[j], stats_.measured++;
		} else if (pred > 0 && !(hint_[j] > 0 && hint_[j] < (1 - gate) * pred && predAge_[j] > (float)p.ghostAge)) {
			inv_[j] = pred, var_[j] = predVar_[j], src_[j] = kFused, age_[j] = predAge_[j];
			conf_[j] = 0.3f * std::max(0.0f, 1.0f - predAge_[j] / (float)p.maxAge), stats_.fused++;
		} else {
			has_[j] = 0, src_[j] = kNone, conf_[j] = 0, age_[j] = kOld;
		}
	}
}

// 5. The floor: a measurement cannot be behind it; unmeasured downward cells take it.
void StereoDense::ApplyFloor()
{
	const Params &p = params_;
	for (int j = 0, cells = p.cols * p.rows; j < cells; j++) {
		const double nd = Dot(floor_, &dirs_[j * 3]);
		if (nd > -0.05)
			continue;
		const double rf = -floor_[3] / nd;
		if (rf < p.nearM || rf > p.farM)
			continue;
		if (has_[j]) {
			if (1.0 / inv_[j] > rf * 1.08)
				inv_[j] = (float)(1.0 / rf), var_[j] = std::max(var_[j], 1e-4f);
		} else {
			inv_[j] = (float)(1.0 / rf), var_[j] = 1e-2f, src_[j] = kFloor, age_[j] = 0, conf_[j] = 0;
			has_[j] = 1, stats_.floor++;
		}
	}
}

// 6. Whatever is still unknown: what the rigs know of hidden strips (FillRows), else a membrane in inverse depth between the
// known cells, torn where the cameras' pictures change (membrane.h).
void StereoDense::Fill(float dt)
{
	const Params &p = params_;
	const int cells = p.cols * p.rows;
	if (!membrane_.Configured())
		membrane_.Configure(p.cols, p.rows);
	if (grays_.empty())
		grays_.assign(cells, 0);
	float *value = membrane_.Value(), *weight = membrane_.Weight();
	membrane_.Links(grays_.data(), p.line, p.leak);
	inside_.resize(cells), shown_.resize(cells);
	for (int j = 0; j < cells; j++) {
		const float in = inside_[j] = membrane_.Inside(j), hard = has_[j] ? 100 : hint_[j] > 0 ? 10 : 0;
		weight[j] = hard > 0 ? p.soft + hard * in * in * in * in : p.prior;
		value[j] = weight[j] * (has_[j] ? inv_[j] : hint_[j] > 0 ? hint_[j] : 1 / p.priorM);
	}
	const float *filled = membrane_.Solve(p.fillPasses);
	const float still = 1 - motion_, k = 1 - expf(-dt / (still > 0.5f ? (float)p.fillTauStill : (float)p.fillTauMoving));
	for (int j = 0; j < cells; j++) {
		shown_[j] = 0;
		if (has_[j]) { // what it measures stays; beside a line of the picture the membrane is shown, which knows the side it is on
			if (inside_[j] < 0.5f)
				shown_[j] = filled[j];
			continue;
		}
		float v = filled[j];
		// the membrane re-solves a little differently every frame: blend it into last frame's, unless it jumped
		// (still, whatever the jump: a cell that loses its measurement slides to the membrane instead of popping)
		if (predFill_[j] > 0 && (still > 0.5f || fabsf(v - predFill_[j]) < 0.35f * std::max(v, predFill_[j])))
			v = predFill_[j] + k * (v - predFill_[j]);
		inv_[j] = v, var_[j] = 1.0f, src_[j] = kFilled, conf_[j] = 0, age_[j] = kOld;
		stats_.filled++;
	}
}

// 7. Output (the state above stays unsmoothed). User, worn, 2026-12-01: "smoothing so that the small errors don't show,
// but not so much that a real change of depth is not right at once", as Meta's depth engine does it.
void StereoDense::Output(float dt)
{
	const Params &p = params_;
	const int C = p.cols, R = p.rows, cells = C * R;
	// space: smoothPasses passes of an edge-stopping 3x3 average in inverse depth: a neighbour weighs 1 / (1 + (difference /
	// smoothRel)^4), so within smoothRel it counts fully, twice as far apart a seventeenth: edges stay sharp
	out_ = inv_;
	for (int j = 0; j < cells; j++)
		if (shown_[j] > 0)
			out_[j] = shown_[j];
	for (int pass = 0; p.smoothRel > 0 && pass < p.smoothPasses; pass++) {
		pad_.assign((size_t)(C + 2) * (R + 2), 0); // a border of 0: infinitely far, weighs nothing
		for (int r = 0; r < R; r++)
			memcpy(&pad_[(size_t)(r + 1) * (C + 2) + 1], &out_[r * C], C * sizeof(float));
		const float inv2 = 1 / (float)(p.smoothRel * p.smoothRel);
		for (int r = 0; r < R; r++) {
			const float *v = &pad_[(size_t)(r + 1) * (C + 2) + 1];
			float *o = &out_[r * C];
			for (int c = 0; c < C; c++)
				sumW_[c] = 1, sumV_[c] = v[c];
			for (int k = 0; k < 9; k++) {
				const int dr = k / 3 - 1, dc = k % 3 - 1;
				if (k == 4)
					continue;
				const float *n = v + dr * (C + 2) + dc, side = dr && dc ? 0.5f : 1.0f;
				for (int c = 0; c < C; c++) {
					const float d = n[c] - v[c], e = d * d * inv2, vv = v[c] * v[c];
					const float w = side * vv * vv / (vv * vv + e * e);
					sumW_[c] += w, sumV_[c] += w * n[c];
				}
			}
			for (int c = 0; c < C; c++)
				o[c] = sumV_[c] / sumW_[c];
		}
	}
	// time: a cell's output moves only part of the way when the change is small (noise), and all of it from settleRel up
	// (a real change: a hand coming in, a door opening). Against the previous output carried with the head's motion
	const float ks = 1 - expf(-dt / (float)p.settleTau), half = 0.5f * (float)p.settleRel;
	for (int j = 0; j < cells; j++) {
		float v = out_[j];
		const float prev = predOut_[j];
		if (prev > 0) {
			const float rel = fabsf(v - prev) / std::max(v, prev), kc = std::min(1.0f, std::max(0.0f, (rel - half) / half));
			v = prev + (ks + (1 - ks) * kc) * (v - prev);
		}
		prevOut_[j] = v;
		depth_[j] = 1.0f / std::max(v, 1e-3f);
	}
	haveOut_ = true;
}

void StereoDense::Update(double dtSeconds)
{
	const float dt = (float)std::max(0.005, std::min(0.5, dtSeconds));
	stats_ = Stats();
	predicting_ = haveHistory_ && havePose_ && havePrevPose_;
	Collect();
	Measure();
	Predict(dt);
	Fuse();
	if (haveFloor_)
		ApplyFloor();
	Fill(dt);
	Output(dt);
	// only measured/fused/floor cells carry over as such; every cell's value is also kept as the starting point of its
	// fill, so a cell that ages out or loses its measurement blends from where it was
	for (int j = 0, cells = params_.cols * params_.rows; j < cells; j++) {
		const bool keep = src_[j] == kMeasured || src_[j] == kFused || src_[j] == kFloor;
		prevInv_[j] = keep ? inv_[j] : 0, prevVar_[j] = var_[j], prevAge_[j] = keep ? age_[j] : kOld;
		prevFill_[j] = src_[j] != kNone ? inv_[j] : 0;
	}
	memcpy(prevPose_, pose_, sizeof(prevPose_));
	havePrevPose_ = havePose_;
	haveHistory_ = true;
}
