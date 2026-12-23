// hand_draw.h: from the hand tracker's samples (20-30 a second, 40-100 ms old, at irregular times) to the hand drawn at
// each of the driver's updates (docs/hand-tracking.md, sections 18-20). Standard C++ only, no SteamVR or OpenXR: the
// driver (controllers_xr.cpp, controllers_update.cpp) and the hand simulator (test_hand_draw.cpp) run the same code.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>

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
inline Vec Lerp(const Vec &a, const Vec &b, double f) { return {a.x + f * (b.x - a.x), a.y + f * (b.y - a.y), a.z + f * (b.z - a.z)}; }
//! normalized linear interpolation, the shorter way: close to a slerp for the few degrees between two hand samples
inline Quat NLerp(const Quat &a, Quat b, double f)
{
	if (a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z < 0)
		b = {-b.w, -b.x, -b.y, -b.z};
	Quat q{a.w + f * (b.w - a.w), a.x + f * (b.x - a.x), a.y + f * (b.y - a.y), a.z + f * (b.z - a.z)};
	const double n = sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
	return n > 1e-9 ? Quat{q.w / n, q.x / n, q.y / n, q.z / n} : a;
}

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
struct HandStill
{
	bool init = false;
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
	void Step(const Vec &np, const Quat &nq, double dt, Vec &op, Quat &oq)
	{
		if (!init || dt <= 0) {
			init = true;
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
		const double speed = std::max({Len(v), Len(w) * kLever, Len(off) / kGap, Len(TurnRate(q, nq, kGap)) * kLever});
		const double a = OneEuro::Alpha(dt, 0.5 + 100.0 * std::max(0.0, speed - 0.08));
		p = {p.x + a * off.x, p.y + a * off.y, p.z + a * off.z};
		q = NLerp(q, nq, a);
		lastP = np, lastQ = nq;
		op = p, oq = q;
	}
};

//! The last samples of a hand (world) and the hand drawn from them. D is what the caller keeps with each sample (the
//! fingers), drawn between the same two samples as the wrist.
template <class D>
struct HandDraw
{
	struct Sample
	{
		double t, seen; //!< the sample's time, when the driver first saw it (s, monotonic)
		Vec p;
		Quat q;
		D d;
	};
	struct Drawn
	{
		double t; //!< the time drawn: `delay` behind now
		Vec p, v;
		Quat q;
		Vec w;              //!< world, rad/s
		const D *a, *b;     //!< the fingers: from a to b by g (0..1)
		double g;
		//! f(the fingers of a sample, its weight) for each sample drawn from; the weights' sum is 1
		template <class F>
		void Each(F f) const
		{
			f(*a, 1 - g);
			f(*b, g);
		}
	};
	Sample hist[8];
	int n = 0;
	HandStill still;
	double delay = 0.08, age = 0;

	void Reset() { n = 0; }
	//! A new sample, taken at t (later than the last one) and seen now; returns its D, to be filled.
	D &Add(double t, double now, const Vec &p, const Quat &q)
	{
		if (n == 8) {
			std::move(hist + 1, hist + 8, hist);
			n = 7;
		}
		// The wrist held while the hand is still (HandStill), before it is drawn between two samples
		// (2026-12-09). Worn, with the hands still, the samples step 0.4-0.8 mm and 0.2-0.3 degrees: drawn
		// between raw samples (~22 a second) the hand shook at ~10 Hz, and SteamVR's prediction with each
		// segment's velocity added 30-40 % to it (user: "the hands still shake"). The user's rule: "on when
		// the hands don't move, off as soon as they move, to keep it responsive". Replayed from the worn
		// recordings: a point 12 cm off the wrist moves 0.25 mm frame to frame with the hands still instead
		// of 0.93; at the start of a move the drawn wrist is at most 2.3 mm (median; p90 3.2) behind the
		// unfiltered one, during moves 1.3 mm rms. (A first one-euro, its speed smoothed at 1 Hz, held the
		// hand 20 mm behind at the start of moves: "the release is too slow, a lot of latency".)
		const double dt = n > 0 ? t - hist[n - 1].t : 0;
		Sample &s = hist[n++];
		still.Step(p, q, dt, s.p, s.q);
		s.t = t, s.seen = now;
		return s.d;
	}

	//! Drawn between two samples (2026-12-08). The samples come 20-30 a second, 60-90 ms old when first seen with
	//! the v72 engine (40-55 with the Quest 1's), at irregular times (33 or 67 ms apart): carried to the display
	//! time with velocities from them, the hand jumped at each sample ("not fluid, it has to be 72 fps", user).
	//! Replayed from a worn recording (44 s, slow and fast moves): drawn interpolated 110 ms behind, the error
	//! against the samples' own smoothed path was the same as carried forward (106 vs 103 mm rms, fast moves) and
	//! the frame-to-frame change of velocity 4 times smaller (1.0 vs 3.9 m/s rms). The delay follows the samples'
	//! age when first seen (the largest of the last 8, +15 ms, 30-140 ms), changing slowly; past the newest sample
	//! the last segment's motion carries it at most 50 ms.
	//! False with fewer than two samples.
	bool At(double now, Drawn &o)
	{
		if (n < 2)
			return false;
		age = 0;
		for (int k = 0; k < n; k++)
			age = std::max(age, hist[k].seen - hist[k].t);
		const double want = std::min(0.14, std::max(0.03, age + 0.015));
		delay += std::max(-0.0005, std::min(0.002, want - delay));
		const double tr = now - delay;
		int k = 1;
		while (k < n - 1 && hist[k].t < tr)
			k++;
		const Sample &a = hist[k - 1], &b = hist[k];
		const double span = std::max(1e-3, b.t - a.t);
		double f = (tr - a.t) / span;
		f = std::max(0.0, std::min(f, 1.0 + 0.05 / span));
		o.t = tr;
		o.p = {a.p.x + f * (b.p.x - a.p.x), a.p.y + f * (b.p.y - a.p.y), a.p.z + f * (b.p.z - a.p.z)};
		o.v = {(b.p.x - a.p.x) / span, (b.p.y - a.p.y) / span, (b.p.z - a.p.z) / span};
		Quat bq = b.q;
		if (a.q.w * bq.w + a.q.x * bq.x + a.q.y * bq.y + a.q.z * bq.z < 0)
			bq = {-bq.w, -bq.x, -bq.y, -bq.z};
		const Quat dr = Mul(bq, Conj(a.q)); // the world-frame turn from a to b
		const double sn = sqrt(dr.x * dr.x + dr.y * dr.y + dr.z * dr.z), ang = 2 * atan2(sn, dr.w);
		const Vec ax = sn > 1e-9 ? Vec{dr.x / sn, dr.y / sn, dr.z / sn} : Vec{1, 0, 0};
		const double hf2 = 0.5 * ang * f;
		o.q = Mul(Quat{cos(hf2), ax.x * sin(hf2), ax.y * sin(hf2), ax.z * sin(hf2)}, a.q);
		o.w = ang / span < 15 ? Vec{ax.x * ang / span, ax.y * ang / span, ax.z * ang / span} : Vec{};
		o.a = &a.d, o.b = &b.d, o.g = std::min(f, 1.0);
		return true;
	}
};

} // namespace q1hand
