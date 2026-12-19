// Unit test of wmr_fusion.h (a WMR controller's position from its IMU and the cameras) on synthetic motion: swings of
// the hand (up to ~18 m/s^2), the IMU at 115 Hz with a bias, noise and a tilt error letting gravity in, the optical
// fixes at 30 Hz, 2 mm of noise, each known 30 ms after its capture.
// g++ -std=c++17 -O2 test_wmr_fusion.cpp && ./a.out
#include "wmr_fusion.h"

#include <stdio.h>
#include <stdlib.h>

using namespace q1opt;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                        \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

static double Rand(unsigned &s) // -1..1
{
	s = s * 1664525u + 1013904223u;
	return ((s >> 8) & 0xffff) / 32767.5 - 1;
}
static double Gauss(unsigned &s)
{
	double a = 0;
	for (int i = 0; i < 6; i++)
		a += Rand(s);
	return a / sqrt(2.0); // variance 6 * 1/3 / 2 = 1
}

//! the hand: swings on three axes (metres, seconds)
static V3 Pos(double t)
{
	return V3(0.2 * sin(2 * M_PI * 1.5 * t), 0.1 * sin(2 * M_PI * 1.1 * t + 1), -0.4 + 0.15 * sin(2 * M_PI * 0.7 * t + 2));
}
static V3 Acc(double t)
{
	const double w1 = 2 * M_PI * 1.5, w2 = 2 * M_PI * 1.1, w3 = 2 * M_PI * 0.7;
	return V3(-0.2 * w1 * w1 * sin(w1 * t), -0.1 * w2 * w2 * sin(w2 * t + 1), -0.15 * w3 * w3 * sin(w3 * t + 2));
}

struct Run
{
	double rmsNow = 0, worstNow = 0, rmsCap = 0, lostEnd = 0, naiveRms = 0;
};

//! fixes every 1/30 s except in [lostFrom, lostTo); the error of At(newest sample) checked after each IMU sample
static Run Simulate(double seconds, double lostFrom, double lostTo, bool imu = true)
{
	HandFilter f;
	unsigned seed = 12345;
	const double heading = 0.8; // the IMU's frame is turned by this against the world
	const V3 bias(0.15, -0.1, 0.2);
	const int64_t imuStep = 8700000, camStep = 33333333, latency = 30000000;
	struct Pending
	{
		int64_t t;
		V3 p;
	};
	std::vector<Pending> pending;
	int64_t nextCam = 0;
	Run r;
	int nNow = 0, nCap = 0, nNaive = 0;
	V3 lastFix, lastFixVel;
	int64_t lastFixT = -1;
	for (int64_t t = 0; t < (int64_t)(seconds * 1e9); t += imuStep) {
		const double ts = t * 1e-9;
		// the IMU: the world acceleration seen in its own frame, plus bias, noise and 2 degrees of tilt error (gravity), its
		// time 4 ms late against the cameras'
		const double tilt = 0.035 * sin(2 * M_PI * 0.3 * ts);
		V3 a = Acc(ts) + bias + V3(9.81 * tilt, 0, 0) + V3(Gauss(seed), Gauss(seed), Gauss(seed)) * 0.05;
		f.Imu(t + 4000000, Quat(), imu ? RotY(-heading) * a : V3(), heading);
		// the camera frames captured up to now, known 30 ms later
		while (nextCam <= t) {
			if (!(nextCam * 1e-9 >= lostFrom && nextCam * 1e-9 < lostTo))
				pending.push_back({nextCam, Pos(nextCam * 1e-9) + V3(Gauss(seed), Gauss(seed), Gauss(seed)) * 0.002});
			nextCam += camStep;
		}
		while (!pending.empty() && pending.front().t + latency <= t) {
			const Pending pf = pending.front();
			pending.erase(pending.begin());
			f.Correct(pf.t, pf.p, 0.002);
			// the earlier way: the last fix carried by a smoothed velocity
			if (lastFixT >= 0)
				lastFixVel = lastFixVel + ((pf.p - lastFix) * (1e9 / (pf.t - lastFixT)) - lastFixVel) * 0.5;
			lastFix = pf.p, lastFixT = pf.t;
			// the prediction at a capture time, as the tracker asks
			V3 p, v;
			if (ts > 1 && f.At(pf.t, p, v)) {
				const double e = (p - Pos(pf.t * 1e-9)).Norm();
				r.rmsCap += e * e, nCap++;
			}
		}
		V3 p, v;
		if (ts > 1 && f.At(t, p, v)) {
			const double e = (p - Pos(ts)).Norm();
			const bool lost = ts >= lostFrom && ts < lostTo;
			if (!lost) {
				r.rmsNow += e * e, nNow++;
				r.worstNow = std::max(r.worstNow, e);
				if (lastFixT >= 0) {
					const V3 naive = lastFix + lastFixVel * std::min(0.1, (t - lastFixT) * 1e-9);
					const double en = (naive - Pos(ts)).Norm();
					r.naiveRms += en * en, nNaive++;
				}
			} else if (ts + imuStep * 1e-9 >= lostTo) {
				r.lostEnd = e;
			}
		}
	}
	r.rmsNow = sqrt(r.rmsNow / std::max(1, nNow));
	r.rmsCap = sqrt(r.rmsCap / std::max(1, nCap));
	r.naiveRms = sqrt(r.naiveRms / std::max(1, nNaive));
	return r;
}

static void TestTracking()
{
	const Run r = Simulate(6, 100, 100);
	printf("test_wmr_fusion: tracking: now %.1f mm RMS (worst %.1f), at the capture %.1f mm; last fix + velocity %.1f "
	       "mm\n",
	       r.rmsNow * 1e3, r.worstNow * 1e3, r.rmsCap * 1e3, r.naiveRms * 1e3);
	// 2026-12-18: 4.5 mm (worst 9.4), 3.9 mm at the capture, 43.6 mm the earlier way
	CHECK(r.rmsNow < 0.006);
	CHECK(r.worstNow < 0.015);
	CHECK(r.rmsCap < 0.005);
	CHECK(r.rmsNow < r.naiveRms / 3);
}

static void TestShortLoss()
{
	// 200 ms without a fix in the middle of a swing: the IMU carries it
	const Run r = Simulate(4, 2.0, 2.2);
	const Run blind = Simulate(4, 2.0, 2.2, false);
	printf("test_wmr_fusion: 200 ms without the cameras: %.1f mm off at the end (%.1f mm without the IMU)\n",
	       r.lostEnd * 1e3, blind.lostEnd * 1e3);
	CHECK(r.lostEnd < 0.025); // 2026-12-18: 17 mm, 185 mm without the IMU
	CHECK(blind.lostEnd > 0.03); // the test means something
}

static void TestGateAndRestart()
{
	HandFilter f;
	int64_t t = 0;
	auto still = [&](int count) {
		for (int i = 0; i < count; i++, t += 8700000)
			f.Imu(t, Quat(), V3(), 0);
	};
	still(2);
	CHECK(f.Correct(t - 1000000, V3(0, 0, -0.5), 0.002));
	for (int k = 0; k < 20; k++) {
		still(4);
		CHECK(f.Correct(t - 1000000, V3(0, 0, -0.5), 0.002));
	}
	// one wrong pose 10 cm away: not taken
	still(4);
	CHECK(!f.Correct(t - 1000000, V3(0.1, 0, -0.5), 0.002));
	V3 p, v;
	CHECK(f.At(t, p, v) && (p - V3(0, 0, -0.5)).Norm() < 0.002);
	// three in a row agreeing: the controller did move (or the filter was wrong): taken
	still(4);
	CHECK(!f.Correct(t - 1000000, V3(0.1, 0, -0.5), 0.002));
	still(4);
	CHECK(f.Correct(t - 1000000, V3(0.1, 0, -0.5), 0.002));
	CHECK(f.At(t, p, v) && (p - V3(0.1, 0, -0.5)).Norm() < 0.002);
	// a fix after 0.6 s without any: the filter starts again from it
	still(70);
	CHECK(f.Correct(t - 1000000, V3(-0.3, 0.2, -0.4), 0.002));
	CHECK(f.At(t, p, v) && (p - V3(-0.3, 0.2, -0.4)).Norm() < 0.002 && v.Norm() < 1e-9);
	// a search's fix 30 cm away (the tracking searched because the prediction had gone wrong): taken at once
	still(4);
	CHECK(f.Correct(t - 1000000, V3(-0.3, 0.2, -0.4), 0.002));
	still(4);
	CHECK(!f.Correct(t - 1000000, V3(0, 0.2, -0.4), 0.002));
	still(4);
	CHECK(f.Correct(t - 1000000, V3(0, 0.2, -0.4), 0.002, true));
	CHECK(f.At(t, p, v) && (p - V3(0, 0.2, -0.4)).Norm() < 0.002);
	// a capture older than the history: refused
	CHECK(!f.Correct(t - 2000000000ll, V3(), 0.002));
}

static void TestOrientation()
{
	HandFilter f;
	Quat a, b{cos(0.1), 0, sin(0.1), 0}; // 0.2 rad about y
	f.Imu(1000000000, a, V3(), 0);
	f.Imu(1010000000, b, V3(), 0);
	M3 r;
	CHECK(f.OrientationAt(1005000000, r));
	CHECK(fabs(Heading(r) - 0.1) < 1e-3 || fabs(Heading(r) + 0.1) < 1e-3);
	CHECK(f.OrientationAt(1040000000, r));  // after the newest, within 50 ms
	CHECK(!f.OrientationAt(1100000000, r)); // too far
}

//! A controller put down: at rest after 3 s without turning or accelerating past a hand's tremor; held in a hand (a
//! tremor of ~0.1 rad/s, 0.2 m/s^2) it is not; moved again, at once not at rest
static void TestStill()
{
	StillDetector st;
	unsigned seed = 3;
	int64_t t = 1000000000;
	bool restedWhileHeld = false;
	for (int i = 0; i < 1000; i++, t += 5000000) { // held 5 s
		st.Sample(t, V3(Gauss(seed), Gauss(seed), Gauss(seed)) * 0.06, V3(Gauss(seed), Gauss(seed), Gauss(seed)) * 0.2);
		restedWhileHeld |= st.Resting();
	}
	const int64_t down = t;
	int64_t restAt = 0;
	for (int i = 0; i < 1000; i++, t += 5000000) { // on the table 5 s: the IMU's noise only
		st.Sample(t, V3(Gauss(seed), Gauss(seed), Gauss(seed)) * 0.005, V3(Gauss(seed), Gauss(seed), Gauss(seed)) * 0.05);
		if (!restAt && st.Resting())
			restAt = t;
	}
	st.Sample(t, V3(0.5, 0, 0), V3()); // picked up
	printf("test_wmr_fusion: at rest %.1f s after it was put down, %s while held, %s once picked up\n",
	       (restAt - down) * 1e-9, restedWhileHeld ? "at rest" : "not at rest", st.Resting() ? "still at rest" : "moving");
	CHECK(!restedWhileHeld && restAt && restAt - down <= StillDetector::kRestNs + 10000000 && !st.Resting());
}

int main()
{
	TestStill();
	TestTracking();
	TestShortLoss();
	TestGateAndRestart();
	TestOrientation();
	printf(fails ? "test_wmr_fusion: %d failure(s)\n" : "test_wmr_fusion: ok\n", fails);
	return fails ? 1 : 0;
}
