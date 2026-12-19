// wmr_optical.h on synthetic frames: a ring of 32 LEDs like a WMR controller's (Monado's ring sizes), four fisheye cameras
// placed like the Quest's, blobs with pixel noise, lamps and missing LEDs; the pose found from the IMU's tilt alone
// (acquisition) and from a prediction (tracking).
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <chrono>

#include "wmr_optical.h"
#include "wmr_track.h"
// last: the constellation tracker vendored from thaytan's Monado branch (constellation/NOTICE.md)
#include "wmr_constellation.h"

using namespace q1opt;

// the tests' own generator (splitmix64): rand() differs between C libraries (glibc, macOS, MinGW), and the noise it
// drew decided some tests' margins (TestAcquireHidden failed on macOS, 2026-12-19)
static uint64_t g_rng = 1;
static void Seed(uint64_t s) { g_rng = s; }
static double Rand(double a, double b)
{
	uint64_t z = (g_rng += 0x9e3779b97f4a7c15ull);
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
	z ^= z >> 31;
	return a + (b - a) * ((z >> 11) * (1.0 / 9007199254740992.0));
}
static double Gauss()
{
	double u = Rand(1e-9, 1), v = Rand(0, 1);
	return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

//! 32 LEDs: 24 around the ring's outer cone, 8 on its top face (OpenXR body axes: the ring above and ahead of the grip)
static std::vector<Led> RingModel()
{
	std::vector<Led> leds;
	const double h = 0.0219, rTop = 0.1128 / 2, rBottom = 0.0938 / 2;
	const V3 centre(0, 0.045, -0.035), axis = V3(0, 1, 0.5).Unit(); // the ring leans forward
	V3 u = axis.Cross(V3(1, 0, 0)).Unit(), w = axis.Cross(u);
	const double slope = atan2(rTop - rBottom, h);
	// irregular, as the real ones (a regular ring looks the same turned about its axis: wrong poses that fit)
	static const double jitter[24] = {0.9, -2.1, 3.0, -0.4, 1.7, -3.3, 2.4, 0.2, -1.5, 3.6, -2.7, 1.1,
	                                  -0.8, 2.9, -3.8, 0.6, 1.9, -1.2, 3.3, -2.5, 0.4, -3.0, 2.2, -0.1};
	static const double level[24] = {0.2, 0.8, 0.5, 0.9, 0.3, 0.6, 0.85, 0.15, 0.7, 0.4, 0.95, 0.25,
	                                 0.55, 0.1, 0.75, 0.45, 0.9, 0.3, 0.65, 0.2, 0.8, 0.5, 0.35, 0.7};
	for (int i = 0; i < 24; i++) {
		double a = 2 * M_PI * i / 24 + jitter[i] * M_PI / 180 * 2, z = h * level[i], r = rBottom + (rTop - rBottom) * z / h;
		V3 radial = u * cos(a) + w * sin(a);
		Led l;
		l.pos = centre + axis * z + radial * r;
		l.normal = (radial * cos(slope) - axis * sin(slope)).Unit();
		leds.push_back(l);
	}
	for (int i = 0; i < 8; i++) {
		double a = 2 * M_PI * (i + 0.5) / 8 + jitter[i * 3] * M_PI / 180 * 3;
		V3 radial = u * cos(a) + w * sin(a);
		Led l;
		l.pos = centre + axis * h + radial * ((rTop + rBottom) / 2 * (0.85 + 0.05 * (i % 3)));
		l.normal = (axis + radial * 0.3).Unit();
		leds.push_back(l);
	}
	return leds;
}

//! the Quest's four cameras, roughly: at the front corners, the bottom pair looking down and out, the top pair up and out
static std::vector<Camera> Cameras()
{
	struct Spec
	{
		V3 pos, look;
	} spec[4] = {{V3(-0.07, -0.03, -0.06), V3(-0.35, -0.55, -0.75)},
	             {V3(0.07, -0.03, -0.06), V3(0.35, -0.55, -0.75)},
	             {V3(-0.08, 0.03, -0.05), V3(-0.75, 0.35, -0.55)},
	             {V3(0.08, 0.03, -0.05), V3(0.75, 0.35, -0.55)}};
	std::vector<Camera> cams;
	for (const Spec &s : spec) {
		Camera c;
		V3 z = s.look.Unit(), x = z.Cross(V3(0, 1, 0)).Unit(), y = z.Cross(x);
		for (int r = 0; r < 3; r++) {
			c.R.m[r][0] = r == 0 ? x.x : r == 1 ? x.y : x.z;
			c.R.m[r][1] = r == 0 ? y.x : r == 1 ? y.y : y.z;
			c.R.m[r][2] = r == 0 ? z.x : r == 1 ? z.y : z.z;
		}
		c.t = s.pos;
		cams.push_back(c);
	}
	return cams;
}

//! the views of a frame: each facing LED's projection with noise, some dropped, some lamps added; head at the origin
static std::vector<View> Render(const std::vector<Camera> &cams, const std::vector<Led> &leds, const Pose &P, double noisePx,
                                double dropFrac, int lamps, int *seen)
{
	std::vector<View> views;
	*seen = 0;
	for (const Camera &c : cams) {
		View v;
		v.centre = c.t;
		v.worldFromCam = c.R;
		v.cam = &c;
		v.f = c.f;
		for (const Led &l : leds) {
			V3 x, dir;
			if (!Facing(P, l, c.t, 0.25, x, dir) || Rand(0, 1) < dropFrac)
				continue;
			double px, py;
			if (!c.Project(c.R.T() * (x - c.t), px, py))
				continue;
			Blob b;
			b.x = px + noisePx * Gauss(), b.y = py + noisePx * Gauss(), b.area = 4, b.peak = 200;
			v.blobs.push_back(b);
			(*seen)++;
		}
		for (int i = 0; i < lamps; i++) {
			Blob b;
			b.x = Rand(20, 620), b.y = Rand(20, 460), b.area = 6, b.peak = 255;
			v.blobs.push_back(b);
		}
		for (const Blob &b : v.blobs)
			v.rays.push_back(c.R * c.Unproject(b.x, b.y));
		views.push_back(v);
	}
	return views;
}

static Pose RandomPose()
{
	Pose P;
	// in front of and below the head, as held
	P.p = V3(Rand(-0.3, 0.3), Rand(-0.45, 0.0), Rand(-0.6, -0.25));
	P.R = RotY(Rand(-M_PI, M_PI)) * Exp(V3(Rand(-0.8, 0.8), 0, Rand(-0.8, 0.8)));
	return P;
}

static void TestUnproject()
{
	Camera c;
	c.p[0] = 0.001, c.p[1] = -0.0008;
	for (int i = 0; i < 200; i++) {
		V3 d = V3(Rand(-1, 1), Rand(-1, 1), Rand(0.2, 1)).Unit();
		double px, py;
		if (!c.Project(d, px, py))
			continue;
		V3 back = c.Unproject(px, py);
		assert(RayAngle(d, back) < 1e-6);
	}
}

static void TestBlobs()
{
	static uint8_t img[480][640];
	memset(img, 0, sizeof(img));
	struct S
	{
		double x, y;
	} spots[3] = {{100.3, 50.7}, {320.5, 240.25}, {600.8, 400.1}};
	for (const S &s : spots)
		for (int y = (int)s.y - 4; y <= (int)s.y + 4; y++)
			for (int x = (int)s.x - 4; x <= (int)s.x + 4; x++) {
				double d2 = (x - s.x) * (x - s.x) + (y - s.y) * (y - s.y);
				img[y][x] = (uint8_t)std::min(255.0, 250 * exp(-d2 / 2.0));
			}
	for (int y = 300; y < 340; y++) // a lamp: too big, left out
		for (int x = 50; x < 90; x++)
			img[y][x] = 255;
	std::vector<Blob> b;
	FindBlobs(&img[0][0], 640, 480, 640, 40, 400, b);
	assert(b.size() == 3);
	for (const S &s : spots) {
		bool found = false;
		for (const Blob &x : b)
			found |= fabs(x.x - s.x) < 0.15 && fabs(x.y - s.y) < 0.15;
		assert(found);
	}
	// the 8-pixel skip (threshold 64 and up) finds the same spots
	std::vector<Blob> b64;
	FindBlobs(&img[0][0], 640, 480, 640, 64, 400, b64);
	assert(b64.size() == 3);
	for (const S &s : spots) {
		bool found = false;
		for (const Blob &x : b64)
			found |= fabs(x.x - s.x) < 0.2 && fabs(x.y - s.y) < 0.2;
		assert(found);
	}
}

static void TestAcquireAndTrack()
{
	const std::vector<Led> leds = RingModel();
	const std::vector<Camera> cams = Cameras();
	Params prm;
	int tried = 0, acquired = 0, tracked = 0, wrong = 0;
	double worstPos = 0, worstAng = 0, slowest = 0;
	Seed(7);
	for (int k = 0; k < 60; k++) {
		Pose truth = RandomPose();
		int seen = 0;
		std::vector<View> views = Render(cams, leds, truth, 0.35, 0.1, 2, &seen);
		if (seen < 7)
			continue; // facing away or out of view: nothing to find
		tried++;
		// the IMU: right tilt (within half a degree), heading off by anything
		M3 imu = RotY(Rand(-M_PI, M_PI)) * Exp(V3(Gauss(), 0, Gauss()) * 0.004) * truth.R;
		const auto t0 = std::chrono::steady_clock::now(); // not clock_gettime: MinGW (the Windows unit tests) lacks it
		Result r = Acquire(imu, leds, views, prm);
		slowest = std::max(slowest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
		if (!r.ok)
			continue;
		double dp = (r.pose.p - truth.p).Norm(), da = AngleBetween(r.pose.R, truth.R) * 180 / M_PI;
		if (dp > 0.01 || da > 3)
			printf("  acquire %d: off by %.1f mm %.2f deg (%d inliers, %.2f px)\n", k, dp * 1e3, da, r.inliers, r.rmsPx);
		if (dp > 0.03 || da > 8)
			wrong++;
		acquired++;
		worstPos = std::max(worstPos, dp), worstAng = std::max(worstAng, da);
		// tracking: the next frame, 1 cm and 3 degrees away, predicted from this one
		Pose next = truth;
		next.p = next.p + V3(0.006, -0.005, 0.006);
		next.R = Exp(V3(0.03, 0.03, -0.02)) * next.R;
		std::vector<View> v2 = Render(cams, leds, next, 0.35, 0.1, 2, &seen);
		// the tracker's prediction: the IMU's new orientation on the heading found, the last position
		Pose pred;
		pred.R = Exp(V3(0.03, 0.03, -0.02)) * r.pose.R; // the IMU's rotation since, on the pose found
		pred.p = r.pose.p;
		Result t = Track(pred, pred.R, leds, v2, prm);
		if (!t.ok)
			printf("  track %d failed: seen %d, %d of %d expected, %.2f px\n", k, seen, t.inliers, t.expected, t.rmsPx);
		if (t.ok) {
			tracked++;
			if ((t.pose.p - next.p).Norm() > 0.01 || AngleBetween(t.pose.R, next.R) > 3 * M_PI / 180) {
				printf("  track %d: off by %.1f mm %.2f deg (%d of %d, %.2f px)\n", k, (t.pose.p - next.p).Norm() * 1e3,
				       AngleBetween(t.pose.R, next.R) * 180 / M_PI, t.inliers, t.expected, t.rmsPx);
				wrong++;
			}
		}
	}
	printf("test_wmr_optical: acquired %d of %d frames with the controller in view (worst %.1f mm, %.2f deg, slowest %.1f ms), "
	       "tracked %d, wrong %d\n", acquired, tried, worstPos * 1e3, worstAng, slowest, tracked, wrong);
	// never a wrong pose that looks right; nearly every frame found
	assert(wrong == 0 && tried >= 20 && acquired >= tried * 9 / 10 && tracked >= acquired * 9 / 10);
}

//! one frame set with the given constellations at their poses (each LED dropped with dropFrac)
static std::vector<View> RenderMany(const std::vector<Camera> &cams, const std::vector<const std::vector<Led> *> &models,
                                    const std::vector<Pose> &poses, double dropFrac)
{
	std::vector<View> views;
	for (const Camera &c : cams) {
		View v;
		v.centre = c.t, v.worldFromCam = c.R, v.cam = &c, v.f = c.f;
		for (size_t m = 0; m < models.size(); m++)
			for (const Led &l : *models[m]) {
				V3 x, dir;
				double px, py;
				if (!Facing(poses[m], l, c.t, 0.25, x, dir) || Rand(0, 1) < dropFrac || !c.Project(c.R.T() * (x - c.t), px, py))
					continue;
				Blob b;
				b.x = px + 0.35 * Gauss(), b.y = py + 0.35 * Gauss(), b.area = 4, b.peak = 200, b.sum = 400;
				v.blobs.push_back(b);
			}
		for (const Blob &b : v.blobs)
			v.rays.push_back(c.R * c.Unproject(b.x, b.y));
		views.push_back(v);
	}
	return views;
}

//! two controllers (the left one's LEDs mirrored) moving for 2 s in front of the head, through the Tracker
static void TestTrackerSequence()
{
	std::vector<Led> right = RingModel(), left = right;
	for (Led &l : left)
		l.pos.x = -l.pos.x, l.normal.x = -l.normal.x;
	const std::vector<Camera> cams = Cameras();
	Tracker tr;
	HandInput in[2];
	in[0].connected = in[1].connected = true;
	in[0].leds = left, in[1].leds = right;
	const double imuHeading[2] = {1.1, -2.3}; // each IMU's heading, unrelated to the world's
	Seed(11);
	int found[2] = {0, 0}, frames = 0, wrong = 0;
	double worst = 0, worstYaw = 0;
	for (int f = 0; f < 60; f++) {
		const double t = f / 30.0;
		Pose P[2];
		for (int h = 0; h < 2; h++) {
			const double s = h ? 1 : -1;
			P[h].p = V3(s * (0.18 + 0.06 * sin(2.1 * t)), -0.25 + 0.08 * sin(1.7 * t + h), -0.42 + 0.06 * cos(1.3 * t));
			P[h].R = RotY(s * 0.3 + 0.5 * sin(0.9 * t)) * Exp(V3(0.5 + 0.2 * sin(1.1 * t), 0, s * 0.2));
		}
		// both controllers in one frame set
		std::vector<View> views;
		for (const Camera &c : cams) {
			View v;
			v.centre = c.t, v.worldFromCam = c.R, v.cam = &c, v.f = c.f;
			for (int h = 0; h < 2; h++)
				for (const Led &l : (h ? right : left)) {
					V3 x, dir;
					double px, py;
					if (!Facing(P[h], l, c.t, 0.25, x, dir) || Rand(0, 1) < 0.1 || !c.Project(c.R.T() * (x - c.t), px, py))
						continue;
					Blob b;
					b.x = px + 0.35 * Gauss(), b.y = py + 0.35 * Gauss(), b.area = 4, b.peak = 200;
					v.blobs.push_back(b);
				}
			for (const Blob &b : v.blobs)
				v.rays.push_back(c.R * c.Unproject(b.x, b.y));
			views.push_back(v);
		}
		for (int h = 0; h < 2; h++)
			in[h].imu = RotY(-imuHeading[h]) * Exp(V3(Gauss(), 0, Gauss()) * 0.004) * P[h].R;
		tr.Step(views, in, (int64_t)(t * 1e9) + 1000000000);
		frames++;
		for (int h = 0; h < 2; h++) {
			const HandFix &fx = tr.Fix(h);
			if (!fx.valid || fx.captureNs != (int64_t)(t * 1e9) + 1000000000)
				continue;
			found[h]++;
			const double d = (fx.pose.p - P[h].p).Norm(), dy = fabs(remainder(fx.heading - imuHeading[h], 2 * M_PI));
			if (d > 0.03)
				wrong++;
			worst = std::max(worst, d), worstYaw = std::max(worstYaw, dy);
		}
	}
	printf("test_wmr_optical: sequence: left found in %d, right in %d of %d frame sets, worst %.1f mm, heading %.2f deg\n",
	       found[0], found[1], frames, worst * 1e3, worstYaw * 180 / M_PI);
	assert(wrong == 0 && found[0] >= frames * 8 / 10 && found[1] >= frames * 8 / 10 && worstYaw < 3 * M_PI / 180);
	// the pulse: full while not found, down while the blobs saturate, up while they are dim
	assert(NextPulse(100, false, 0) == 399);
	assert(NextPulse(320, true, 250) < 320 && NextPulse(300, true, 100) > 300 && NextPulse(300, true, 200) == 300);
	assert(NextPulse(260, true, 255) == kMinPulse && NextPulse(399, true, 50) == 399);
}

//! A Touch controller's LEDs where the WMR controller is not in view: with the same constellation and the same tilt
//! (the worst case) a search takes them for the controller; kept out, nothing is found.
static void TestTouchKeptOut()
{
	const std::vector<Led> leds = RingModel();
	const std::vector<Camera> cams = Cameras();
	Seed(21);
	int foundWith = 0, foundWithout = 0, tries = 0;
	for (int k = 0; k < 20; k++) {
		Pose touch = RandomPose();
		std::vector<View> views = RenderMany(cams, {&leds}, {touch}, 0.1);
		int nb = 0;
		for (const View &v : views)
			nb += (int)v.blobs.size();
		if (nb < 8)
			continue;
		tries++;
		HandInput in[2];
		in[1].connected = true, in[1].leds = leds;
		in[1].imu = RotY(0.7) * touch.R; // the WMR controller held at the Touch's tilt, somewhere out of view
		Tracker a, b;
		std::vector<View> v1 = views, v2 = views;
		a.Step(v1, in, 1000000000);
		b.Step(v2, in, 1000000000, {Avoid{touch.p + touch.R * V3(0, 0.04, -0.03), 0.15}});
		foundWithout += a.Fix(1).valid;
		foundWith += b.Fix(1).valid;
	}
	printf("test_wmr_optical: Touch controller in view, the WMR one not: taken for it %d of %d times, %d kept out\n",
	       foundWithout, tries, foundWith);
	assert(tries >= 10 && foundWithout >= tries / 2 && foundWith == 0);
}

//! A tracked WMR controller leaves the cameras' view and its prediction comes onto a Touch controller in view (the
//! same LEDs and tilt: the worst case): not taken for it (2026-12-19, worn: "the right WMR controller keeps getting
//! stuck on the Touch controllers"; the Touch's blobs were left to a hand predicted near it)
static void TestNotStuckOnTouch()
{
	const std::vector<Led> leds = RingModel();
	const std::vector<Camera> cams = Cameras();
	Seed(23);
	Tracker tr;
	HandInput in[2];
	in[1].connected = true, in[1].leds = leds;
	Pose wmr, touch;
	wmr.p = V3(0.15, -0.3, -0.45), wmr.R = RotY(0.3) * Exp(V3(0.6, 0, 0.1));
	touch.p = V3(-0.05, -0.35, -0.5), touch.R = wmr.R;
	int before = 0, onTouch = 0;
	for (int f = 0; f < 40; f++) {
		const int64_t ns = 1000000000 + (int64_t)f * 33333333;
		const bool gone = f >= 15; // out of view; the prediction carried to the Touch
		std::vector<View> views =
		    gone ? RenderMany(cams, {&leds}, {touch}, 0.1) : RenderMany(cams, {&leds, &leds}, {wmr, touch}, 0.1);
		in[1].imu = RotY(0.5) * wmr.R;
		in[1].havePred = true;
		in[1].predP = gone ? touch.p : wmr.p;
		in[1].predSigma = 0.01;
		tr.Step(views, in, ns, {Avoid{touch.p, 0.15}});
		const HandFix &fx = tr.Fix(1);
		if (fx.valid && fx.captureNs == ns) {
			if (!gone)
				before += (fx.pose.p - wmr.p).Norm() < 0.02;
			else
				onTouch++;
		}
	}
	printf("test_wmr_optical: a WMR controller predicted onto a Touch controller: tracked %d of 15 before, taken for the "
	       "Touch %d of 25 times\n",
	       before, onTouch);
	assert(before >= 12 && onTouch == 0);
}

//! A search with the last heading as a hint: the same poses found, faster; and nothing with a hint far from the truth.
static void TestHeadingHint()
{
	const std::vector<Led> leds = RingModel();
	const std::vector<Camera> cams = Cameras();
	Params prm;
	Seed(31);
	int tried = 0, found = 0, foundFar = 0;
	double tFree = 0, tHint = 0;
	for (int k = 0; k < 30; k++) {
		Pose truth = RandomPose();
		int seen = 0;
		std::vector<View> views = Render(cams, leds, truth, 0.35, 0.1, 2, &seen);
		if (seen < 7)
			continue;
		tried++;
		const double imuHeading = Rand(-M_PI, M_PI);
		M3 imu = RotY(-imuHeading) * Exp(V3(Gauss(), 0, Gauss()) * 0.004) * truth.R;
		const auto t0 = std::chrono::steady_clock::now();
		Acquire(imu, leds, views, prm);
		const auto t1 = std::chrono::steady_clock::now();
		const double hint = imuHeading + 0.1; // ~6 degrees of drift since the last fix
		Result r = Acquire(imu, leds, views, prm, &hint, 0.2);
		const auto t2 = std::chrono::steady_clock::now();
		tFree += std::chrono::duration<double, std::milli>(t1 - t0).count();
		tHint += std::chrono::duration<double, std::milli>(t2 - t1).count();
		if (r.ok && (r.pose.p - truth.p).Norm() < 0.01)
			found++;
		// a hint 30 degrees off seeds no right candidate. This ring turned 15-40 degrees about its axis still fits 70-90 %
		// of the LEDs within 1 px (2026-12-18: 6 of 30); the search without a hint keeps the pose explaining most, the
		// true one. Hence a hint only while the IMU's heading can't have drifted that far (Tracker::hintMaxTol), and
		// the tracker checks a search's pose against the position filter's.
		const double far = imuHeading + 0.5;
		Result rf = Acquire(imu, leds, views, prm, &far, 0.2);
		if (rf.ok && (rf.pose.p - truth.p).Norm() > 0.01) {
			foundFar++;
			printf("  wrong hint %d: %.0f mm %.1f deg off, %d of %d expected, %.2f px\n", k, (rf.pose.p - truth.p).Norm() * 1e3,
			       AngleBetween(rf.pose.R, truth.R) * 180 / M_PI, rf.inliers, rf.expected, rf.rmsPx);
		}
	}
	printf("test_wmr_optical: search with the heading hint: %d of %d, %.1f ms each (%.1f without), %d wrong with a wrong hint\n",
	       found, tried, tHint / std::max(1, tried), tFree / std::max(1, tried), foundFar);
	assert(tried >= 15 && found >= tried * 9 / 10 && foundFar <= tried / 4 && tHint < tFree / 2);
}

//! Fast swings (up to ~13 m/s^2): tracked from the position filter's prediction (its error a few mm) rather than the
//! last fix's velocity (the search at once on a failed try, Tracker::rescueSearch, off for that comparison); and with
//! that search, from the last velocity too.
static void TestFastWithPrediction()
{
	std::vector<Led> right = RingModel();
	const std::vector<Camera> cams = Cameras();
	int found[3] = {}, frames = 0, wrong = 0;
	for (int mode = 0; mode < 3; mode++) {
		Seed(41);
		Tracker tr;
		tr.rescueSearch = mode == 2;
		HandInput in[2];
		in[1].connected = true, in[1].leds = right;
		for (int f = 0; f < 90; f++) {
			const double t = f / 30.0;
			Pose P;
			P.p = V3(0.18 + 0.15 * sin(2 * M_PI * 1.5 * t), -0.25 + 0.08 * sin(2 * M_PI * 1.2 * t), -0.42);
			P.R = RotY(0.3 + 0.5 * sin(0.9 * t)) * Exp(V3(0.5, 0, 0.2));
			std::vector<View> views = RenderMany(cams, {&right}, {P}, 0.1);
			in[1].imu = RotY(-0.4) * Exp(V3(Gauss(), 0, Gauss()) * 0.004) * P.R;
			in[1].havePred = mode == 1 && f > 0;
			in[1].predP = P.p + V3(Gauss(), Gauss(), Gauss()) * 0.003;
			in[1].predSigma = 0.004;
			const int64_t ns = (int64_t)(t * 1e9) + 1000000000;
			tr.Step(views, in, ns);
			if (mode == 0)
				frames++;
			const HandFix &fx = tr.Fix(1);
			if (fx.valid && fx.captureNs == ns) {
				found[mode]++;
				if ((fx.pose.p - P.p).Norm() > 0.02)
					wrong++;
			}
		}
	}
	printf("test_wmr_optical: fast swings: found in %d of %d frame sets from the last velocity, %d from the prediction; %d "
	       "from the last velocity with the search at once\n",
	       found[0], frames, found[1], found[2]);
	assert(wrong == 0 && found[1] >= frames * 9 / 10 && found[1] > found[0] && found[2] >= frames * 9 / 10);
}

//! A controller at rest (HandInput::noSearch): not searched for, so found only where it rests (2026-12-18, user: a
//! WMR controller asleep on a table is held in place, not looked for)
static void TestRestNoSearch()
{
	std::vector<Led> right = RingModel();
	const std::vector<Camera> cams = Cameras();
	Pose P;
	P.p = V3(0.1, -0.3, -0.45);
	P.R = RotY(0.4) * Exp(V3(0.4, 0, 0.1));
	Seed(61);
	std::vector<View> views = RenderMany(cams, {&right}, {P}, 0.1);
	HandInput in[2];
	in[1].connected = true, in[1].leds = right;
	in[1].imu = RotY(-0.3) * P.R; // heading arbitrary
	in[1].noSearch = true;
	Tracker tr;
	tr.Step(views, in, 1000000000);
	const bool foundUnsearched = tr.Fix(1).valid;
	in[1].noSearch = false;
	tr.Step(views, in, 1033333333);
	const bool foundSearched = tr.Fix(1).valid;
	printf("test_wmr_optical: at rest, %s without a search, %s by one\n", foundUnsearched ? "found" : "not found",
	       foundSearched ? "found" : "not found");
	assert(!foundUnsearched && foundSearched);
}

//! The IMU's tilt 2.6 degrees off the tracking space's up (2026-12-19, recordings: 1.8-1.9 degrees on both
//! controllers): the LEDs teach the correction, and the tracking's prior then matches them
static void TestTiltTaught()
{
	const std::vector<Led> right = RingModel();
	const std::vector<Camera> cams = Cameras();
	const V3 bias(0.035, 0, -0.03);
	double err[2] = {}, explained[2] = {};
	int fixes[2] = {};
	for (int learn = 0; learn < 2; learn++) {
		Tracker tr;
		if (!learn)
			tr.tiltLearnRate = 0;
		HandInput in[2];
		in[1].connected = true, in[1].leds = right;
		Seed(71);
		for (int f = 0; f < 120; f++) {
			const double t = f / 30.0;
			Pose P;
			P.p = V3(0.18 + 0.06 * sin(2.1 * t), -0.25 + 0.08 * sin(1.7 * t), -0.42 + 0.06 * cos(1.3 * t));
			P.R = RotY(0.3 + 0.5 * sin(0.9 * t)) * Exp(V3(0.5 + 0.2 * sin(1.1 * t), 0, 0.2));
			std::vector<View> views = RenderMany(cams, {&right}, {P}, 0.1);
			in[1].imu = RotY(0.7) * Exp(bias + V3(Gauss(), 0, Gauss()) * 0.002) * P.R;
			const int64_t ns = 1000000000 + (int64_t)(t * 1e9);
			tr.Step(views, in, ns);
			const HandFix &fx = tr.Fix(1);
			if (f >= 90 && fx.valid && fx.captureNs == ns) {
				fixes[learn]++;
				explained[learn] += (double)fx.inliers;
			}
		}
		double hd = 0;
		tr.Heading(1, hd);
		// the tilt between the prior the tracking uses and the truth (the last frame set's)
		const double t = 119 / 30.0;
		const M3 truth = RotY(0.3 + 0.5 * sin(0.9 * t)) * Exp(V3(0.5 + 0.2 * sin(1.1 * t), 0, 0.2));
		err[learn] = TiltBetween(RotY(hd) * tr.TiltCorrection(1) * in[1].imu, truth);
	}
	printf("test_wmr_optical: IMU tilted 2.6 degrees: the prior %.2f degrees off without the LEDs' correction, %.2f with; "
	       "%.1f and %.1f LEDs per fix\n",
	       err[0] * 180 / M_PI, err[1] * 180 / M_PI, explained[0] / std::max(1, fixes[0]), explained[1] / std::max(1, fixes[1]));
	assert(err[0] > 0.035 && err[1] < 0.01 && fixes[1] >= fixes[0]);
}

//! A controller turned half a turn about the vertical in 2 s, its LEDs showing as measured (LedVisibility: half of
//! those at 40-60 degrees) and, once it is tracked, a hand hiding half of them; the position filter's prediction sure to
//! 2 cm. The set of LEDs seen changes as it turns, and it must stay tracked (2026-12-19, user: "it holds while it tracks
//! the same LEDs, it drops as soon as it switches"). Counting every LED within 63 degrees as expected: 35 of 70.
static void TestTurningLedSets()
{
	const std::vector<Led> right = RingModel();
	const std::vector<Camera> cams = Cameras();
	Tracker tr;
	HandInput in[2];
	in[1].connected = true, in[1].leds = right;
	Seed(81);
	int found = 0, frames = 0;
	double worst = 0;
	for (int f = 0; f < 85; f++) {
		const double t = f / 30.0;
		Pose P;
		P.p = V3(0.15, -0.25, -0.45);
		P.R = RotY(-1.6 + 3.2 * std::min(1.0, std::max(0.0, (t - 0.5) / 2))) * Exp(V3(0.6, 0, 0));
		const double hidden = t >= 0.5 ? 0.5 : 0;
		std::vector<View> views;
		for (const Camera &c : cams) {
			View v;
			v.centre = c.t, v.worldFromCam = c.R, v.cam = &c, v.f = c.f;
			for (const Led &l : right) {
				V3 x, dir;
				double px, py;
				if (!Facing(P, l, c.t, 0, x, dir) || !c.Project(c.R.T() * (x - c.t), px, py))
					continue;
				const V3 to = c.t - x;
				if (Rand(0, 1) > (1 - hidden) * LedVisibility((P.R * l.normal).Dot(to) / to.Norm()))
					continue;
				Blob b;
				b.x = px + 0.35 * Gauss(), b.y = py + 0.35 * Gauss(), b.area = 4, b.peak = 200;
				v.blobs.push_back(b);
			}
			for (const Blob &b : v.blobs)
				v.rays.push_back(c.R * c.Unproject(b.x, b.y));
			views.push_back(v);
		}
		in[1].imu = RotY(0.4) * Exp(V3(Gauss(), 0, Gauss()) * 0.003) * P.R;
		in[1].havePred = f > 0, in[1].predP = P.p + V3(Gauss(), Gauss(), Gauss()) * 0.003, in[1].predSigma = 0.02;
		const int64_t ns = 1000000000 + (int64_t)(t * 1e9);
		tr.Step(views, in, ns);
		const HandFix &fx = tr.Fix(1);
		if (t >= 0.5) {
			frames++;
			if (fx.valid && fx.captureNs == ns) {
				found++;
				worst = std::max(worst, (fx.pose.p - P.p).Norm());
			}
		}
	}
	printf("test_wmr_optical: turning half a turn, half the LEDs hidden: found in %d of %d frame sets, worst %.1f mm\n",
	       found, frames, worst * 1e3);
	assert(found >= frames * 2 / 3 && worst < 0.02);
}

//! First acquisition with a hand hiding half the LEDs (they show as measured, LedVisibility, then half of those): the
//! search's strict share of every LED facing a camera is rarely met; a pose explaining the LEDs likely to show is
//! taken once the next frame set tracks it (2026-12-19, user: a controller took up to 30 s to appear; the driver's log:
//! the right one in view, 17 blobs a frame set, not found in 900 frame sets)
static void TestAcquireHidden()
{
	const std::vector<Led> right = RingModel();
	const std::vector<Camera> cams = Cameras();
	// over ten draws of which LEDs show: the frame sets until the first fix (60: none), strict share only and lenient
	int total[2] = {}, worstLenient = 0;
	for (int draw = 0; draw < 10; draw++)
	for (int lenient = 0; lenient < 2; lenient++) {
		Tracker tr;
		if (!lenient)
			tr.prm.searchLikelyFrac = 99;
		HandInput in[2];
		in[1].connected = true, in[1].leds = right;
		Seed(91 + draw);
		int firstFix = 60;
		for (int f = 0; f < 60 && firstFix == 60; f++) {
			const double t = f / 30.0;
			Pose P;
			P.p = V3(0.12 + 0.03 * sin(1.3 * t), -0.28, -0.42);
			P.R = RotY(-0.9 + 0.2 * sin(0.7 * t)) * Exp(V3(0.7, 0, 0.1));
			std::vector<View> views;
			for (const Camera &c : cams) {
				View v;
				v.centre = c.t, v.worldFromCam = c.R, v.cam = &c, v.f = c.f;
				for (const Led &l : right) {
					V3 x, dir;
					double px, py;
					if (!Facing(P, l, c.t, 0, x, dir) || !c.Project(c.R.T() * (x - c.t), px, py))
						continue;
					const V3 to = c.t - x;
					if (Rand(0, 1) > 0.5 * LedVisibility((P.R * l.normal).Dot(to) / to.Norm()))
						continue;
					Blob b;
					b.x = px + 0.35 * Gauss(), b.y = py + 0.35 * Gauss(), b.area = 4, b.peak = 200;
					v.blobs.push_back(b);
				}
				for (const Blob &b : v.blobs)
					v.rays.push_back(c.R * c.Unproject(b.x, b.y));
				views.push_back(v);
			}
			in[1].imu = RotY(0.4) * Exp(V3(Gauss(), 0, Gauss()) * 0.003) * P.R;
			const int64_t ns = 1000000000 + (int64_t)(t * 1e9);
			tr.Step(views, in, ns);
			const HandFix &fx = tr.Fix(1);
			if (fx.valid && fx.captureNs == ns) {
				assert((fx.pose.p - P.p).Norm() < 0.02);
				firstFix = f;
			}
		}
		total[lenient] += firstFix;
		if (lenient)
			worstLenient = std::max(worstLenient, firstFix);
	}
	printf("test_wmr_optical: a hand hiding half the LEDs: first found after %.1f frame sets on average, %d at worst (%.1f "
	       "with the strict share only; 60: never)\n",
	       total[1] / 10.0, worstLenient, total[0] / 10.0);
	assert(total[1] <= 100 && 3 * total[1] < total[0]);
}

//! The right controller out of view, the left one in view (its ring the mirror of the right's), tracked for 1 s, then
//! lost for half a second (its IMU wrong) while its LEDs stay in view: the right one's searches must not put it on the
//! left one's LEDs (2026-12-19, recordings: 149 times with the lenient search)
static void TestSearchNotOnOther()
{
	std::vector<Led> right = RingModel(), left = right;
	for (Led &l : left)
		l.pos.x = -l.pos.x, l.normal.x = -l.normal.x;
	const std::vector<Camera> cams = Cameras();
	Tracker tr;
	HandInput in[2];
	in[0].connected = in[1].connected = true;
	in[0].leds = left, in[1].leds = right;
	Seed(101);
	int leftFound = 0, rightFound = 0;
	for (int f = 0; f < 45; f++) {
		const double t = f / 30.0;
		Pose P;
		P.p = V3(-0.1 + 0.05 * sin(1.1 * t), -0.3, -0.4);
		P.R = RotY(0.5 + 0.6 * sin(0.8 * t)) * Exp(V3(0.6, 0, -0.1));
		std::vector<View> views = RenderMany(cams, {&left}, {P}, 0.1);
		in[0].imu = RotY(1.0) * (f < 30 ? M3() : Exp(V3(0.5, 0, 0))) * P.R;
		in[1].imu = RotY(-0.5) * P.R; // held like the left one: the worst case for telling the rings apart
		const int64_t ns = 1000000000 + (int64_t)(t * 1e9);
		tr.Step(views, in, ns);
		leftFound += tr.Fix(0).valid && tr.Fix(0).captureNs == ns;
		rightFound += tr.Fix(1).valid && tr.Fix(1).captureNs == ns;
	}
	printf("test_wmr_optical: the right controller out of view, the left one lost: the right one found %d times (the "
	       "left one %d of 45)\n",
	       rightFound, leftFound);
	assert(rightFound == 0 && leftFound >= 28);
}

//! The prediction 25 cm off and sure of itself (2 cm) for a third of a second, the controller in full view (2026-12-19,
//! worn recording: in the tracked frame sets lost, a search found the controller 26-34 cm from a prediction that
//! claimed 2 cm): searched for at once, not tracked from the prediction until it gives up
static void TestPredictionFarOff()
{
	const std::vector<Led> right = RingModel();
	const std::vector<Camera> cams = Cameras();
	int found[2] = {}, off[2] = {};
	for (int rescue = 0; rescue < 2; rescue++) {
		Tracker tr;
		tr.rescueSearch = rescue;
		HandInput in[2];
		in[1].connected = true, in[1].leds = right;
		Seed(151);
		bool restarted = false; // the driver's position filter starts again from a search's fix (HandFilter, fresh)
		for (int f = 0; f < 40; f++) {
			const double t = f / 30.0;
			Pose P;
			P.p = V3(0.1 + 0.05 * sin(2 * t), -0.3, -0.45);
			P.R = RotY(0.3 + 0.3 * sin(t)) * Exp(V3(0.6, 0, 0.1));
			std::vector<View> views = RenderMany(cams, {&right}, {P}, 0.1);
			in[1].imu = RotY(0.5) * Exp(V3(Gauss(), 0, Gauss()) * 0.003) * P.R;
			const bool wrong = f >= 20 && f < 30 && !restarted;
			in[1].havePred = f > 0;
			in[1].predP = P.p + (wrong ? V3(0.2, 0.15, 0) : V3(Gauss(), Gauss(), Gauss()) * 0.003);
			in[1].predSigma = 0.02;
			const int64_t ns = 1000000000 + (int64_t)(t * 1e9);
			tr.Step(views, in, ns);
			const HandFix &fx = tr.Fix(1);
			const bool now = fx.valid && fx.captureNs == ns;
			if (f >= 20 && f < 30 && now)
				((fx.pose.p - P.p).Norm() < 0.02 ? found : off)[rescue]++;
			restarted = restarted || (f >= 20 && now && fx.searched);
		}
	}
	printf("test_wmr_optical: the prediction 25 cm off and sure of itself for 10 frame sets: found in %d (%d without the "
	       "search at once), wrong %d\n",
	       found[1], found[0], off[1] + off[0]);
	assert(found[1] >= 8 && found[0] <= 2 && off[1] == 0);
}

//! A ring 1.4 m from the head (a lamp's pattern, a controller on a shelf): refused, no arm reaches there
static void TestOutOfReach()
{
	const std::vector<Led> right = RingModel();
	const std::vector<Camera> cams = Cameras();
	int found[2] = {};
	for (int limit = 0; limit < 2; limit++) {
		Tracker tr;
		if (!limit)
			tr.reachM = 99;
		HandInput in[2];
		in[1].connected = true, in[1].leds = right;
		Seed(141);
		for (int f = 0; f < 30; f++) {
			const double t = f / 30.0;
			Pose P;
			P.p = V3(0.25 + 0.03 * sin(t), -0.35, -1.33);
			P.R = RotY(0.3 + 0.2 * sin(t)) * Exp(V3(0.6, 0, 0.1));
			std::vector<View> views = RenderMany(cams, {&right}, {P}, 0.1);
			in[1].imu = RotY(0.5) * P.R;
			const int64_t ns = 1000000000 + (int64_t)(t * 1e9);
			tr.Step(views, in, ns);
			found[limit] += tr.Fix(1).valid && tr.Fix(1).captureNs == ns;
		}
	}
	printf("test_wmr_optical: a ring 1.4 m from the head: found %d times of 30 (%d without the reach limit)\n", found[1],
	       found[0]);
	assert(found[1] == 0 && found[0] >= 15);
}

//! The Monado math the vendored constellation tracker uses (constellation/math/m_api.h), against wmr_optical.h's
static void TestConstellationMath()
{
	Seed(111);
	for (int k = 0; k < 50; k++) {
		Pose A, B;
		A.R = Exp(V3(Gauss(), Gauss(), Gauss())), A.p = V3(Gauss(), Gauss(), Gauss());
		B.R = Exp(V3(Gauss(), Gauss(), Gauss())), B.p = V3(Gauss(), Gauss(), Gauss());
		const struct xrt_pose a = ToXrt(A.R, A.p), b = ToXrt(B.R, B.p);
		struct xrt_pose ab, ai;
		math_pose_transform(&a, &b, &ab);
		math_pose_invert(&a, &ai);
		M3 R;
		V3 p;
		FromXrt(ab, R, p);
		assert(AngleBetween(R, A.R * B.R) < 1e-3 && (p - (A.p + A.R * B.p)).Norm() < 1e-4);
		FromXrt(ai, R, p);
		assert(AngleBetween(R, A.R.T()) < 1e-3 && (p - A.R.T() * (A.p * -1)).Norm() < 1e-4);
		const V3 x(Gauss(), Gauss(), Gauss());
		const struct xrt_vec3 xv = {(float)x.x, (float)x.y, (float)x.z};
		struct xrt_vec3 y;
		math_quat_rotate_vec3(&a.orientation, &xv, &y);
		assert((V3(y.x, y.y, y.z) - A.R * x).Norm() < 1e-4);
		struct xrt_quat d;
		math_quat_unrotate(&a.orientation, &b.orientation, &d); // a * d = b
		const struct xrt_quat ad = m_quat_mul(a.orientation, d);
		FromXrt(xrt_pose{ad, {0, 0, 0}}, R, p);
		assert(AngleBetween(R, B.R) < 1e-3);
	}
	printf("test_wmr_optical: the constellation tracker's math matches\n");
}

//! thaytan's constellation tracker alone (wmr_constellation.h) on a synthetic controller moving 1.3 s: found by its
//! search, then followed (prior, labelled blobs). Each pose from one camera's blobs: up to ~2 cm off with 0.35 px of
//! noise, where wmr_track.h's fit over every camera is within a few mm
static void TestConstellationAlone()
{
	const std::vector<Led> right = RingModel();
	const std::vector<Camera> cams = Cameras();
	ConstellationTracker tr;
	HandInput in[2];
	in[1].connected = true, in[1].leds = right;
	Seed(121);
	std::vector<double> err;
	for (int f = 0; f < 40; f++) {
		const double t = f / 30.0;
		Pose P;
		P.p = V3(0.15 + 0.05 * sin(2 * t), -0.25, -0.45);
		P.R = RotY(0.3 + 0.4 * sin(t)) * Exp(V3(0.5, 0, 0.1));
		std::vector<View> views = RenderMany(cams, {&right}, {P}, 0.1);
		in[1].imu = RotY(0.7) * Exp(V3(Gauss(), 0, Gauss()) * 0.003) * P.R;
		in[1].havePred = f > 0, in[1].predP = P.p + V3(Gauss(), Gauss(), Gauss()) * 0.003, in[1].predSigma = 0.005;
		const int64_t ns = 1000000000 + (int64_t)(t * 1e9);
		tr.Step(views, in, ns);
		const HandFix &fx = tr.Fix(1);
		if (fx.valid && fx.captureNs == ns)
			err.push_back((fx.pose.p - P.p).Norm());
	}
	// one camera's pose: its depth is the noisy part, and the worst of 40 depends on the pixel noise drawn (9 to 39 mm
	// with three draws), so the median is what is held
	std::sort(err.begin(), err.end());
	const double median = err.empty() ? 1 : err[err.size() / 2], worst = err.empty() ? 1 : err.back();
	printf("test_wmr_optical: thaytan's tracker alone: found in %zu of 40 frame sets, median %.1f mm, worst %.1f mm\n",
	       err.size(), median * 1e3, worst * 1e3);
	assert(err.size() >= 34 && median < 0.01 && worst < 0.06);
}

//! The prediction gone 6 cm wrong for a third of a second while the controller stays in view (2026-12-19, the user
//! moving standing: in the frame sets lost the blobs were 35-40 px from the prediction): wmr_track.h's tracker searches
//! only near it and loses the controller; HybridTracker takes it back from its blobs still labelled with its LEDs
static void TestHybridRecovers()
{
	const std::vector<Led> right = RingModel();
	const std::vector<Camera> cams = Cameras();
	int found[2] = {}, off[2] = {};
	for (int hybrid = 0; hybrid < 2; hybrid++) {
		Tracker plain;
		HybridTracker hyb;
		HandInput in[2];
		in[1].connected = true, in[1].leds = right;
		Seed(131);
		for (int f = 0; f < 45; f++) {
			const double t = f / 30.0;
			Pose P;
			P.p = V3(0.12 + 0.04 * sin(1.5 * t), -0.28, -0.45);
			P.R = RotY(0.2 + 0.3 * sin(t)) * Exp(V3(0.6, 0, 0.1));
			std::vector<View> views = RenderMany(cams, {&right}, {P}, 0.1);
			in[1].imu = RotY(0.5) * Exp(V3(Gauss(), 0, Gauss()) * 0.003) * P.R;
			const bool wrong = f >= 25 && f < 35;
			in[1].havePred = f > 0;
			in[1].predP = P.p + (wrong ? V3(0.06, 0.02, 0) : V3(Gauss(), Gauss(), Gauss()) * 0.003);
			in[1].predSigma = 0.008;
			const int64_t ns = 1000000000 + (int64_t)(t * 1e9);
			const HandFix *fx;
			if (hybrid)
				hyb.Step(views, in, ns), fx = &hyb.Fix(1);
			else
				plain.Step(views, in, ns), fx = &plain.Fix(1);
			if (wrong && fx->valid && fx->captureNs == ns)
				((fx->pose.p - P.p).Norm() < 0.02 ? found : off)[hybrid]++;
		}
	}
	printf("test_wmr_optical: the prediction 6 cm off for 10 frame sets: right in %d, 2 cm off or more in %d (%d and %d "
	       "without the labels' check)\n",
	       found[1], off[1], found[0], off[0]);
	assert(found[1] >= 8 && off[1] == 0 && off[0] >= 1);
}

int main()
{
	setvbuf(stdout, NULL, _IONBF, 0);
	TestUnproject();
	TestBlobs();
	TestAcquireAndTrack();
	TestTrackerSequence();
	TestTouchKeptOut();
	TestNotStuckOnTouch();
	TestHeadingHint();
	TestFastWithPrediction();
	TestRestNoSearch();
	TestTiltTaught();
	TestTurningLedSets();
	TestAcquireHidden();
	TestSearchNotOnOther();
	TestOutOfReach();
	TestPredictionFarOff();
	TestConstellationMath();
	TestConstellationAlone();
	TestHybridRecovers();
	puts("test_wmr_optical: ok");
	return 0;
}
