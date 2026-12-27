// wmr_fusion.h: a WMR controller's pose between the cameras' fixes, from its IMU (docs/wmr-controllers.md, "Our own
// tracker"). The cameras give a pose 30 times a second, ~20-40 ms late; the IMU an orientation and an acceleration ~200
// times a second. A Kalman filter (position, velocity, accelerometer bias, and how far the IMU's orientation is from the
// world's) runs on the IMU's samples and takes each fix at its capture time: it goes back to the sample before the
// capture, applies the fix there and runs the later samples again.
// The position is the IMU's own place in the controller (the LEDs are given around it, q1wmr_shm.h): the tracker of
// 2026-12-18 took the ring's centre for it, 11 cm off, and lost the controller at every turn.
//
// Pure math, no SteamVR: test_wmr_track.cpp.
#pragma once

#include "wmr_optical.h"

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
	const Quat r{a.w + (b.w - a.w) * t, a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
	const double n = sqrt(r.w * r.w + r.x * r.x + r.y * r.y + r.z * r.z);
	return n > 1e-12 ? Quat{r.w / n, r.x / n, r.y / n, r.z / n} : a;
}

inline M3 FromQuat(const Quat &q)
{
	const double a[4] = {q.w, q.x, q.y, q.z};
	return FromQuat(a);
}

inline M3 Scaled(const M3 &a, double s)
{
	M3 r;
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++)
			r.m[i][j] = a.m[i][j] * s;
	return r;
}
inline M3 Sum(const M3 &a, const M3 &b, double sb = 1)
{
	M3 r;
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++)
			r.m[i][j] = a.m[i][j] + b.m[i][j] * sb;
	return r;
}
//! a covariance block as it must be: what rounding makes unsymmetric grows at each update (HandFilter, Sound)
inline M3 Symmetric(const M3 &a) { return Scaled(Sum(a, a.T()), 0.5); }
inline M3 Inverse(const M3 &a)
{
	const V3 c0(a.m[0][0], a.m[1][0], a.m[2][0]), c1(a.m[0][1], a.m[1][1], a.m[2][1]), c2(a.m[0][2], a.m[1][2], a.m[2][2]);
	const V3 r0 = c1.Cross(c2), r1 = c2.Cross(c0), r2 = c0.Cross(c1);
	const double det = c0.Dot(r0);
	M3 r;
	const V3 rows[3] = {r0, r1, r2};
	for (int i = 0; i < 3; i++)
		r.m[i][0] = rows[i].x / det, r.m[i][1] = rows[i].y / det, r.m[i][2] = rows[i].z / det;
	return r;
}

struct ImuSample
{
	int64_t t = 0; //!< CLOCK_MONOTONIC ns
	Quat q;        //!< orientation in the IMU's own gravity-aligned frame (its heading arbitrary)
	V3 acc;        //!< without gravity, m/s^2, in that frame
	V3 gyro;       //!< rad/s, the controller's axes
};

//! what the filter knows at a time
struct Estimate
{
	Pose pose;
	V3 velocity; //!< m/s
	V3 gyro;     //!< rad/s, the controller's axes
	double posSigma = 0;              //!< m, the worst axis' standard deviation
	double tiltSigma = 0, yawSigma = 0; //!< radians
	M3 posCov;
	M3 imu; //!< the IMU's own orientation then
};

class HandFilter
{
public:
	//! The acceleration the filter does not know (the accelerometer's scale, the tilt letting gravity in, its time against
	//! the cameras'), m/s^2 per sqrt(Hz): a floor, and a share of the acceleration and of the turn's
	double accNoise = 0.3, accShare = 0.03;
	double biasNoise = 0.2; //!< how fast the accelerometer's bias wanders, m/s^2 per sqrt(s)
	//! the IMU's orientation: how fast its heading and its tilt stray (radians a second, and per radian turned)
	double yawRate = 0.001, yawTurn = 0.005, tiltRate = 0.002, tiltTurn = 0.003, tiltMax = 0.05;
	double yawMax = 3;
	//! A fix's place is no better than this (the head's pose, the cameras' calibration), m; and than stillFixM while the
	//! controller is held still, less and less so up to stillGyro (rad/s): its errors are then all there is to see
	double fixM = 0.001, stillFixM = 0.001, stillGyro = 0.5;

	void Imu(const ImuSample &s)
	{
		if (n && s.t < At(n - 1).in.t - kAheadNs) // those kept are dated ahead, not this one late: they would keep all others out
			Reset();
		if (n && s.t <= At(n - 1).in.t)
			return;
		Entry e;
		e.in = s;
		if (!n || s.gyro.Norm() > kRestGyro || s.acc.Norm() > kRestAcc)
			lastMotion = s.t;
		e.still = s.t - lastMotion > 300000000;
		if (n) {
			e.s = At(n - 1).s;
			Propagate(e.s, (s.t - At(n - 1).in.t) * 1e-9, s, e.still);
		}
		At(n++) = e;
	}

	//! The filter at time t; false before the first fix or without an IMU sample in the kGapNs before it. Past the last
	//! sample: carried by the last velocity and turn, and for up to 30 ms by the last acceleration.
	bool Predict(int64_t t, Estimate &o) const
	{
		State s;
		if (!StateAt(t, s, o.imu, o.gyro) || !s.started)
			return false;
		o.pose.R = s.C * o.imu, o.pose.p = s.p, o.velocity = s.v, o.posCov = s.pp;
		o.posSigma = sqrt(std::max(s.pp.m[0][0], std::max(s.pp.m[1][1], s.pp.m[2][2])));
		o.tiltSigma = s.tilt, o.yawSigma = s.yaw;
		return true;
	}
	//! the IMU's own orientation at t; false without a sample in the kGapNs before
	bool Orientation(int64_t t, M3 &imu) const
	{
		State s;
		V3 g;
		return StateAt(t, s, imu, g);
	}
	//! The heading last known (world = Ry(heading) * imu) and how sure it is; false before the first fix
	bool Heading(int64_t t, double &heading, double &sigma) const
	{
		State s;
		M3 imu;
		V3 g;
		if (!StateAt(t, s, imu, g) || !s.oriented)
			return false;
		heading = YawBetween(s.C, M3()), sigma = s.yaw;
		return true;
	}

	//! how far (in standard deviations) a fix at time tc is from where the filter has the controller
	double Innovation(int64_t tc, const Result &r) const
	{
		State s;
		M3 imu;
		V3 g;
		if (!StateAt(tc, s, imu, g) || !s.started)
			return 0;
		const V3 d = r.pose.p - s.p;
		return sqrt(std::max(0.0, d.Dot(Inverse(Sum(s.pp, FixCov(r, 0))) * d)));
	}

	//! A fix at a past capture time. fresh: the filter starts again from it (a search's). False when no sample is old
	//! enough to apply it.
	bool Correct(int64_t tc, const Result &r, bool fresh)
	{
		int i = Before(tc);
		if (i < 0)
			return false;
		State s = At(i).s;
		const ImuSample &next = At(i + 1 < n ? i + 1 : i).in;
		Propagate(s, (tc - At(i).in.t) * 1e-9, next);
		M3 imu;
		V3 g;
		State tmp;
		if (!StateAt(tc, tmp, imu, g))
			return false;
		const M3 R = FixCov(r, std::max(0.0, 1 - g.Norm() / stillGyro));
		if (fresh || !s.started) {
			const bool had = s.started;
			const V3 b = s.b;
			s = State();
			// the bias learnt is kept, unless it cannot be one: from it the controller would leave again at once
			s.started = true, s.p = r.pose.p, s.b = had && b.Norm() < kMostBias ? b : V3();
			s.pp = R, s.vv = Scaled(M3(), 1.0), s.bb = Scaled(M3(), 0.09);
		} else {
			const M3 Si = Inverse(Sum(s.pp, R)), Kp = s.pp * Si, Kv = s.pv.T() * Si, Kb = s.pb.T() * Si;
			const V3 d = r.pose.p - s.p;
			s.p = s.p + Kp * d, s.v = s.v + Kv * d, s.b = s.b + Kb * d;
			const M3 pp = s.pp, pv = s.pv, pb = s.pb;
			s.vv = Sum(s.vv, Kv * pv, -1), s.vb = Sum(s.vb, Kv * pb, -1), s.bb = Sum(s.bb, Kb * pb, -1);
			s.pp = Sum(pp, Kp * pp, -1), s.pv = Sum(pv, Kp * pv, -1), s.pb = Sum(pb, Kp * pb, -1);
		}
		s.pp = Symmetric(s.pp), s.vv = Symmetric(s.vv), s.bb = Symmetric(s.bb);
		s.oriented = true;
		s.C = r.pose.R * imu.T(); // the fix was refined from the filter's orientation: it is the filter's, improved
		s.tilt = std::max(0.002, sqrt((r.cov[0][0] + r.cov[2][2]) / 2));
		s.yaw = std::max(0.002, sqrt(r.cov[1][1]));
		lastFix = tc;
		// the later samples again from the corrected state
		int64_t t = tc;
		for (int j = i + 1; j < n; j++) {
			Propagate(s, (At(j).in.t - t) * 1e-9, At(j).in, At(j).still);
			t = At(j).in.t;
			At(j).s = s;
		}
		if (i + 1 >= n) { // the fix is the newest thing known
			At(i).in.t = tc;
			At(i).s = s;
		}
		return true;
	}

	int64_t LastFix() const { return lastFix; }
	//! put down or held still for a while: it is where it was
	bool Resting() const { return n && At(n - 1).in.t - lastMotion > 1000000000; }
	//! no motion for 0.3 s
	bool Still() const { return n && At(n - 1).still; }
	int64_t LastSample() const { return n ? At(n - 1).in.t : 0; }
	void Reset()
	{
		n = 0, lastFix = lastMotion = 0;
	}

private:
	struct State
	{
		bool started = false, oriented = false;
		V3 p, v, b;
		M3 C;                       //!< world = C * imu
		double tilt = 0.05, yaw = 3; //!< its standard deviation, radians
		M3 pp = Scaled(M3(), 0), pv = pp, pb = pp, vv = pp, vb = pp, bb = pp; //!< covariance blocks (pv: p against v)
	};
	struct Entry
	{
		ImuSample in;
		State s; //!< after this sample
		bool still = false; //!< no motion for 0.3 s before it
	};
	static constexpr double kMostBias = 2; //!< m/s^2: the accelerometer's scale and a tilt of 5 degrees make 1
	static constexpr double kRestGyro = 0.12, kRestAcc = 0.5; //!< rad/s, m/s^2: a hand holding it still stays under

	//! held: 1 held still, 0 turning
	M3 FixCov(const Result &r, double held) const
	{
		M3 R;
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				R.m[i][j] = r.cov[3 + i][3 + j];
		for (int i = 0; i < 3; i++)
			R.m[i][i] += pow(fixM + (stillFixM - fixM) * held, 2);
		return R;
	}

	void Propagate(State &s, double dt, const ImuSample &in, bool still = false) const
	{
		if (dt <= 0)
			return;
		const double turn = in.gyro.Norm();
		s.yaw = std::min(yawMax, s.yaw + (yawRate + yawTurn * turn) * dt);
		s.tilt = std::max(s.tilt, std::min(tiltMax, s.tilt + (tiltRate + tiltTurn * turn) * dt));
		if (!s.started)
			return;
		const V3 a = s.C * in.acc - s.b;
		s.p = s.p + s.v * dt + a * (0.5 * dt * dt);
		s.v = s.v + a * dt;
		// P = F P F^T + Q, F = [[1, dt, -dt^2/2], [0, 1, -dt], [0, 0, 1]] on (p, v, b)
		const double h = dt * dt / 2;
		const M3 pp = s.pp, pv = s.pv, pb = s.pb, vv = s.vv, vb = s.vb, bb = s.bb;
		const M3 p1 = Sum(Sum(pp, pv.T(), dt), pb.T(), -h), p2 = Sum(Sum(pv, vv, dt), vb.T(), -h), p3 = Sum(Sum(pb, vb, dt), bb, -h);
		const M3 v2 = Sum(vv, vb.T(), -dt), v3 = Sum(vb, bb, -dt);
		s.pp = Sum(Sum(p1, p2, dt), p3, -h), s.pv = Sum(p2, p3, -dt), s.pb = p3;
		s.vv = Sum(v2, v3, -dt), s.vb = v3;
		const double an = still ? 0.05 : accNoise + accShare * in.acc.Norm(), bn = still ? 0.02 : biasNoise, qa = an * an, qb = bn * bn;
		for (int i = 0; i < 3; i++) {
			s.pp.m[i][i] += qa * dt * dt * dt / 3, s.pv.m[i][i] += qa * dt * dt / 2, s.vv.m[i][i] += qa * dt;
			s.bb.m[i][i] += qb * dt;
		}
		if (still) { // at rest its velocity is zero: else the accelerometer's bias carried a controller put down away
			const M3 Si = Inverse(Sum(s.vv, Scaled(M3(), 0.005 * 0.005 / std::min(1.0, dt * 5)))), Kp = s.pv * Si, Kv = s.vv * Si, Kb = s.vb.T() * Si;
			const V3 d = s.v * -1.0;
			s.p = s.p + Kp * d, s.v = s.v + Kv * d, s.b = s.b + Kb * d;
			const M3 pv = s.pv, vv = s.vv, vb = s.vb;
			s.pp = Sum(s.pp, Kp * pv.T(), -1), s.pb = Sum(s.pb, Kp * vb, -1), s.bb = Sum(s.bb, Kb * vb, -1);
			s.pv = Sum(pv, Kp * vv, -1), s.vb = Sum(vb, Kv * vb, -1), s.vv = Sum(vv, Kv * vv, -1);
		}
		s.pp = Symmetric(s.pp), s.vv = Symmetric(s.vv), s.bb = Symmetric(s.bb);
	}

	//! the newest sample at or before t, -1 if none is kept
	int Before(int64_t t) const
	{
		int i = n - 1;
		while (i >= 0 && i > n - kN && At(i).in.t > t)
			i--;
		return i >= 0 && At(i).in.t <= t ? i : -1;
	}
	bool StateAt(int64_t t, State &s, M3 &imu, V3 &gyro) const
	{
		const int i = Before(t);
		if (i < 0 || t - At(i).in.t > kGapNs)
			return false;
		const ImuSample &a = At(i).in;
		const double dt = (t - a.t) * 1e-9;
		s = At(i).s;
		if (i + 1 < n) {
			const ImuSample &b = At(i + 1).in;
			Propagate(s, dt, b);
			imu = FromQuat(Nlerp(a.q, b.q, (double)(t - a.t) / (double)(b.t - a.t)));
			gyro = b.gyro;
			return true;
		}
		const double da = std::min(dt, 0.03);
		Propagate(s, da, a);
		if (dt > da)
			s.p = s.p + s.v * (dt - da);
		imu = FromQuat(a.q) * Exp(a.gyro * dt);
		gyro = a.gyro;
		return true;
	}

	static constexpr int64_t kAheadNs = 500000000;
	static constexpr int64_t kGapNs = 150000000; //!< at rest the controller sends a sample every 50 ms
	static const int kN = 128; // ~600 ms of samples
	Entry &At(int i) { return h[i % kN]; }
	const Entry &At(int i) const { return h[i % kN]; }
	Entry h[kN];
	int n = 0;
	int64_t lastFix = 0, lastMotion = 0;
};

} // namespace q1opt
