// hand_sim.h: a hand tracking simulator for hand_draw.h (issue #71, docs/hand-tracking.md "The hand simulator"): known
// hand motions, sampled the way the headset's engine samples them, given to the driver's own drawing code at the driver's
// rate, and looked at on a 72 Hz display. Off the headset, no recorded hand. Used by test_hand_draw.cpp.
//
// From the measurements in docs/hand-tracking.md (sections 18-20): the samples' rate, their age, the noise of a still hand,
// the wrist moved by the engine while the fingers move. ASSUMED, nobody measured them: the noise of a hand in motion
// (Engine::moveNoise), the time SteamVR predicts over (Engine::predict), and the motions themselves (typical speeds and lengths,
// minimum-jerk moves with uneven braking).
#pragma once

#include "hand_pace.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace handsim {

using q1hand::Conj;
using q1hand::Mul;
using q1hand::Quat;
using q1hand::Rotate;
using q1hand::Vec;

constexpr double kPi = 3.14159265358979323846;
constexpr double kDriver = 1 / 88.0;   //!< the driver's loop, not woken: a sleep of 1/90 s and its work
constexpr double kWork = kDriver - 1 / 90.0;
constexpr double kDisplay = 1 / 72.0;
constexpr double kVelScale = 0.5;      //!< the driver's scale of the velocities SteamVR predicts with (State::velocities)
constexpr double kLever = 0.12;        //!< the point looked at, off the wrist (section 20's)

inline Vec operator+(const Vec &a, const Vec &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec operator-(const Vec &a, const Vec &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec operator*(const Vec &a, double k) { return {a.x * k, a.y * k, a.z * k}; }
inline double Dot(const Vec &a, const Vec &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double Len(const Vec &a) { return sqrt(Dot(a, a)); }
inline Quat Turn(const Vec &r) //!< the rotation of a rotation vector (rad)
{
	const double a = Len(r), s = a > 1e-12 ? sin(a / 2) / a : 0.5;
	return {cos(a / 2), r.x * s, r.y * s, r.z * s};
}
inline double Degrees(const Quat &a, const Quat &b)
{
	const Quat d = Mul(a, Conj(b));
	return 2 * atan2(sqrt(d.x * d.x + d.y * d.y + d.z * d.z), fabs(d.w)) * 180 / kPi;
}

//! The same numbers on every compiler (the standard library's distributions differ).
struct Rand
{
	uint64_t s;
	explicit Rand(uint64_t seed) : s(seed * 0x9e3779b97f4a7c15ull + 0x1234567) {}
	uint64_t Next()
	{
		uint64_t z = (s += 0x9e3779b97f4a7c15ull);
		z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
		z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
		return z ^ (z >> 31);
	}
	double U(double a = 0, double b = 1) { return a + (b - a) * ((Next() >> 11) * (1.0 / 9007199254740992.0)); }
	double N() { return sqrt(-2 * log(1 - U())) * cos(2 * kPi * U()); }
	Vec N3(double k) { const double a = N(), b = N(), c = N(); return {a * k, b * k, c * k}; }
	Vec Dir() { const Vec v = N3(1); return v * (1 / std::max(1e-9, Len(v))); }
};

// --- the hand's true motion -----------------------------------------------------------------------------------------

enum Motion { STILL, DRIFT, REACH, WAVE, SWING, TURN, PINCH, GRAB, LOST, GESTURE, DRUM, DRUMREACH, MOTIONS };
inline const char *Name(int m)
{
	static const char *const n[] = {"still", "slow drift", "reach", "wave", "swing", "wrist turn", "pinch, wrist still",
	                                "reach and grab", "reach, lost", "gestures", "fast fingers", "fast f., reach"};
	return n[m];
}

struct Pose
{
	Vec p;
	Quat q;
	double curl = 0; //!< the fingers' bend, rad
};

//! A finger's tip in the wrist's frame: 9 cm to the knuckle, then 8 cm bent by `curl`.
inline Vec Tip(double curl) { return {0, -0.08 * sin(curl), -0.09 - 0.08 * cos(curl)}; }

struct Truth
{
	static constexpr double kStep = 0.001;
	std::vector<Pose> at;
	const Pose &At(double t) const
	{
		const long i = lround(t / kStep);
		return at[(size_t)std::max(0l, std::min(i, (long)at.size() - 1))];
	}
	Vec Lever(double t) const { const Pose &h = At(t); return h.p + Rotate(h.q, {0, 0, -kLever}); }
	Vec TipAt(double t) const { const Pose &h = At(t); return h.p + Rotate(h.q, Tip(h.curl)); }
	double Speed(double t) const { return Len(Lever(t + 0.004) - Lever(t - 0.004)) / 0.008; }
};

//! 0..1 over u 0..1, minimum-jerk, its speed's peak moved by `skew` (under 1: braking longer than speeding up)
inline double MinJerk(double u, double skew)
{
	u = pow(std::max(0.0, std::min(1.0, u)), skew);
	return u * u * u * (10 - 15 * u + 6 * u * u);
}

inline Truth Move(int m, double secs, Rand &r)
{
	Truth tr;
	const int n = (int)(secs / Truth::kStep);
	std::vector<Vec> p(n), a(n); // the wrist's position and turn (a rotation vector from the rest pose)
	std::vector<double> c(n);
	const Quat rest = Turn(r.N3(0.5));
	auto moves = [&](double dMin, double dMax, double tMin, double tMax, double turnMin, double turnMax, double pauseMin,
	                 double pauseMax, double skewMin, double skewMax, double back) {
		Vec fp, fa, lastD;
		for (int i = 0; i < n;) {
			const int len = (int)(r.U(tMin, tMax) / Truth::kStep);
			// within reach: the way back once far out, or right back the way it came
			Vec d = r.U() < back && Len(lastD) > 0 ? lastD * (-1 / Len(lastD)) : r.Dir();
			if (Dot(fp, d) > 0 && Len(fp) > 0.3)
				d = d * -1;
			const Vec tp = fp + d * r.U(dMin, dMax);
			lastD = tp - fp;
			Vec ta = r.Dir() * r.U(turnMin, turnMax);
			if (Len(ta - fa) < turnMin)
				ta = fa * -1;
			const double skew = r.U(skewMin, skewMax);
			for (int k = 0; k < len && i < n; k++, i++) {
				const double s = MinJerk((k + 1.0) / len, skew);
				p[i] = fp + (tp - fp) * s;
				a[i] = fa + (ta - fa) * s;
			}
			fp = tp, fa = ta;
			for (int k = (int)(r.U(pauseMin, pauseMax) / Truth::kStep); k > 0 && i < n; k--, i++)
				p[i] = fp, a[i] = fa;
		}
	};
	auto fingers = [&](double hold, double tMin = 0.18, double tMax = 0.4) {
		double from = 0.1;
		for (int i = 0; i < n;) {
			const double to = from < 0.7 ? r.U(1.1, 1.7) : r.U(0, 0.3);
			const int len = (int)(r.U(tMin, tMax) / Truth::kStep);
			for (int k = 0; k < len && i < n; k++, i++)
				c[i] = from + (to - from) * MinJerk((k + 1.0) / len, 1);
			from = to;
			for (int k = (int)(r.U(std::min(0.05, hold), hold) / Truth::kStep); k > 0 && i < n; k--, i++)
				c[i] = from;
		}
	};
	switch (m) {
	case DRIFT: moves(0.05, 0.2, 2, 4, 0.05, 0.3, 0, 0.2, 0.9, 1.1, 0); break;
	case REACH:
	case LOST: moves(0.2, 0.5, 0.45, 0.9, 0.2, 0.8, 0.2, 0.8, 0.75, 1, 0.2); break;
	case GRAB: moves(0.15, 0.4, 0.5, 0.9, 0.2, 0.8, 0.1, 0.5, 0.75, 1, 0.2); fingers(0.5); break;
	case SWING: moves(0.3, 0.6, 0.3, 0.5, 0.5, 1.4, 0, 0.25, 0.85, 1.4, 0.6); break; // hard stops and turn-backs
	case TURN: moves(0, 0.03, 0.3, 0.7, 0.8, 1.8, 0.1, 0.5, 0.8, 1.2, 0.3); break;
	case PINCH: fingers(0.35); break;
	case DRUM: fingers(0.03, 0.09, 0.16); break;
	case DRUMREACH: moves(0.2, 0.5, 0.45, 0.9, 0.2, 0.8, 0.2, 0.8, 0.75, 1, 0.2); fingers(0.03, 0.09, 0.16); break;
	case WAVE: {
		const Vec d = r.Dir(), ax = r.Dir();
		double ph = 0, f = 1.6, amp = 0.11;
		for (int i = 0; i < n; i++) {
			f += (1.6 - f) * 0.0005 + 0.012 * r.N();
			amp += (0.11 - amp) * 0.0005 + 0.001 * r.N();
			f = std::max(0.8, std::min(2.6, f)), amp = std::max(0.05, std::min(0.18, amp));
			ph += 2 * kPi * f * Truth::kStep;
			p[i] = d * (amp * sin(ph)), a[i] = ax * (3.5 * amp * sin(ph - 0.3));
		}
		// no kink of the random walk: 60 ms means, twice
		for (int pass = 0; pass < 2; pass++)
			for (auto *v : {&p, &a}) {
				std::vector<Vec> o(n);
				Vec sum;
				for (int i = 0; i < n; i++) {
					sum = sum + (*v)[i];
					if (i >= 60)
						sum = sum - (*v)[i - 60];
					o[i] = sum * (1.0 / std::min(i + 1, 60));
				}
				*v = o;
			}
		break;
	}
	case GESTURE: // no shape at all: noise under ~3 Hz in every direction.
		for (auto *v : {&p, &a}) {
			const double k = v == &p ? 0.10 : 0.45;
			Vec x[4];
			for (int i = -2000; i < n; i++) {
				const Vec in[1] = {r.N3(k * 9)};
				for (int j = 0; j < 4; j++) // four poles at 2.2 Hz
					x[j] = x[j] + ((j ? x[j - 1] : in[0]) - x[j]) * (2 * kPi * 2.2 * Truth::kStep);
				if (i >= 0)
					(*v)[i] = x[3];
			}
		}
		fingers(0.8);
		break;
	default: break;
	}
	// a hand held out is never quite still: sway and tremor
	double phase[4], freq[4] = {r.U(0.2, 0.4), r.U(0.5, 0.9), r.U(8, 9), r.U(9.5, 11)};
	const double size[4] = {0.8e-3, 0.3e-3, 0.03e-3, 0.03e-3};
	Vec dir[4], tdir[4];
	for (int k = 0; k < 4; k++)
		phase[k] = r.U(0, 2 * kPi), dir[k] = r.Dir(), tdir[k] = r.Dir();
	tr.at.resize(n);
	for (int i = 0; i < n; i++) {
		Vec sway, turn = a[i];
		for (int k = 0; k < 4; k++) {
			const double s = sin(2 * kPi * freq[k] * i * Truth::kStep + phase[k]) * size[k];
			sway = sway + dir[k] * s, turn = turn + tdir[k] * (s * 4);
		}
		tr.at[i] = {p[i] + sway, Mul(Turn(turn), rest), c[i]};
	}
	return tr;
}

// --- the engine: its samples ----------------------------------------------------------------------------------------

struct Engine
{
	double ageBase = 0.036, ageSpread = 0.0085; //!< exposure to result, less the polls: the base, and a tail's scale
	//! a frame set without a result, after one with and after one without: 20-25 samples a second, 33 or 67 ms apart,
	//! seldom more (sections 19-20)
	double drop = 0.34, dropAgain = 0.06;
	//! noise per axis: 0.4-0.8 mm and 0.2-0.3 degrees from one sample to the next (the median), now and then much more
	//! (`tail`, the log's spread): what a still hand drawn between the raw samples shook in section 20 needs it
	double still = 0.0002, stillTurn = 0.0015, tail = 0.85;
	double moveNoise = 0.002;                 //!< more with speed, as a time error (s): 2 mm per axis at 1 m/s (assumed)
	//! fast fingers shake the whole hand (a worn recording, 2026-12-23): back and forth at ~5 Hz, 12 cm off the wrist 4-6 mm
	//! (median) and up to 10 with the fingertips over 1 m/s, 2.6-3.9 at 0.5-1. mm per m/s, in the position and the same
	//! again by the turn. Only in the motions made for it (DRUM, DRUMREACH)
	double shake = 0;
	double fingerNoise = 0.0016;              //!< rad: 0.13 degrees from one to the next
	double predict = 0.035;                   //!< from vrcompositor's read of the poses to the panel (assumed)
	//! a new sample wakes q1handsd, then the driver (q1hands_wake.h, 2026-12-23); false: each looks 90 times a second
	bool wake = true;
	bool lost = false;                        //!< the tracking goes away for 0.1-0.6 s now and then
};
struct Seen
{
	double t, ready; //!< its exposure, when q1handsd has it
	Pose h;
	Vec tips[5]; //!< the fingertips in the wrist's frame (the simulator's five are one)
};

inline std::vector<Seen> Samples(const Truth &tr, const Engine &e, Rand &r)
{
	std::vector<Seen> out;
	const double end = tr.at.size() * Truth::kStep;
	bool dropped = false;
	double lostUntil = -1, nextLost = e.lost ? r.U(2, 4) : 1e9, ready = 0;
	Vec driftP, driftA, shake[2], shakeV[2]; // the shake: two swings, position and turn, driven by noise
	double lastT = 0;
	const double phase = r.U(0, 1 / 90.0);
	for (double t = 0.05 + r.U(0, 0.03); t < end - 0.01; t += 1 / 30.0) {
		if (t > nextLost)
			lostUntil = t + r.U(0.1, 0.6), nextLost = lostUntil + r.U(1.5, 4);
		dropped = r.U() < (dropped ? e.dropAgain : e.drop);
		if (t < lostUntil || dropped)
			continue;
		Seen s;
		s.t = t;
		const Pose &h = tr.At(t);
		const Vec v = (tr.At(t + 0.005).p - tr.At(t - 0.005).p) * 100;
		const double w = Degrees(tr.At(t + 0.005).q, tr.At(t - 0.005).q) * kPi / 180 * 100;
		const double curlRate = fabs(tr.At(t + 0.02).curl - tr.At(t - 0.02).curl) / 0.04;
		// the engine moves the wrist while the fingers move: 2-3 mm and 1.5-2 degrees a sample (section 19)
		const double act = std::min(1.0, curlRate / 3);
		driftP = driftP * 0.94 + r.N3(0.0022 * act), driftA = driftA * 0.94 + r.N3(0.027 * act);
		const double big = exp(e.tail * r.N());
		if (e.shake > 0) {
			const double tip = 0.08 * curlRate, w0 = 2 * kPi * 5;
			for (int k = 0; k < 2; k++) {
				for (double u = lastT; u < t; u += 0.002) {
					shakeV[k] = shakeV[k] + (shake[k] * (-w0 * w0) - shakeV[k] * 14) * 0.002 + r.N3(tip * e.shake * 7.4);
					shake[k] = shake[k] + shakeV[k] * 0.002;
				}
			}
			lastT = t;
		}
		s.h.p = h.p + driftP + shake[0] + r.N3(e.still * big + e.moveNoise * Len(v));
		s.h.q = Mul(Turn(driftA + shake[1] * (1 / kLever) + r.N3(e.stillTurn * big + e.moveNoise * w)), h.q);
		std::fill(s.tips, s.tips + 5, Tip(h.curl + e.fingerNoise * r.N() + e.moveNoise * curlRate * r.N()));
		ready = std::max(ready, t + e.ageBase - e.ageSpread * log(1 - r.U()) * 1.3 + 0.004 * r.U());
		const double woken = ready + 0.0003 * r.U(0.5, 1.5); // the same random numbers either way: the same samples
		s.ready = e.wake ? woken : phase + ceil((ready - phase) * 90) / 90;
		if (!out.empty() && out.back().ready >= s.ready)
			out.back() = s; // only the newest is kept
		else
			out.push_back(s);
	}
	return out;
}

// --- the driver, the display ----------------------------------------------------------------------------------------

struct Frame
{
	double t; //!< on the panels
	bool shown;
	Vec lever, tip, tipIn; //!< the point 12 cm off the wrist, the fingertip, and that in the wrist's frame
	Quat q;
};

struct Run
{
	std::vector<Frame> f;
	double meanDelay = 0; //!< `delay` of the drawing
	std::vector<double> ages, gaps;
	double updates = 0; //!< the driver's, a second
};

//! A sample given to the drawing; one that takes no fingertips (before 2026-12-23) can be measured too.
template <class Draw>
auto Give(Draw &d, const Seen &s, double now, int) -> decltype(d.Add(s.t, now, s.h.p, s.h.q, s.tips))
{
	return d.Add(s.t, now, s.h.p, s.h.q, s.tips);
}
template <class Draw>
Vec &Give(Draw &d, const Seen &s, double now, long)
{
	return d.Add(s.t, now, s.h.p, s.h.q);
}

template <class Draw>
Run Play(double end, const std::vector<Seen> &samples, const Engine &e, Rand &r)
{
	Run out;
	Draw d;
	struct Pub
	{
		double t;
		bool ok;
		Vec p, v, w, tip;
		Quat q;
	} now{}, last{};
	double seenAt = -1, sumDelay = 0;
	size_t next = 0, nDelay = 0;
	double t = r.U(0, kDriver), read = 0.5 + r.U(0, kDisplay);
	const Seen *cur = nullptr;
	q1hand::HandPace pace;
	pace.due = t;
	long updates = 0;
	for (; t < end - 0.05;) {
		for (; read < t; read += kDisplay) { // vrcompositor's read of the newest pose, and SteamVR's prediction of it
			const double show = read + e.predict, h = (show - now.t) * kVelScale;
			const Quat q = Mul(now.q, Turn(now.w * h));
			const Vec p = now.p + now.v * h;
			out.f.push_back({show, now.ok, p + Rotate(q, {0, 0, -kLever}), p + Rotate(q, now.tip), now.tip, q});
		}
		bool fresh = false;
		updates++;
		while (next < samples.size() && samples[next].ready <= t)
			cur = &samples[next++], fresh = true;
		if (cur && t - cur->t < 0.25) { // hands.cpp: not used once 250 ms old
			seenAt = t;
			if (fresh) {
				if (!out.ages.empty())
					out.gaps.push_back(cur->t - last.t);
				last.t = cur->t;
				out.ages.push_back(t - cur->t);
				Give(d, *cur, t, 0) = cur->tips[1];
			}
			typename Draw::Drawn o;
			if (d.At(t, o)) {
				Vec tip;
				o.Each([&](const Vec &v, double w) { tip = tip + v * w; });
				now = {t, true, o.p, o.v, Rotate(Conj(o.q), o.w), tip, o.q};
				sumDelay += t - o.t, nDelay++;
			} else {
				now = {t, false, cur->h.p, {}, {}, cur->tips[1], cur->h.q};
			}
		} else if (t - seenAt > 0.3) {
			d.Reset();
			now.ok = false;
		}
		if (!e.wake) {
			t += kDriver * r.U(0.95, 1.05);
			continue;
		}
		const double done = t + kWork, due = std::max(done, pace.due), at = next < samples.size() ? samples[next].ready : end;
		const bool woken = std::max(at, done) < due;
		t = (woken ? std::max(at, done) : due) + 0.0002 * r.U(0.5, 1.5);
		pace.Ran(t, woken);
	}
	out.updates = updates / end;
	out.meanDelay = nDelay ? sumDelay / nDelay : 0;
	return out;
}

// --- the figures ----------------------------------------------------------------------------------------------------

struct Figures
{
	double lag = 0;       //!< ms: the shift of the true motion that fits the drawn one best, the point 12 cm off the wrist
	double tipLag = 0;    //!< ms: the same for the fingertip in the wrist's frame
	double tipOver = 0;   //!< mm: beyond where a finger stopped, the 90th percentile
	double tipJerk = 0;   //!< m/s rms: `jerk` of the fingertip in the wrist's frame
	double err = 0;       //!< mm rms at the time shown, the point 12 cm off the wrist (moving)
	double turnErr = 0;   //!< degrees rms (moving)
	double over = 0;      //!< mm: beyond where the hand stopped or turned back, the 90th percentile of the stops
	double shake = 0;     //!< mm rms, frame to frame, more than the hand's own, while the hand is still
	double tipShake = 0;  //!< mm rms, frame to frame: the fingertip in the wrist's frame, the fingers still
	double jerk = 0;      //!< m/s rms: the change of velocity from frame to frame, more than the hand's own (moving)
	double jump = 0;      //!< mm: the 99.9th percentile of the change of the step from one frame to the next
	double delay = 0;     //!< ms, of the drawing
	double updates = 0;   //!< the driver's, a second
};

inline double Quantile(std::vector<double> v, double q)
{
	if (v.empty())
		return 0;
	std::sort(v.begin(), v.end());
	return v[std::min(v.size() - 1, (size_t)(q * v.size()))];
}

struct Meter
{
	double errSum = 0, turnSum = 0, shakeSum = 0, jerkSum = 0, delaySum = 0, updateSum = 0;
	long nMove = 0, nStill = 0, nJerk = 0, runs = 0;
	std::vector<double> shift, tipShift; //!< the squared error for each shift, 0-250 ms
	std::vector<double> overs, tipOvers, jumps;
	double tipJerkSum = 0;
	double tipStill = 0;
	long nTip = 0, nTipStill = 0;
	Meter() : shift(126), tipShift(126) {}

	void Add(const Truth &tr, const Run &run)
	{
		delaySum += run.meanDelay, updateSum += run.updates, runs++;
		const std::vector<Frame> &f = run.f;
		const double end = tr.at.size() * Truth::kStep;
		for (size_t i = 2; i < f.size() && f[i].t < end - 0.3; i++) {
			if (!f[i].shown || !f[i - 1].shown || !f[i - 2].shown || f[i].t < 1)
				continue;
			const double t = f[i].t;
			double fast = 0;
			for (double b = 0; b <= 0.2; b += 0.04)
				fast = std::max({fast, tr.Speed(t - b), 0.0});
			const Vec step = (f[i].lever - f[i - 1].lever), step1 = (f[i - 1].lever - f[i - 2].lever);
			jumps.push_back(Len(step - step1) * 1000);
			auto tipAt = [&](double u) { return Tip(tr.At(u).curl); };
			double tipFast = 0;
			for (double b = 0; b <= 0.2; b += 0.04)
				tipFast = std::max(tipFast, Len(tipAt(t - b + 0.004) - tipAt(t - b - 0.004)) / 0.008);
			if (tipFast > 0.05) {
				for (size_t k = 0; k < shift.size(); k++) {
					const Vec d = f[i].tipIn - tipAt(t - k * 0.002);
					tipShift[k] += Dot(d, d);
				}
				const double h = kDisplay;
				const Vec own = tipAt(t - 0.07) - tipAt(t - 0.07 - h) * 2 + tipAt(t - 0.07 - 2 * h);
				const Vec dv = f[i].tipIn - f[i - 1].tipIn * 2 + f[i - 2].tipIn;
				tipJerkSum += (Dot(dv, dv) - Dot(own, own)) / (h * h), nTip++;
			} else {
				const Vec d = f[i].tipIn - f[i - 1].tipIn;
				tipStill += Dot(d, d), nTipStill++;
			}
			if (fast > 0.03) {
				const Vec e = f[i].lever - tr.Lever(t);
				errSum += Dot(e, e), nMove++;
				const double a = Degrees(f[i].q, tr.At(t).q);
				turnSum += a * a;
				for (size_t k = 0; k < shift.size(); k++) {
					const Vec d = f[i].lever - tr.Lever(t - k * 0.002);
					shift[k] += Dot(d, d);
				}
				// the hand's own change of velocity, at the drawing's usual delay, taken off
				const double h = kDisplay;
				const Vec own = tr.Lever(t - 0.07) - tr.Lever(t - 0.07 - h) * 2 + tr.Lever(t - 0.07 - 2 * h);
				const Vec dv = step - step1;
				jerkSum += (Dot(dv, dv) - Dot(own, own)) / (h * h), nJerk++;
			} else {
				const Vec own = tr.Lever(t) - tr.Lever(t - kDisplay);
				shakeSum += Dot(step, step) - Dot(own, own), nStill++;
			}
		}
		Stops(f, end, 0.4, [&](double t) { return tr.Lever(t); }, [](const Frame &x) { return x.lever; }, overs);
		Stops(f, end, 0.2, [&](double t) { return Tip(tr.At(t).curl); }, [](const Frame &x) { return x.tipIn; }, tipOvers);
	}
	//! The stops and the turns back of a point after a move over `fast` m/s: how far beyond them it was drawn
	template <class T, class S>
	void Stops(const std::vector<Frame> &f, double end, double fast, T truth, S shown, std::vector<double> &out)
	{
		auto speed = [&](double t) { return Len(truth(t + 0.004) - truth(t - 0.004)) / 0.008; };
		for (double t = 1; t < end - 0.6; t += 0.004) {
			const double s = speed(t);
			if (s > 0.12 || s > speed(t - 0.004) || s > speed(t + 0.004))
				continue;
			double peak = 0;
			for (double b = 0; b < 0.3; b += 0.02)
				peak = std::max(peak, speed(t - b));
			if (peak < fast || s > 0.2 * peak)
				continue;
			const Vec at = truth(t), was = truth(t - 0.1);
			const Vec dir = (at - was) * (1 / std::max(1e-6, Len(at - was)));
			double own = 0, drawn = 0;
			bool ok = false;
			for (double u = 0; u < 0.25; u += 0.004)
				own = std::max(own, Dot(truth(t + u) - at, dir));
			auto it = std::lower_bound(f.begin(), f.end(), t, [](const Frame &x, double v) { return x.t < v; });
			for (; it != f.end() && it->t < t + 0.25; ++it)
				if (it->shown)
					drawn = std::max(drawn, Dot(shown(*it) - at, dir)), ok = true;
			if (ok)
				out.push_back(std::max(0.0, drawn - own) * 1000);
			t += 0.1;
		}
	}
	static double Best(const std::vector<double> &s)
	{
		const size_t k = std::min_element(s.begin(), s.end()) - s.begin();
		if (k == 0 || k + 1 >= s.size())
			return k * 2.0;
		const double a = s[k - 1], b = s[k], c = s[k + 1];
		return 2 * (k + 0.5 * (a - c) / std::max(1e-12, a - 2 * b + c));
	}
	Figures Get() const
	{
		Figures o;
		o.lag = nMove ? Best(shift) : 0;
		o.tipLag = nTip ? Best(tipShift) : 0;
		o.tipOver = Quantile(tipOvers, 0.9);
		o.tipJerk = nTip ? sqrt(std::max(0.0, tipJerkSum / nTip)) : 0;
		o.err = nMove ? sqrt(errSum / nMove) * 1000 : 0;
		o.turnErr = nMove ? sqrt(turnSum / nMove) : 0;
		o.over = Quantile(overs, 0.9);
		o.tipShake = nTipStill ? sqrt(tipStill / nTipStill) * 1000 : 0;
		o.shake = nStill ? sqrt(std::max(0.0, shakeSum / nStill)) * 1000 : 0;
		o.jerk = nJerk ? sqrt(std::max(0.0, jerkSum / nJerk)) : 0;
		o.jump = Quantile(jumps, 0.999);
		o.delay = delaySum / std::max(1l, runs) * 1000;
		o.updates = updateSum / std::max(1l, runs);
		return o;
	}
};

//! One motion class over `seeds` runs of `secs` seconds. The same seed gives the same motion and samples to any drawing.
template <class Draw>
Figures Measure(int m, Engine e, uint64_t firstSeed, int seeds, double secs, std::vector<double> *ages = nullptr,
                std::vector<double> *gaps = nullptr)
{
	Meter meter;
	e.lost = m == LOST;
	if (m == DRUM || m == DRUMREACH)
		e.shake = 0.0025;
	for (int s = 0; s < seeds; s++) {
		Rand r((firstSeed + s) * 100 + m);
		const Truth tr = Move(m, secs, r);
		const std::vector<Seen> in = Samples(tr, e, r);
		const Run run = Play<Draw>(secs, in, e, r);
		meter.Add(tr, run);
		if (ages)
			ages->insert(ages->end(), run.ages.begin(), run.ages.end());
		if (gaps)
			gaps->insert(gaps->end(), run.gaps.begin(), run.gaps.end());
	}
	return meter.Get();
}

} // namespace handsim
