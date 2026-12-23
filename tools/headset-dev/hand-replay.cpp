// hand-replay.cpp: a recording of real hands (hand-record.py) through the driver's own drawing (src/steamvr-quest1/
// hand_draw.h), as the simulator plays its made-up ones (hand_sim.h): how much the drawn hand trembles, how late it is.
// The recording (hand-record.py) is somebody's motion: it stays on the headset, only these figures leave it.
//
//   aarch64-linux-gnu-g++ -std=c++17 -O2 -static -Isrc/steamvr-quest1 -Isrc/q1track -o hand-replay tools/headset-dev/hand-replay.cpp
//   hand-replay FLAT [noise]      (-DHAND_DRAW_H='"/tmp/other.h"' for another version of the drawing)
//
// No true path is known. The reference is the samples' own path smoothed with the samples of both sides (a local parabola,
// 70 ms): right for an arm, blind to what is faster. Trembling is what the drawn points (12 cm off the wrist, three ways, the
// worst) have over ~3 Hz.
#ifdef HAND_DRAW_H
#include HAND_DRAW_H
#else
#include "hand_draw.h"
#endif
#include "hand_sim.h"
#include "q1hands_fk.h"

#include <cstdlib>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

using namespace handsim;
using Draw = q1hand::HandDraw<Vec>;

struct Point
{
	double t;
	Vec p;
};

//! The path's value at t from the points of both sides: a parabola fitted with a Gaussian weight of `sigma` seconds
static bool Smooth(const std::vector<Point> &v, double t, double sigma, Vec &out)
{
	auto it = std::lower_bound(v.begin(), v.end(), t - 3 * sigma, [](const Point &a, double x) { return a.t < x; });
	double s[5] = {}, b[3][3] = {};
	int before = 0, after = 0;
	for (; it != v.end() && it->t < t + 3 * sigma; ++it) {
		const double u = (it->t - t) / sigma, w = exp(-0.5 * u * u), c[3] = {it->p.x, it->p.y, it->p.z};
		(u < 0 ? before : after)++;
		double k = w;
		for (int i = 0; i < 5; i++, k *= u) {
			s[i] += k;
			for (int a = 0; i < 3 && a < 3; a++)
				b[i][a] += k * c[a];
		}
	}
	if (before < 2 || after < 2)
		return false;
	// the first unknown of the 3 x 3 normal equations (Cramer)
	const double c0 = s[2] * s[4] - s[3] * s[3], c1 = s[1] * s[4] - s[3] * s[2], c2 = s[1] * s[3] - s[2] * s[2];
	const double det = s[0] * c0 - s[1] * c1 + s[2] * c2;
	if (fabs(det) < 1e-12)
		return false;
	double r[3];
	for (int a = 0; a < 3; a++)
		r[a] = (b[0][a] * c0 - b[1][a] * c1 + b[2][a] * c2) / det;
	out = {r[0], r[1], r[2]};
	return true;
}

static double At(const std::vector<Point> &v, double t) // a speed kept per sample, the newest before t
{
	auto it = std::upper_bound(v.begin(), v.end(), t, [](double x, const Point &a) { return x < a.t; });
	return it == v.begin() ? 0 : (it - 1)->p.x;
}

//! What the noise of the wrist looks like while the arm is slow, by the fingers' speed: for the simulator
static void Noise(const std::vector<Point> &lever, const std::vector<Point> &fingers)
{
	for (const auto &band : {std::pair<double, double>{0, 0.05}, {0.05, 0.2}, {0.2, 0.5}, {0.5, 1}, {1, 9}}) {
		std::vector<double> size;
		double c[4] = {};
		long n = 0;
		std::vector<Vec> run;
		for (size_t i = 1; i < lever.size(); i++) {
			Vec m, m1;
			const double t = lever[i].t, f = At(fingers, t);
			const bool in = f >= band.first && f < band.second && Smooth(lever, t, 0.12, m) && Smooth(lever, t - 0.05, 0.12, m1) &&
			                Len(m - m1) / 0.05 < 0.15 && t - lever[i - 1].t < 0.08;
			if (!in) {
				run.clear();
				continue;
			}
			run.push_back(lever[i].p - m);
			size.push_back(Len(run.back()) * 1000);
			if (run.size() >= 4) {
				for (int k = 0; k < 4; k++)
					c[k] += Dot(run.back(), run[run.size() - 1 - k]);
				n++;
			}
		}
		printf("  fingertips %.2f-%.2f m/s: %5zu samples, off the 120 ms path p50 %.2f p90 %.2f p99 %.1f mm; correlation with the "
		       "1st 2nd 3rd before %.2f %.2f %.2f\n", band.first, band.second, size.size(), Quantile(size, 0.5),
		       Quantile(size, 0.9), Quantile(size, 0.99), c[1] / c[0], c[2] / c[0], c[3] / c[0]);
	}
}

struct Hand
{
	std::vector<Seen> samples;
	std::vector<Point> lever, fingers, tip; //!< the point off the wrist; the fastest fingertip (m/s, .x); the index's tip
};

static bool Read(const char *path, Hand hand[2])
{
	const int fd = open(Q1HANDS_SHM_PATH, O_RDONLY);
	const void *m = fd < 0 ? MAP_FAILED : mmap(nullptr, sizeof(q1hands_shm), PROT_READ, MAP_SHARED, fd, 0);
	FILE *in = path ? fopen(path, "r") : nullptr;
	static q1hands_shm shm;
	if (m == MAP_FAILED || !in || !q1hands::Copy((const volatile q1hands_shm *)m, &shm) || !shm.skeleton_valid)
		return false;
	int h;
	long long ts, seen, t0 = 0;
	while (fscanf(in, "%d %lld %lld", &h, &ts, &seen) == 3) {
		float v[7 + 19 * 4];
		for (float &x : v)
			if (fscanf(in, "%f", &x) != 1)
				return false;
		if (h != 0 && h != 1)
			return false;
		if (!t0)
			t0 = ts - 1000000000;
		q1hands_hand &o = shm.hand[h];
		memcpy(o.root_rot, v, 16);
		memcpy(o.root_pos, v + 4, 12);
		memcpy(o.bone_rot, v + 7, sizeof(o.bone_rot));
		q1hands::HandPose p;
		q1hands::Pose(shm, h, shm.hand_scale > 0.5f ? shm.hand_scale : 1, &p);
		Hand &d = hand[h];
		Seen s;
		s.t = (ts - t0) * 1e-9, s.ready = (seen - t0) * 1e-9;
		s.h.p = {v[4], v[5], v[6]}, s.h.q = {v[3], v[0], v[1], v[2]};
		for (int k = 0; k < 5; k++)
			s.tips[k] = Rotate(Conj(s.h.q), Vec{p.P[19 + k][0], p.P[19 + k][1], p.P[19 + k][2]} - s.h.p);
		if (!d.samples.empty()) {
			const Seen &b = d.samples.back();
			if (s.t <= b.t + 1e-4)
				continue;
			double f = 0;
			for (int k = 0; k < 5; k++)
				f = std::max(f, Len(s.tips[k] - b.tips[k]) / (s.t - b.t));
			d.fingers.push_back({s.t, {f, 0, 0}});
		}
		d.samples.push_back(s);
		d.lever.push_back({s.t, s.h.p + Rotate(s.h.q, {0, 0, -kLever})});
		d.tip.push_back({s.t, s.tips[1]});
	}
	fclose(in);
	return true;
}

int main(int argc, char **argv)
{
	Hand hands[2];
	if (!Read(argc > 1 ? argv[1] : nullptr, hands)) {
		fprintf(stderr, "hand-replay FLAT [noise]: needs q1handsd's bind skeleton and the recording\n");
		return 1;
	}
	if (argc > 2)
		for (int h = 0; h < 2; h++)
			printf("%s hand\n", h ? "right" : "left"), Noise(hands[h].lever, hands[h].fingers);

	// what is shown, by how fast the arm (the reference, smoother still: the shake is no move of the arm) and the fingers go
	struct Bin
	{
		const char *name;
		double arm0, arm1, f0, f1;
		std::vector<double> size, change, shift, err;
		long n = 0;
	} bins[] = {{"arm slow, fingers still", 0, 0.1, 0, 0.1},   {"arm slow, fingers moving", 0, 0.1, 0.1, 0.5},
	            {"arm slow, fingers fast", 0, 0.1, 0.5, 9},    {"arm 0.1-0.3, fingers slow", 0.1, 0.3, 0, 0.3},
	            {"arm 0.1-0.3, fingers fast", 0.1, 0.3, 0.3, 9}, {"arm over 0.3, fingers slow", 0.3, 9, 0, 0.3},
	            {"arm over 0.3, fingers fast", 0.3, 9, 0.3, 9}};
	std::vector<double> tipShift(126);
	long leaps = 0;
	for (Bin &b : bins)
		b.shift.resize(126);
	for (int h = 0; h < 2; h++) {
		const Hand &d = hands[h];
		if (d.samples.size() < 50)
			continue;
		Engine e;
		Rand r(1);
		const Run run = Play<Draw>(d.samples.back().t + 0.1, d.samples, e, r);
		std::vector<Point> shown[3]; // 12 cm off the wrist, three ways
		for (const Frame &f : run.f)
			if (f.shown)
				for (int k = 0; k < 3; k++)
					shown[k].push_back({f.t, f.lever + Rotate(f.q, Vec{k == 1 ? kLever : 0, k == 2 ? kLever : 0, k ? kLever : 0})});
		for (size_t i = 2; i < shown[0].size(); i++) {
			const double t = shown[0][i].t;
			if (t - shown[0][i - 2].t > 0.03)
				continue;
			double off = 0, change = 0;
			bool ok = true;
			for (const auto &v : shown) {
				Vec mean;
				ok = ok && Smooth(v, t, 0.05, mean);
				off = std::max(off, Len(v[i].p - mean));
				change = std::max(change, Len(v[i].p - v[i - 1].p * 2 + v[i - 2].p) / kDisplay);
			}
			leaps += change > 4;
			Vec a, b1;
			if (!ok || !Smooth(d.lever, t - 0.08, 0.15, a) || !Smooth(d.lever, t - 0.10, 0.15, b1))
				continue;
			const double arm = Len(a - b1) / 0.02, f = std::max(At(d.fingers, t - 0.06), At(d.fingers, t - 0.12));
			for (Bin &b : bins)
				if (arm >= b.arm0 && arm < b.arm1 && f >= b.f0 && f < b.f1) {
					b.n++;
					b.size.push_back(off * 1000), b.change.push_back(change);
					std::vector<double> now(b.shift.size());
					bool all = true;
					for (size_t k = 0; k < now.size() && all; k++) {
						Vec q;
						all = Smooth(d.lever, t - k * 0.002, 0.07, q);
						now[k] = std::min(0.04, Dot(shown[0][i].p - q, shown[0][i].p - q)); // a leap of the tracker weighs no more
					}
					if (all) {
						b.err.push_back(sqrt(now[0]) * 1000);
						for (size_t k = 0; k < now.size(); k++)
							b.shift[k] += now[k];
					}
				}
		}
		for (const Frame &f : run.f) {
			Vec q;
			if (!f.shown || At(d.fingers, f.t - 0.08) < 0.3 || !Smooth(d.tip, f.t - 0.25, 0.04, q) || !Smooth(d.tip, f.t, 0.04, q))
				continue;
			for (size_t k = 0; k < tipShift.size(); k++) {
				Smooth(d.tip, f.t - k * 0.002, 0.04, q);
				q = f.tipIn - q;
				tipShift[k] += Dot(q, q);
			}
		}
	}
	printf("%-28s %7s | %17s | %16s | %6s | %15s\n%-28s %7s | %5s %5s %5s | %5s %5s | %6s | %7s %7s\n", "", "frames", "tremble, mm", "change, m/s",
	       "lag", "error, mm", "", "", "p50", "p90", "p99", "p50", "p90", "ms", "p50", "p90");
	for (const Bin &b : bins)
		if (b.n)
			printf("%-28s %7ld | %5.2f %5.1f %5.1f | %5.3f %5.3f | %6.0f | %7.1f %7.1f\n", b.name, b.n, Quantile(b.size, 0.5),
			       Quantile(b.size, 0.9), Quantile(b.size, 0.99), Quantile(b.change, 0.5), Quantile(b.change, 0.9),
			       Meter::Best(b.shift), Quantile(b.err, 0.5), Quantile(b.err, 0.9));
	printf("fingertips over 0.3 m/s, in the wrist's frame: lag %.0f ms; leaps (a change over 4 m/s): %ld frames\n",
	       Meter::Best(tipShift), leaps);
	return 0;
}
