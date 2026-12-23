// hand_draw.h: from the hand tracker's samples (20-30 a second, 40-100 ms old, at irregular times) to the hand drawn at
// each of the driver's updates (docs/hand-tracking.md, sections 18-20). Standard C++ only, no SteamVR or OpenXR: the
// driver (controllers_xr.cpp, controllers_update.cpp) and the hand simulator (test_hand_draw.cpp) run the same code.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>

#ifndef M_PI /* not in strict C++ (MinGW with -std=c++17): the Windows CI */
#define M_PI 3.14159265358979323846
#endif

namespace q1hand {

struct Quat
{
	double w = 1, x = 0, y = 0, z = 0;
};
struct Vec
{
	double x = 0, y = 0, z = 0;
};
struct Xform
{
	Quat r;
	Vec t;
};

inline Quat Mul(const Quat &a, const Quat &b)
{
	return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
	        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
inline Quat Conj(const Quat &q) { return {q.w, -q.x, -q.y, -q.z}; }
inline Vec Rotate(const Quat &q, const Vec &v)
{
	// v + 2w(u x v) + 2u x (u x v)
	Vec u{q.x, q.y, q.z};
	Vec c{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
	Vec cc{u.y * c.z - u.z * c.y, u.z * c.x - u.x * c.z, u.x * c.y - u.y * c.x};
	return {v.x + 2 * (q.w * c.x + cc.x), v.y + 2 * (q.w * c.y + cc.y), v.z + 2 * (q.w * c.z + cc.z)};
}
inline Quat RotX(double deg)
{
	double h = deg * M_PI / 360.0;
	return {cos(h), sin(h), 0, 0};
}
inline Xform Compose(const Xform &a, const Xform &b)
{
	Vec t = Rotate(a.r, b.t);
	return {Mul(a.r, b.r), {t.x + a.t.x, t.y + a.t.y, t.z + a.t.z}};
}
inline Xform Inverse(const Xform &a)
{
	Quat c = Conj(a.r);
	Vec t = Rotate(c, a.t);
	return {c, {-t.x, -t.y, -t.z}};
}
//! normalized linear interpolation, the shorter way: close to a slerp for the few degrees between two hand samples
inline Quat NLerp(const Quat &a, Quat b, double f)
{
	if (a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z < 0)
		b = {-b.w, -b.x, -b.y, -b.z};
	Quat q{a.w + f * (b.w - a.w), a.x + f * (b.x - a.x), a.y + f * (b.y - a.y), a.z + f * (b.z - a.z)};
	const double n = sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
	return n > 1e-9 ? Quat{q.w / n, q.x / n, q.y / n, q.z / n} : a;
}

//! A weighted sum of rotations close to each other, normalized: the weights may be negative, so q or -q is chosen against
//! the first one added, not against the sum.
struct QuatSum
{
	Quat sum{0, 0, 0, 0}, first;
	bool any = false;
	void Add(const Quat &q, double w)
	{
		if (!any)
			first = q, any = true;
		if (first.w * q.w + first.x * q.x + first.y * q.y + first.z * q.z < 0)
			w = -w;
		sum = {sum.w + w * q.w, sum.x + w * q.x, sum.y + w * q.y, sum.z + w * q.z};
	}
	double Length() const { return sqrt(sum.w * sum.w + sum.x * sum.x + sum.y * sum.y + sum.z * sum.z); }
	Quat Get() const
	{
		const double l = Length();
		return l > 1e-9 ? Quat{sum.w / l, sum.x / l, sum.y / l, sum.z / l} : first;
	}
};

//! One-euro filter of a 3-vector (Casiez et al. 2012): smooth when slow, little lag when fast.
struct OneEuro
{
	bool init = false;
	Vec x, dx;
	static double Alpha(double dt, double cutoff)
	{
		double tau = 1.0 / (2 * M_PI * cutoff);
		return 1.0 / (1.0 + tau / dt);
	}
	Vec Step(const Vec &v, double dt, double minCutoff, double beta)
	{
		if (!init || dt <= 0) {
			init = true;
			x = v;
			dx = {0, 0, 0};
			return x;
		}
		Vec d{(v.x - x.x) / dt, (v.y - x.y) / dt, (v.z - x.z) / dt};
		double ad = Alpha(dt, 1.0);
		dx = {dx.x + ad * (d.x - dx.x), dx.y + ad * (d.y - dx.y), dx.z + ad * (d.z - dx.z)};
		double a = Alpha(dt, minCutoff + beta * sqrt(dx.x * dx.x + dx.y * dx.y + dx.z * dx.z));
		x = {x.x + a * (v.x - x.x), x.y + a * (v.y - x.y), x.z + a * (v.z - x.z)};
		return x;
	}
};

//! The wrist's pose held while the hand is still, let go at once when it moves (2026-12-09). The
//! hand's speed is the larger of its position's and its rotation's (12 cm off the wrist), each from the raw samples
//! (smoothed at 8 Hz: the engine's noise back and forth cancels) or from how far the new sample is from the held pose
//! (in 30 ms). Under 0.08 m/s the pose follows at 0.5 Hz; above, 100 Hz more per m/s.
//!
//! With fast fingers Meta's tracker shakes the whole hand: 4-6 mm 12 cm off the wrist, up to 10, back and forth at about
//! 5 Hz (2026-12-23, a worn recording; its confidence does not say so). That is 0.1-0.3 m/s, taken for a move of the arm. An
//! arm's move goes somewhere, the shake comes back: Moving() takes from the speed what the fingers may have put in it,
//! but not below the speed at which the hand got away from where it was 0.2 s before.
struct HandStill
{
	//! m/s of the wrist's speed that may be shake, per m/s of the fingertips over kCalm; at most kShakeMost
	static constexpr double kShake = 0.6, kCalm = 0.1, kShakeMost = 0.8;
	static constexpr double kFade = 0.25; //!< s: the shake goes on that long after the fingers
	static constexpr double kBack = 0.22; //!< s, one swing of the shake
	static constexpr double kAway = 0.95; //!< how much of the speed away counts
	static constexpr double kSoft = 0.6;  //!< how gently the hand is let go, per m/s of shake
	bool init = false;
	double shake = 0, away = 0; //!< m/s
	struct
	{
		double age;
		Vec p;
		Quat q;
	} past[8];
	int npast = 0;
	Vec p, v, lastP;
	Quat q, lastQ;
	Vec w;
	static Vec TurnRate(const Quat &from, Quat to, double dt) // the world-frame rotation vector / dt
	{
		if (from.w * to.w + from.x * to.x + from.y * to.y + from.z * to.z < 0)
			to = {-to.w, -to.x, -to.y, -to.z};
		const Quat d = Mul(to, Conj(from));
		const double sn = sqrt(d.x * d.x + d.y * d.y + d.z * d.z), ang = 2 * atan2(sn, d.w);
		return sn > 1e-9 ? Vec{d.x / sn * ang / dt, d.y / sn * ang / dt, d.z / sn * ang / dt} : Vec{0, 0, 0};
	}
	static double Len(const Vec &a) { return sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
	//! A speed of the wrist without what the fingers may have put in it
	double Moving(double speed) const { return std::max(speed - shake, std::min(speed, away)); }
	//! `fingers`: the fastest fingertip's speed in the wrist's frame, m/s
	void Step(const Vec &np, const Quat &nq, double dt, double fingers, Vec &op, Quat &oq)
	{
		if (!init || dt <= 0) {
			init = true;
			npast = 1;
			past[0] = {0, np, nq};
			shake = away = 0;
			p = lastP = np, q = lastQ = nq;
			v = w = {0, 0, 0};
			op = p, oq = q;
			return;
		}
		const double ad = OneEuro::Alpha(dt, 8.0), kLever = 0.12, kGap = 0.03;
		const Vec rv{(np.x - lastP.x) / dt, (np.y - lastP.y) / dt, (np.z - lastP.z) / dt};
		const Vec rw = TurnRate(lastQ, nq, dt);
		v = {v.x + ad * (rv.x - v.x), v.y + ad * (rv.y - v.y), v.z + ad * (rv.z - v.z)};
		w = {w.x + ad * (rw.x - w.x), w.y + ad * (rw.y - w.y), w.z + ad * (rw.z - w.z)};
		const Vec off{np.x - p.x, np.y - p.y, np.z - p.z};
		shake = std::max(std::min(kShakeMost, kShake * std::max(0.0, fingers - kCalm)), shake * exp(-dt / kFade));
		Away(np, nq, dt, kLever);
		const double speed = std::max({Len(v), Len(w) * kLever, Len(off) / kGap, Len(TurnRate(q, nq, kGap)) * kLever});
		// let go gently while the fingers shake it: at once, each swing over the limit would be a jump
		const double over = std::max(0.0, Moving(speed) - 0.08), soft = kSoft * shake;
		const double a = OneEuro::Alpha(dt, 0.5 + 100.0 * over * (over > 0 ? over / (over + soft) : 0));
		p = {p.x + a * off.x, p.y + a * off.y, p.z + a * off.z};
		q = NLerp(q, nq, a);
		lastP = np, lastQ = nq;
		op = p, oq = q;
	}

private:
	void Away(const Vec &np, const Quat &nq, double dt, double lever)
	{
		int from = -1; // the sample nearest kBack ago
		for (int k = 0; k < npast; k++) {
			past[k].age += dt;
			if (from < 0 || fabs(past[k].age - kBack) < fabs(past[from].age - kBack))
				from = k;
		}
		const Vec d{np.x - past[from].p.x, np.y - past[from].p.y, np.z - past[from].p.z};
		const double t = std::max(kBack, past[from].age); // just begun: over the whole time all the same
		away = kAway * std::max(Len(d) / t, Len(TurnRate(past[from].q, nq, t)) * lever);
		if (npast == 8)
			std::move(past + 1, past + 8, past), npast--;
		past[npast++] = {0, np, nq};
	}
};

//! The last samples of a hand (world) and the hand drawn from them. D is what the caller keeps with each sample (the
//! fingers).
//!
//! What is drawn is always a weighted sum of the samples, the weights worked out once per update from the times: the same
//! weights go to all the parts of a track (the bones, the joints, the mesh, the held controller's offset: Drawn::Each), so
//! they stay together. Two tracks, the wrist and the fingers, with the same rules, each on its own motion. The rules
//! (2026-12-23, docs/hand-tracking.md "The hand simulator", tuned and measured by test_hand_draw.cpp):
//! - The time drawn is `delay` behind now. The samples come 20-30 a second, 40-100 ms old when first seen, 33 or 67 ms
//!   apart. Slow, the delay is their usual age and a little more, so most updates fall between two samples; fast, it is
//!   shorter than their age, and most updates fall past the newest one.
//! - Between two samples: on the line between them.
//! - Past the newest one: the last segment's motion carried on, damped. Speeding up, it starts from the speed at the
//!   segment's end rather than its mean; slowing down (the two last segments compared), it brakes as they do, down to a
//!   stop and never back: past a stop or a turn-back is what the eye catches.
//! - A new sample corrects the motion; what was drawn runs into the corrected one over kBlend instead of jumping.
//!
//! Before (2026-12-08): the wrist between two samples 15 ms behind the oldest age of the last 8, at most 50 ms past the
//! newest one with the last segment's motion, the fingers never past it. In the simulator the panels then show, on
//! average, the newest sample as it was: 116 ms behind the hand; then 99, and 88 with the samples used as they come
//! (hand_pace.h).
template <class D>
struct HandDraw
{
	static constexpr int kKeep = 8, kTips = 5;
	static constexpr double kSlowDelay = 0.017;  //!< s, added to the samples' usual age, slow
	static constexpr double kFastDelay = -0.018; //!< the same, fast
	static constexpr double kSlow = 0.08, kFast = 0.4; //!< m/s: slow under the first (HandStill's), fast over the second
	static constexpr double kDelayRate = 1.0; //!< s of delay a second, at most
	//! s: a motion is carried on this far at most, whatever the time. The fingers less: a fist closes on something
	static constexpr double kDampWrist = 0.075, kDampFingers = 0.055;
	static constexpr double kGain = 0.7; //!< how much of a measured speeding up is believed
	//! the same for a slowing down: it is measured ~50 ms late and grows. The fingers stop shorter than an arm
	static constexpr double kBrakeWrist = 1.8, kBrakeFingers = 4.0;
	//! s: between the two last samples, usually (33 ms). Further apart (one or two missing), the fingers' mean speed is
	//! older and says less: carried on that much less. Not the wrist: it cost as much lag as it saved overshoot
	static constexpr double kUsual = 0.05;
	//! m/s and rad/s: faster is no hand but the tracker taking something else for it (recorded: 0.6 m and 114 degrees from
	//! one sample to the next, and back). Such a sample waits for the next one to agree with it
	static constexpr double kJump = 8, kJumpTurn = 40;
	static constexpr double kBlend = 0.026; //!< s, the time constant of a correction

	//! One of the two: the wrist (three points 12 cm off it, world), the fingers (their tips, wrist's frame)
	struct Track
	{
		int points;
		double damp, brake;
		double usual; //!< s, the samples' distance up to which their speed is believed whole
		double delay = 0.08;
		double speed = 0;           //!< m/s
		double off[kKeep] = {};     //!< the weights' correction left at offAt
		double offAt = 0, lastNow = 0;
	};
	struct Sample
	{
		double t; //!< s, monotonic
		Vec p;
		Quat q;
		Vec wrist[3], tips[kTips]; //!< the tracks' points
		D d;
	};
	struct Drawn
	{
		double t; //!< the wrist's time drawn: `delay` behind now (it may stand still while the delay grows)
		Vec p, v;
		Quat q;
		Vec w; //!< world, rad/s
		const Sample *s;
		int n;
		double fingers[kKeep];
		//! f(the fingers of a sample, its weight) for each sample drawn from; the weights' sum is 1, some may be negative. The
		//! newest first: QuatSum compares with it, a turning hand's old samples may be half a turn away
		template <class F>
		void Each(F f) const
		{
			for (int k = n - 1; k >= 0; k--)
				if (fingers[k] != 0)
					f(s[k].d, fingers[k]);
		}
	};
	Sample hist[kKeep];
	int n = 0;
	Sample odd; //!< a sample too far from the last one, waiting
	bool haveOdd = false;
	HandStill still;
	Track wrist{3, kDampWrist, kBrakeWrist, 1}, finger{kTips, kDampFingers, kBrakeFingers, kUsual};
	double age = 0.06; //!< the samples' age when first seen, smoothed

	void Reset()
	{
		n = 0;
		haveOdd = false;
		for (Track *k : {&wrist, &finger})
			std::fill(k->off, k->off + kKeep, 0.0);
	}
	//! A new sample, taken at t (later than the last one) and seen now, with the fingers' tips in the wrist's frame;
	//! returns its D, to be filled.
	D &Add(double t, double now, const Vec &p, const Quat &q, const Vec tips[kTips])
	{
		if (n > 0 && haveOdd && Apart(odd.p, odd.q, p, q) < Apart(rawP, rawQ, p, q) && !Jumped(odd.t, odd.p, odd.q, t, p, q)) {
			// two that agree: the hand is there. From them alone, not on a line from the old place
			Reset();
			Push(odd.t, now, odd.p, odd.q, odd.tips) = odd.d;
		} else if (n > 0 && Jumped(rawT, rawP, rawQ, t, p, q)) {
			haveOdd = true;
			odd.t = t, odd.p = p, odd.q = q;
			std::copy(tips, tips + kTips, odd.tips);
			return odd.d;
		}
		haveOdd = false;
		return Push(t, now, p, q, tips);
	}

	//! The hand at `now`; false with fewer than two samples.
	bool At(double now, Drawn &o)
	{
		if (n < 2)
			return false;
		for (Track *k : {&wrist, &finger}) {
			const double dt = std::max(0.0, std::min(0.05, now - k->lastNow));
			const double fast = std::max(0.0, std::min(1.0, (k->speed - kSlow) / (kFast - kSlow)));
			const double want = std::max(0.0, std::min(0.16, age + kSlowDelay + fast * (kFastDelay - kSlowDelay)));
			k->delay += std::max(-kDelayRate * dt, std::min(kDelayRate * dt, want - k->delay));
			k->lastNow = now;
		}
		double w[kKeep], dw[kKeep];
		Weights(wrist, now, w, dw);
		QuatSum q, dq;
		o.p = o.v = Vec{};
		for (int k = n - 1; k >= 0; k--) { // the newest first, as Each
			const Vec &p = hist[k].p;
			o.p = {o.p.x + w[k] * p.x, o.p.y + w[k] * p.y, o.p.z + w[k] * p.z};
			o.v = {o.v.x + dw[k] * p.x, o.v.y + dw[k] * p.y, o.v.z + dw[k] * p.z};
			q.Add(hist[k].q, w[k]);
			dq.Add(hist[k].q, dw[k]);
		}
		o.q = q.Get();
		const Quat e = Mul(dq.sum, Conj(o.q)); // half the turn rate, world
		const double l = 2 / std::max(1e-6, q.Length());
		o.w = {e.x * l, e.y * l, e.z * l};
		if (HandStill::Len(o.w) > 15) // a tracking jump, not a turn
			o.w = Vec{};
		o.t = now - wrist.delay, o.s = hist, o.n = n;
		Weights(finger, now, o.fingers, nullptr);
		return true;
	}

private:
	double rawT = 0; //!< the last sample taken, before HandStill
	Vec rawP;
	Quat rawQ;
	static double Apart(const Vec &p0, const Quat &q0, const Vec &p, const Quat &q) // m, the turn 12 cm off the wrist
	{
		return HandStill::Len({p.x - p0.x, p.y - p0.y, p.z - p0.z}) + 0.12 * HandStill::Len(HandStill::TurnRate(q0, q, 1));
	}
	static bool Jumped(double t0, const Vec &p0, const Quat &q0, double t, const Vec &p, const Quat &q)
	{
		const double dt = std::max(1e-3, t - t0);
		return HandStill::Len({p.x - p0.x, p.y - p0.y, p.z - p0.z}) > kJump * dt ||
		       HandStill::Len(HandStill::TurnRate(q0, q, dt)) > kJumpTurn;
	}
	D &Push(double t, double now, const Vec &p, const Quat &q, const Vec tips[kTips])
	{
		double was[2][kKeep];
		Track *const tr[2] = {&wrist, &finger};
		const bool had = n >= 2;
		for (int k = 0; had && k < 2; k++)
			Weights(*tr[k], now, was[k], nullptr);
		if (n == kKeep) { // the oldest one goes; a weight left on it (none in practice) to the next
			std::move(hist + 1, hist + kKeep, hist);
			n--;
			for (double *w : {was[0], was[1]}) {
				w[1] += w[0];
				std::move(w + 1, w + kKeep, w);
				w[kKeep - 1] = 0;
			}
		}
		const double dt = n > 0 ? t - hist[n - 1].t : 0;
		Sample &s = hist[n++];
		// The wrist held while the hand is still (HandStill), before it is drawn (2026-12-09). Worn, with the hands still,
		// the samples step 0.4-0.8 mm and 0.2-0.3 degrees: drawn between raw samples (~22 a second) the hand shook at
		// ~10 Hz, and SteamVR's prediction with each segment's velocity added 30-40 % to it (user: "the hands still
		// shake"). The user's rule: "on when the hands don't move, off as soon as they move, to keep it responsive".
		// Replayed from the worn recordings: a point 12 cm off the wrist moves 0.25 mm frame to frame with the hands still
		// instead of 0.93; at the start of a move the drawn wrist is at most 2.3 mm (median; p90 3.2) behind the
		// unfiltered one, during moves 1.3 mm rms. (A first one-euro, its speed smoothed at 1 Hz, held the hand 20 mm
		// behind at the start of moves: "the release is too slow, a lot of latency".)
		std::copy(tips, tips + kTips, s.tips);
		finger.speed = 0;
		for (int k = 0; n > 1 && k < kTips; k++) {
			const Vec &a = hist[n - 2].tips[k], &b = s.tips[k];
			finger.speed = std::max(finger.speed, HandStill::Len({b.x - a.x, b.y - a.y, b.z - a.z}) / std::max(1e-3, dt));
		}
		still.Step(p, q, dt, finger.speed, s.p, s.q);
		s.t = rawT = t, rawP = p, rawQ = q;
		for (int k = 0; k < 3; k++) {
			const Vec l = Rotate(s.q, {k == 0 ? 0.12 : 0, k == 1 ? 0.12 : 0, k == 2 ? 0.12 : 0});
			s.wrist[k] = {s.p.x + l.x, s.p.y + l.y, s.p.z + l.z};
		}
		age = n == 1 ? now - t : age + 0.1 * (now - t - age);
		wrist.speed = n == 1 ? 0 : still.Moving(std::max(HandStill::Len(still.v), HandStill::Len(still.w) * 0.12));
		for (int k = 0; k < 2; k++) {
			std::fill(tr[k]->off, tr[k]->off + kKeep, 0.0);
			tr[k]->offAt = now;
			if (!had)
				continue;
			double w[kKeep];
			Weights(*tr[k], now, w, nullptr);
			double *off = tr[k]->off;
			for (int j = 0; j < kKeep; j++)
				off[j] = was[k][j] - w[j];
			// what is left of old corrections, nothing to see, to the sample after: the caller sums the mesh and the
			// skeleton of 4 or 5 samples instead of 8 (2026-12-23: 14 % of the driver's loop)
			for (int j = 0; j < n - 1; j++)
				if (fabs(off[j]) < 0.003)
					off[j + 1] += off[j], off[j] = 0;
		}
		return s.d;
	}

	//! The samples' weights for what the track draws at `now`, and their rates (1/s, without the correction's: SteamVR
	//! would carry that on too)
	void Weights(const Track &tr, double now, double *w, double *dw) const
	{
		const int m = n - 1;
		const double at = now - tr.delay, left = exp(-(now - tr.offAt) / kBlend);
		for (int k = 0; k < kKeep; k++) {
			w[k] = tr.off[k] * left;
			if (dw)
				dw[k] = 0;
		}
		int k = 1;
		while (k < m && hist[k].t < at)
			k++;
		const double span = std::max(1e-3, hist[k].t - hist[k - 1].t);
		double f = std::max(0.0, (at - hist[k - 1].t) / span), rate = f > 0 ? 1 / span : 0;
		if (f > 1) { // past the newest sample
			double go, speed;
			Carry(tr, at - hist[m].t, span, go, speed);
			// hardly moving, it is the noise that would be carried on
			const double trust = std::min(1.0, tr.speed / kSlow) * std::min(1.0, tr.usual / span);
			go *= trust, speed *= trust;
			f = 1 + go / span, rate = speed / span;
		}
		w[k - 1] += 1 - f, w[k] += f;
		if (dw)
			dw[k - 1] = -rate, dw[k] = rate;
	}
	//! `h` past the newest sample: how far the last segment's motion is carried on, in seconds of it, and how fast then
	void Carry(const Track &tr, double h, double span, double &go, double &speed) const
	{
		double v = 1, a = 0; // at the newest sample, in the last segment's mean speed (and per second)
		if (n >= 3) {
			const Sample &x = hist[n - 3], &y = hist[n - 2], &z = hist[n - 1];
			const Vec *px = tr.points == 3 ? x.wrist : x.tips, *py = tr.points == 3 ? y.wrist : y.tips,
			          *pz = tr.points == 3 ? z.wrist : z.tips;
			const double before = std::max(1e-3, y.t - x.t);
			double same = 0, sq = 0; // the segment before along the last one
			for (int k = 0; k < tr.points; k++) {
				const Vec b{(pz[k].x - py[k].x) / span, (pz[k].y - py[k].y) / span, (pz[k].z - py[k].z) / span};
				sq += b.x * b.x + b.y * b.y + b.z * b.z;
				same += (b.x * (py[k].x - px[k].x) + b.y * (py[k].y - px[k].y) + b.z * (py[k].z - px[k].z)) / before;
			}
			const double change = sq > 1e-8 ? 1 - same / sq : 0; // over the time between the two middles
			if (change > 0) {
				v = 1 + std::min(0.5, kGain * change * span / (span + before));
			} else {
				a = tr.brake * change / (0.5 * (span + before));
				v = std::max(0.0, 1 + 0.5 * a * span);
			}
		}
		const double stop = a < 0 ? v / -a : 1e9, u = tr.damp * (1 - exp(-std::min(h, stop) / tr.damp));
		go = v * u + 0.5 * a * u * u;
		speed = h < stop ? std::max(0.0, v + a * u) * exp(-h / tr.damp) : 0;
	}
};

} // namespace q1hand
