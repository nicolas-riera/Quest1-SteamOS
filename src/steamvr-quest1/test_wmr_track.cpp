// wmr_blobs.h, wmr_optical.h, wmr_fusion.h, wmr_track.h: the WMR controllers' tracking on simulated frame sets, without a
// headset. Two controllers with a ring like the reference one's (18 LEDs on its outer face, 14 on the inner one), four
// fisheye cameras, an IMU with an unknown heading, its up 1 degree off and drifting, noise on the blobs, stray lights.
//   g++ -std=c++17 -O2 -o /tmp/t test_wmr_track.cpp && /tmp/t
#include "wmr_blobs.h"
#include "wmr_track.h"

#include <cstdio>

using namespace q1opt;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

// the same numbers with every compiler
static uint32_t g_seed = 1;
static double U()
{
	g_seed ^= g_seed << 13, g_seed ^= g_seed >> 17, g_seed ^= g_seed << 5;
	return g_seed / 4294967296.0;
}
static double N()
{
	double s = 0;
	for (int i = 0; i < 12; i++)
		s += U();
	return s - 6;
}

static const V3 kRing[2] = {V3(-0.01, 0.022, -0.111), V3(0.01, 0.022, -0.111)};
static std::vector<Led> Ring(int h)
{
	g_seed = 77;
	std::vector<Led> v;
	for (int i = 0; i < 32; i++) {
		const bool in = i >= 18;
		const double a = in ? (i - 18) * 2 * M_PI / 14 + 0.2 * (U() - 0.5) : i * 2 * M_PI / 18 + 0.24 * (U() - 0.5);
		const double z = (in ? 0.012 : 0.016) * (U() - 0.5), r = in ? 0.0478 - 0.44 * z : 0.055 - 0.5 * z, s = h ? 1 : -1;
		Led l;
		l.pos = kRing[h] + V3(s * r * cos(a), r * sin(a), z);
		l.normal = (in ? V3(-s * cos(a), -sin(a), -0.45) : V3(s * cos(a), sin(a), 0.45)).Unit();
		v.push_back(l);
	}
	SetRing(v, kRing[h]);
	return v;
}
static M3 Turn(double x, double y, double z) { return Exp(V3(x, y, z)); }

static Camera g_cam[4];
static void Cameras()
{
	for (int i = 0; i < 4; i++) {
		const bool right = i >= 2, top = i & 1;
		M3 flip; // OpenCV axes (z forward, y down) in the head's (z back, y up), then turned out
		flip.m[1][1] = flip.m[2][2] = -1;
		g_cam[i].R = Turn(0, (right ? -1 : 1) * 0.55, 0) * Turn(top ? 0.35 : -0.6, 0, 0) * flip;
		g_cam[i].t = V3(right ? 0.07 : -0.07, top ? 0.03 : -0.03, -0.06);
	}
}

//! Two hands in front of the head
struct World
{
	double speed = 1, gap = 0.04, hide = 0.3;
	int lamps = 10;
	bool still[2] = {false, false}; //!< put down
	V3 moved[2];                    //!< (for a controller put down elsewhere)
	bool dark[2] = {false, false};  //!< out of the cameras' sight
	double yaw[2] = {2.1, -1.3};
	double covered[2] = {};
	std::vector<Led> leds[2] = {Ring(0), Ring(1)};

	Pose Truth(int h, double t) const
	{
		const double s = h ? 1 : -1, w = still[h] ? 0 : 2 * speed;
		Pose P;
		P.p = V3(s * (gap / 2 + 0.12 * (1 + sin(w * 0.9 * t + h))), -0.12 + 0.10 * sin(w * 1.3 * t + 1.7 * h),
		         -0.42 + 0.08 * sin(w * 0.7 * t + h)) + moved[h];
		P.R = Turn(0, 0.5 * sin(w * 0.8 * t + h), 0) * Turn(0.6 + 0.4 * sin(w * 1.1 * t + 2 * h), 0, 0) *
		      Turn(0, 0, 0.5 * sin(w * 0.6 * t + h));
		return P;
	}
	M3 ToImu(int h) const { return (RotY(yaw[h]) * (h ? Turn(-0.01, 0, 0.02) : Turn(0.02, 0, -0.015))).T(); }
	ImuSample Imu(int h, double t)
	{
		const double e = 1e-3;
		const Pose A = Truth(h, t - e), B = Truth(h, t), C = Truth(h, t + e);
		const V3 w = Log(A.R.T() * C.R) * (1 / (2 * e)), r = Log(ToImu(h) * B.R), k = r.Unit();
		const double th = r.Norm();
		yaw[h] += 0.003 * w.Norm() * 0.005;
		ImuSample s;
		s.t = (int64_t)(t * 1e9);
		s.q = {cos(th / 2), k.x * sin(th / 2), k.y * sin(th / 2), k.z * sin(th / 2)};
		s.acc = ToImu(h) * ((C.p - B.p * 2 + A.p) * (1 / (e * e))) + V3(N(), N(), N()) * 0.1;
		s.gyro = w + V3(N(), N(), N()) * 0.01;
		return s;
	}
	std::vector<View> Look(double t, const V3 *lampDirs)
	{
		std::vector<View> vs;
		for (const Camera &c : g_cam) {
			View v;
			v.cam = &c, v.f = c.f, v.centre = c.t, v.worldFromCam = c.R;
			auto put = [&](double x, double y) {
				v.rays.push_back(v.worldFromCam * c.Unproject(x, y));
				v.amplitude.push_back(100), v.owner.push_back(-1);
			};
			double x, y;
			for (int h = 0; h < 2; h++)
				for (const Led &l : leds[h]) {
					V3 at, d;
					const Pose P = Truth(h, t);
					const double c0 = Seen(P, l, v.centre, at, d);
					const V3 q = l.pos - kRing[h];
					if (dark[h] || c0 < 0.2 || fabs(remainder(atan2(q.y, q.x) - covered[h], 2 * M_PI)) < hide * M_PI || U() < 0.15 ||
					    !c.Project(v.worldFromCam.T() * d, x, y))
						continue;
					put(x + 0.25 * N(), y + 0.25 * N());
				}
			for (int i = 0; i < lamps; i++)
				if (c.Project(v.worldFromCam.T() * lampDirs[i], x, y))
					put(x, y);
			vs.push_back(v);
		}
		return vs;
	}
};

struct Tally
{
	int sets = 0, found[2] = {}, wrong[2] = {}, longest[2] = {}, gap[2] = {};
	double worstMm = 0;
};
static double g_t = 1; // the simulation's time, s
static double g_imu = 1;
static Tally Run(World &w, Tracker &T, double secs, const V3 *lamps, const Avoid *avoid = nullptr)
{
	Tally r;
	for (const double end = g_t + secs; g_t < end; g_t += 1 / 30.0) {
		for (; g_imu < g_t + 0.005; g_imu += 0.005)
			for (int h = 0; h < 2; h++)
				T.filter[h].Imu(w.Imu(h, g_imu));
		if (++r.sets % 20 == 0)
			w.covered[0] = U() * 6.28, w.covered[1] = U() * 6.28;
		std::vector<View> vs = w.Look(g_t, lamps);
		const bool awake[2] = {true, true};
		Sighting s[2];
		std::vector<Avoid> av;
		if (avoid)
			av.push_back(*avoid);
		T.Step(vs, awake, (int64_t)(g_t * 1e9), av, 2, s);
		for (int h = 0; h < 2; h++) {
			r.gap[h]++;
			if (s[h].how == Sighting::kNone)
				continue;
			const Pose P = w.Truth(h, g_t);
			const double mm = (s[h].fix.pose.p - P.p).Norm() * 1e3, deg = AngleBetween(s[h].fix.pose.R, P.R) * 180 / M_PI;
			if (mm > 30 || deg > 8) {
				r.wrong[h]++;
				continue;
			}
			r.found[h]++, r.worstMm = std::max(r.worstMm, mm);
			r.longest[h] = std::max(r.longest[h], r.gap[h]), r.gap[h] = 0;
		}
	}
	return r;
}
static void Start(World &w, Tracker &T)
{
	g_t = g_imu = 1;
	g_seed = 12345;
	for (int h = 0; h < 2; h++)
		T.leds[h] = w.leds[h], T.Forget(h);
}

static void TestBlobs()
{
	static uint8_t img[480][640];
	for (auto &row : img)
		for (uint8_t &p : row)
			p = (uint8_t)(4 + 3 * U());
	auto spot = [&](double x, double y, double peak, double size) {
		for (int v = (int)y - 8; v <= (int)y + 8; v++)
			for (int u = (int)x - 8; u <= (int)x + 8; u++)
				img[v][u] = (uint8_t)std::min(255.0, img[v][u] + peak * exp(-((u - x) * (u - x) + (v - y) * (v - y)) / (2 * size * size)));
	};
	spot(100.3, 200.6, 30, 1.0);  // dim
	spot(160.0, 96.0, 900, 1.5);  // saturated, across four tiles' corner
	spot(300.5, 300.2, 120, 1.2);
	spot(310.0, 300.0, 120, 1.2); // a neighbour 10 px away
	for (int y = 400; y < 440; y++) // a lamp, too large
		for (int x = 400; x < 440; x++)
			img[y][x] = 255;
	for (int x = 500; x < 560; x++) // a streak
		img[100][x] = 80;
	q1blobs::Finder f;
	std::vector<q1blobs::Blob> b;
	f.Find(&img[0][0], 640, 480, 640, b);
	CHECK(b.size() == 4);
	const double want[4][2] = {{160, 96}, {100.3, 200.6}, {300.5, 300.2}, {310, 300}};
	for (const auto &q : want) {
		double best = 9;
		for (const q1blobs::Blob &p : b)
			best = std::min(best, hypot(p.x - q[0], p.y - q[1]));
		CHECK(best < 0.3);
	}

	// daylight: a lit room with its grain (5 DN), a window's edge. 2026-12-20: 300 grains an image passed for LEDs
	for (int y = 0; y < 480; y++)
		for (int x = 0; x < 640; x++)
			img[y][x] = (uint8_t)std::min(255.0, std::max(0.0, 45 + 0.04 * x + 5 * N() + (x > 450 && y < 150 ? 110 : 0)));
	for (int i = 0; i < 8; i++)
		spot(60 + 45 * i, 250.4, 90, 1.2);
	f.Find(&img[0][0], 640, 480, 640, b);
	CHECK(b.size() < 8 + 15);
	for (int i = 0; i < 8; i++) {
		double best = 9;
		for (const q1blobs::Blob &p : b)
			best = std::min(best, hypot(p.x - (60 + 45 * i), p.y - 250.4));
		CHECK(best < 0.5);
	}

	// a LED held close: a spot too large for one at arm's length
	for (auto &row : img)
		for (uint8_t &p : row)
			p = 4;
	for (int y = -10; y <= 10; y++)
		for (int x = -10; x <= 10; x++)
			if (x * x + y * y <= 100)
				img[200 + y][300 + x] = 200;
	f.Find(&img[0][0], 640, 480, 640, b);
	CHECK(b.empty());
	f.Find(&img[0][0], 640, 480, 640, b, q1blobs::Limits{600, 36});
	CHECK(b.size() == 1 && hypot(b[0].x - 300, b[0].y - 200) < 0.3);
}

//! LEDs that are a millimetre or two from where the model has them: no matter at arm's length, too far off in pixels up close
static void TestNear()
{
	const std::vector<Led> model = Ring(1);
	std::vector<Led> real;
	Params arm, close;
	close.nearM = 0.35;
	auto fit = [&](double dist, const Params &prm) {
		View v;
		v.cam = &g_cam[0], v.f = g_cam[0].f, v.centre = g_cam[0].t, v.worldFromCam = g_cam[0].R;
		Pose P;
		P.R = Turn(0.4, 0.3, 0);
		P.p = v.centre + v.worldFromCam * V3(0, 0, dist) - P.R * kRing[1];
		for (const Led &l : real) {
			V3 x, d;
			if (Seen(P, l, v.centre, x, d) > 0.2)
				v.rays.push_back(d), v.amplitude.push_back(100), v.owner.push_back(-1);
		}
		const std::vector<View> views{v};
		return Fit(P, model, views, P.R, OriInfo{1e3, 1e3}, prm);
	};
	// Over many draws: one alone said it with one compiler and not with another, which takes the three N() in another order (2026-12-27)
	double rms0 = 0, rms1 = 0;
	size_t seen0 = 0, seen1 = 0;
	for (uint32_t draw = 1; draw <= 40; draw++) {
		g_seed = draw;
		real = model;
		for (Led &l : real) {
			const double x = N(), y = N(), z = N();
			l.pos = l.pos + V3(x, y, z) * 0.001;
		}
		const Result far0 = fit(0.6, arm), far1 = fit(0.6, close), near0 = fit(0.15, arm), near1 = fit(0.15, close);
		CHECK(far0.rmsPx < 0.6 && far0.rmsPx == far1.rmsPx && far0.score == far1.score); // unchanged beyond nearM
		CHECK(near1.inliers >= near0.inliers);
		rms0 += near0.rmsPx / 40, rms1 += near1.rmsPx / 40;
		seen0 += (size_t)near0.inliers, seen1 += (size_t)near1.inliers;
	}
	CHECK(rms0 > 0.6 && rms1 < 0.75 * rms0);
	CHECK(seen1 > seen0 + 40); // one LED more in each, at the least
	CHECK(SenseTuning().prm.nearM > 0 && SenseTuning().bigSpots && !Tuning().prm.nearM && !Tuning().bigSpots);
}

//! The tiles' medians by counting give what std::nth_element gave (the finder's output must not change)
static void TestKthByCount()
{
	uint32_t seed = 11;
	uint16_t count[256] = {};
	bool same = true;
	for (int t = 0; t < 2000; t++) {
		uint8_t v[64], w[64];
		const int n = 1 + (int)((seed = seed * 1103515245u + 12345u) >> 16) % 64, spread = t % 3 == 0 ? 256 : t % 3 == 1 ? 20 : 3;
		for (int i = 0; i < n; i++)
			v[i] = w[i] = (uint8_t)(((seed = seed * 1103515245u + 12345u) >> 16) % spread);
		const int k = n / 2;
		std::nth_element(w, w + k, w + n);
		same = same && q1blobs::KthByCount(v, n, k, count) == w[k];
		// and the deviation as the finder had it: nth_element of |v - median|
		const int med = w[k];
		for (int i = 0; i < n; i++)
			w[i] = (uint8_t)abs(v[i] - med);
		std::nth_element(w, w + k, w + n);
		int m2, dev;
		q1blobs::MedianSpread(v, n, count, m2, dev);
		same = same && m2 == med && dev == w[k];
	}
	for (int i = 0; i < 256; i++)
		same = same && count[i] == 0;
	CHECK(same);
}

//! The filter stays sound whatever it goes through: moved, put down, silent, seen and not. Its covariance blocks went unsymmetric by
//! rounding, that grew, mostly at rest: 1 run of these in 360 ended with a negative variance or the controller at 1e17 m (worn,
//! 2026-12-23: the right one "flies away to infinity" as it was picked up)
static void TestSound()
{
	int bad = 0;
	for (uint32_t run = 0; run < 1500; run++) {
		uint64_t x = run * 2654435761u + 1;
		auto U = [&](double a, double b) {
			x = x * 6364136223846793005ull + 1442695040888963407ull;
			return a + (b - a) * (double)(x >> 40) / (double)(1 << 24);
		};
		auto G = [&](double s) { return s * (U(-1, 1) + U(-1, 1) + U(-1, 1)); };
		HandFilter f;
		const V3 p(0, 0, -0.5), bias(G(0.3), G(0.3), G(0.3));
		const double slow = run % 2 ? 0.05 : 0.005;
		int64_t t = 1000000000, nextFix = 0;
		bool seen = false, sound = true;
		for (int seg = 0; seg < 10 && sound; seg++) {
			const int mode = (int)U(0, 4); // in motion, at rest, silent, in motion out of sight
			if (mode == 2)
				t += (int64_t)(U(0.05, 8) * 1e9);
			const int64_t end = t + (int64_t)((mode == 0 ? U(1, 6) : mode == 1 ? U(0.3, 10) : mode == 3 ? U(0.2, 2) : 0) * 1e9);
			const bool fixes = mode == 0 || (mode == 1 && U(0, 1) < 0.3), rest = mode == 1;
			while (t < end && sound) {
				t += (int64_t)((rest && U(0, 1) < 0.5 ? slow : 0.005) * 1e9);
				ImuSample s;
				s.t = t, s.acc = bias + V3(G(rest ? 0.03 : 3), G(rest ? 0.03 : 3), G(rest ? 0.03 : 3));
				s.gyro = V3(G(rest ? 0.01 : 1.5), G(rest ? 0.01 : 1.5), 0);
				f.Imu(s);
				if (fixes && t > nextFix) {
					nextFix = t + 40000000;
					Result r{};
					r.pose.p = p + V3(G(0.002), G(0.002), G(0.004));
					double a[6][6];
					for (auto &row : a)
						for (double &v : row)
							v = G(1);
					const double scale = pow(10, U(-4, -2));
					for (int i = 0; i < 6; i++)
						for (int j = 0; j < 6; j++) {
							r.cov[i][j] = 0;
							for (int k = 0; k < 6; k++)
								r.cov[i][j] += a[i][k] * a[j][k] * scale * scale;
						}
					f.Correct(t - (int64_t)(U(0.015, 0.06) * 1e9), r, !seen || U(0, 1) < 0.02);
					seen = true;
				}
				Estimate e;
				if (seen && f.Predict(t, e))
					sound = e.posSigma >= 0 && e.posSigma < 1e4 && e.velocity.Norm() < 1000;
			}
		}
		bad += !sound;
	}
	CHECK(bad == 0);
}

//! Samples dated minutes ahead (q1wmr_ledsync.h, TimeSync, until 2026-12-27) do not keep the ones after them out
static void TestDatedAhead()
{
	HandFilter f;
	int64_t t = 1000000000;
	auto run = [&](int64_t ahead, int n) {
		for (int i = 0; i < n; i++) {
			ImuSample s;
			s.t = (t += 5000000) + ahead;
			f.Imu(s);
		}
	};
	M3 imu;
	run(0, 200);
	CHECK(f.Orientation(t, imu));
	run(150000000000ll, 100);
	run(0, 20);
	CHECK(f.Orientation(t, imu));
}

int main()
{
	TestKthByCount();
	TestSound();
	TestDatedAhead();
	Cameras();
	TestBlobs();
	TestNear();
	V3 lamps[40];
	g_seed = 99;
	for (V3 &l : lamps)
		l = V3(N(), 0.3 * N(), -1).Unit();

	// both followed together, crossing in front of each other, part of their LEDs under the hand, lamps about: found within
	// half a second, nearly always seen after, never one taken for the other
	for (const double gap : {0.2, 0.0, -0.2})
		for (const double speed : {1.0, 3.0}) {
			World w;
			Tracker T;
			w.gap = gap, w.speed = speed;
			Start(w, T);
			const Tally r = Run(w, T, 12, lamps);
			for (int h = 0; h < 2; h++) {
				CHECK(r.found[h] > 0.93 * r.sets);
				CHECK(r.wrong[h] == 0);
				CHECK(r.longest[h] < 15);
			}
		}

	// a controller put down, its LEDs dark, the other one moving past: never found on the other's LEDs (2026-12-20, on a
	// recording: 8 LEDs, 155 degrees off its own heading)
	{
		World w;
		Tracker T;
		w.still[1] = true;
		Start(w, T);
		Run(w, T, 2, lamps);
		w.dark[1] = true;
		const Tally r = Run(w, T, 10, lamps);
		CHECK(r.found[1] == 0 && r.wrong[1] == 0);
		CHECK(r.found[0] > 0.93 * r.sets);
		// and the filter has it where it was
		Estimate e;
		CHECK(T.filter[1].Predict((int64_t)(g_t * 1e9), e) && (e.pose.p - w.Truth(1, 0).p).Norm() < 0.01 && e.posSigma < 0.03);
		// in sight again: at once
		w.dark[1] = false;
		const Tally q = Run(w, T, 1, lamps);
		CHECK(q.found[1] > 0.9 * q.sets);
	}

	// a wrong heading (a first pose on lamps): the right one comes through
	{
		World w;
		Tracker T;
		Start(w, T);
		w.dark[0] = w.dark[1] = true;
		Run(w, T, 0.2, lamps);
		Result lie;
		lie.ok = true;
		lie.pose.p = V3(-0.5, 0.2, -0.3);
		lie.pose.R = RotY(2.5) * w.Truth(0, g_t).R;
		for (int i = 0; i < 6; i++)
			lie.cov[i][i] = 1e-5;
		CHECK(T.filter[0].Correct((int64_t)((g_t - 1 / 30.0) * 1e9), lie, true));
		w.dark[0] = w.dark[1] = false;
		const Tally r = Run(w, T, 2, lamps);
		CHECK(r.found[0] > 0.75 * r.sets && r.longest[0] < 15);
	}

	// out of sight for a second, then back elsewhere
	{
		World w;
		Tracker T;
		Start(w, T);
		Run(w, T, 2, lamps);
		w.dark[0] = true;
		Run(w, T, 1, lamps);
		w.dark[0] = false;
		const Tally r = Run(w, T, 2, lamps);
		CHECK(r.longest[0] <= 5 && r.wrong[0] == 0);
	}

	// where a Touch controller is, nothing is taken
	{
		World w;
		Tracker T;
		w.still[0] = true;
		Start(w, T);
		Avoid a;
		a.p = w.Truth(0, 0).p + w.Truth(0, 0).R * kRing[0];
		const Tally r = Run(w, T, 2, lamps, &a);
		CHECK(r.found[0] == 0 && r.wrong[0] == 0 && r.found[1] > 0.7 * r.sets);
	}

	// with nothing but lamps: nothing found
	{
		World w;
		Tracker T;
		w.lamps = 40, w.dark[0] = w.dark[1] = true;
		Start(w, T);
		const Tally r = Run(w, T, 10, lamps);
		CHECK(r.wrong[0] + r.wrong[1] == 0);
	}
	printf(fails ? "test_wmr_track: %d failure(s)\n" : "test_wmr_track: ok\n", fails);
	return fails ? 1 : 0;
}
