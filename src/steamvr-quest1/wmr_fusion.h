// wmr_fusion.h: a WMR controller's position from its IMU and the cameras (docs/wmr-controllers.md, "Optical tracking").
// The cameras give the position 30 times a second, ~20-40 ms late (a frame set is processed after its capture); the
// IMU gives the acceleration ~115 times a second. A Kalman filter per axis (position, velocity, accelerometer bias)
// runs on the IMU's samples and takes each optical fix at its capture time: it goes back to the IMU sample before
// the capture, applies the fix there and runs the later samples again. So the position between two frame sets, and
// for a short while without any (the hand over the LEDs, a fast swing), is the IMU's, and the cameras' tracking is
// predicted from it rather than from a constant velocity (a swing's acceleration put the LEDs 20 px off at 50 cm).
//
// Pure math, no SteamVR: test_wmr_fusion.cpp checks it on synthetic motion.
#pragma once

#include "wmr_optical.h"

#include <stdint.h>

namespace q1opt {

//! a unit quaternion w, x, y, z
struct Quat
{
	double w = 1, x = 0, y = 0, z = 0;
};

inline Quat Nlerp(const Quat &a, Quat b, double t)
{
	if (a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z < 0)
		b = {-b.w, -b.x, -b.y, -b.z};
	Quat r{a.w + (b.w - a.w) * t, a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
	const double n = sqrt(r.w * r.w + r.x * r.x + r.y * r.y + r.z * r.z);
	return n > 1e-12 ? Quat{r.w / n, r.x / n, r.y / n, r.z / n} : a;
}

inline M3 FromQuat(const Quat &q)
{
	const double a[4] = {q.w, q.x, q.y, q.z};
	return FromQuat(a);
}

class HandFilter
{
public:
	//! Tuning (2026-12-18, test_wmr_fusion.cpp): the acceleration the filter does not know (the IMU's tilt error lets
	//! gravity in: 1 degree is 0.17 m/s^2; its time against the cameras' is a few ms off), m/s^2 per sqrt(s), and how
	//! fast the accelerometer's bias wanders. Lower trusts the IMU more: with 2 mm of optical noise, 2 degrees of tilt
	//! error and the IMU 4 ms late, the prediction at a capture was 3.4 mm off (3D RMS) at 0.1, 4.0 at 0.2, 4.9 at 0.4
	//! and 7.8 at 1.5 (the optical noise then goes into the velocity); 0.2 leaves room for what the test lacks.
	double accNoise = 0.2;
	double biasNoise = 0.2;
	//! a fix further than this many standard deviations from the prediction is not taken, unless the next ones agree
	double gate = 6;
	//! without a fix for this long the velocity is forgotten (the next fix starts the filter again from its position)
	int64_t restartNs = 500000000;

	//! One IMU sample: its time (CLOCK_MONOTONIC), its orientation and its acceleration without gravity, both in the
	//! IMU's own gravity-aligned frame (its heading arbitrary: `heading` turns it into the world's).
	void Imu(int64_t t, const Quat &q, const V3 &linAcc, double heading)
	{
		if (n && t <= h[(n - 1) % kN].t)
			return;
		Entry e;
		e.t = t;
		e.q = q;
		e.acc = RotY(heading) * linAcc;
		if (n) {
			e.s = h[(n - 1) % kN].s;
			Propagate(e.s, (t - h[(n - 1) % kN].t) * 1e-9, e.acc);
		}
		h[n++ % kN] = e;
	}

	//! An optical position at a past capture time, its error (metres, one standard deviation). False when it is not
	//! taken (no IMU sample around that time yet, or too far from the prediction: a wrong pose). fresh: a search's
	//! fix, which starts the filter again from it (the tracking searched because the prediction had gone wrong).
	bool Correct(int64_t tc, const V3 &p, double sigma, bool fresh = false)
	{
		if (!n)
			return false;
		const int64_t oldest = h[(n > kN ? n - kN : 0) % kN].t;
		if (tc < oldest)
			return false;
		// the newest sample at or before the capture
		int i = n - 1;
		while (i > 0 && i > n - kN && h[i % kN].t > tc)
			i--;
		if (h[i % kN].t > tc)
			return false;
		State s = h[i % kN].s;
		const V3 accAfter = i + 1 < n ? h[(i + 1) % kN].acc : h[i % kN].acc;
		Propagate(s, (tc - h[i % kN].t) * 1e-9, accAfter);
		const bool restart = fresh || !s.started || tc - lastFixT > restartNs;
		if (restart) {
			s = Start(p, sigma, s.started ? s.b : V3());
			rejected = 0;
		} else {
			// the innovation against its spread (the same covariance on every axis)
			const double S = s.P[0][0] + sigma * sigma;
			const V3 d = p - s.p;
			if (d.Dot(d) / S > gate * gate && ++rejected < 3)
				return false;
			if (rejected >= 3) { // three fixes in a row disagree with the filter: they are right, it is wrong
				s = Start(p, sigma, s.b);
				rejected = 0;
			} else {
				rejected = 0;
				Update(s, p, sigma);
			}
		}
		lastFixT = tc;
		// the later samples again from the corrected state
		Propagate(s, (i + 1 < n ? h[(i + 1) % kN].t - tc : 0) * 1e-9, accAfter);
		for (int j = i + 1; j < n; j++) {
			if (j > i + 1)
				Propagate(s, (h[j % kN].t - h[(j - 1) % kN].t) * 1e-9, h[j % kN].acc);
			h[j % kN].s = s;
		}
		if (i + 1 >= n) // the fix is the newest thing known: keep it on the newest sample
			h[i % kN].s = s, h[i % kN].t = tc;
		return true;
	}

	//! The position and velocity at time t (within the IMU history, or after it: carried forward by the last velocity
	//! and, for up to 30 ms, the last acceleration); false before the first fix. sigma: the position's standard deviation.
	bool At(int64_t t, V3 &p, V3 &v, double *sigma = nullptr) const
	{
		if (!n || !h[(n - 1) % kN].s.started)
			return false;
		int i = n - 1;
		while (i > 0 && i > n - kN && h[i % kN].t > t)
			i--;
		State s = h[i % kN].s;
		if (!s.started)
			return false;
		if (i + 1 < n) {
			Propagate(s, (t - h[i % kN].t) * 1e-9, h[(i + 1) % kN].acc);
		} else {
			const double dt = (t - h[i % kN].t) * 1e-9;
			const double da = std::min(std::max(dt, 0.0), 0.03);
			Propagate(s, da, h[i % kN].acc);
			if (dt > da)
				Propagate(s, dt - da, V3() + s.b); // no acceleration (the bias taken out is the bias itself)
		}
		p = s.p, v = s.v;
		if (sigma)
			*sigma = sqrt(std::max(0.0, s.P[0][0]));
		return true;
	}

	//! The IMU's orientation at time t, between the two samples around it; false without a sample within 50 ms.
	bool OrientationAt(int64_t t, M3 &r) const
	{
		if (!n)
			return false;
		int i = n - 1;
		while (i > 0 && i > n - kN && h[i % kN].t > t)
			i--;
		const Entry &a = h[i % kN];
		if (i + 1 < n && a.t <= t) {
			const Entry &b = h[(i + 1) % kN];
			r = FromQuat(Nlerp(a.q, b.q, (double)(t - a.t) / (double)std::max<int64_t>(1, b.t - a.t)));
			return true;
		}
		if (llabs(a.t - t) > 50000000)
			return false;
		r = FromQuat(a.q);
		return true;
	}

	int64_t LastFix() const { return lastFixT; }
	int64_t LastSample() const { return n ? h[(n - 1) % kN].t : 0; }
	void Reset() { *this = HandFilter(); }

private:
	struct State
	{
		bool started = false;
		V3 p, v, b;
		double P[3][3] = {}; //!< covariance of (position, velocity, bias), the same on each axis
	};
	struct Entry
	{
		int64_t t = 0;
		Quat q;
		V3 acc; //!< world, without gravity (the bias not taken out)
		State s; //!< after this sample
	};

	State Start(const V3 &p, double sigma, const V3 &bias) const
	{
		State s;
		s.started = true;
		s.p = p, s.b = bias;
		s.P[0][0] = sigma * sigma;
		s.P[1][1] = 1.0;  // (1 m/s)^2: the velocity is unknown
		s.P[2][2] = 0.09; // (0.3 m/s^2)^2
		return s;
	}

	void Propagate(State &s, double dt, const V3 &acc) const
	{
		if (!s.started || dt <= 0)
			return;
		const V3 a = acc - s.b;
		s.p = s.p + s.v * dt + a * (0.5 * dt * dt);
		s.v = s.v + a * dt;
		// P = F P F^T + Q, F = [[1, dt, -dt^2/2], [0, 1, -dt], [0, 0, 1]]
		const double F[3][3] = {{1, dt, -0.5 * dt * dt}, {0, 1, -dt}, {0, 0, 1}};
		double FP[3][3] = {}, N[3][3] = {};
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 3; c++)
				for (int k = 0; k < 3; k++)
					FP[r][c] += F[r][k] * s.P[k][c];
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 3; c++)
				for (int k = 0; k < 3; k++)
					N[r][c] += FP[r][k] * F[c][k];
		const double qa = accNoise * accNoise, qb = biasNoise * biasNoise;
		N[0][0] += qa * dt * dt * dt / 3;
		N[0][1] += qa * dt * dt / 2, N[1][0] += qa * dt * dt / 2;
		N[1][1] += qa * dt;
		N[2][2] += qb * dt;
		memcpy(s.P, N, sizeof(N));
	}

	static void Update(State &s, const V3 &z, double sigma)
	{
		const double S = s.P[0][0] + sigma * sigma;
		const double K[3] = {s.P[0][0] / S, s.P[1][0] / S, s.P[2][0] / S};
		const V3 d = z - s.p;
		s.p = s.p + d * K[0];
		s.v = s.v + d * K[1];
		s.b = s.b + d * K[2];
		double N[3][3];
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 3; c++)
				N[r][c] = s.P[r][c] - K[r] * s.P[0][c];
		memcpy(s.P, N, sizeof(N));
	}

	static const int kN = 64; // ~550 ms of samples
	Entry h[kN];
	int n = 0;
	int64_t lastFixT = 0;
	int rejected = 0;
};

//! A controller at rest: no turn and no acceleration past the hand's tremor for kRestNs. A WMR controller left on a
//! table goes to sleep; Windows then keeps it where it was and stops looking for it (user, 2026-12-18: ours kept
//! searching, and a controller that has not moved is exactly where it was last seen). The tracking then only looks for
//! it there, and the search waits until it moves.
class StillDetector
{
public:
	static constexpr double kGyro = 0.15;   //!< rad/s: a hand holding it still stays under ~0.05
	static constexpr double kAcc = 0.6;     //!< m/s^2 past gravity
	static constexpr int64_t kRestNs = 3000000000ll;
	//! one IMU sample: its time, angular velocity (rad/s) and acceleration less gravity (m/s^2)
	void Sample(int64_t t, const V3 &gyro, const V3 &linAcc)
	{
		if (!have || gyro.Norm() > kGyro || linAcc.Norm() > kAcc)
			lastMotion = t;
		have = true;
		last = t;
	}
	bool Resting() const { return have && last - lastMotion >= kRestNs; }
	//! when it last moved (CLOCK_MONOTONIC ns)
	int64_t LastMotion() const { return lastMotion; }
	void Reset() { *this = StillDetector(); }

private:
	bool have = false;
	int64_t last = 0, lastMotion = 0;
};

} // namespace q1opt
