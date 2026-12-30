// hand_scroll.h: the thumb and the middle finger pinched, moved up or down, scroll the menus (issue #220, docs/hand-tracking.md "2026-12-30 Scrolling
// with the hands"). The gesture is UmeFrame's (https://github.com/Minty245/UmeFrame, MIT, src/output/pinch_scroll_motion.h): let go while moving and the
// page goes on by itself, any pinch stops it, the laser stays where it was meanwhile. The code is our own; the scale (kFullRadS) and the glide's length
// are theirs, tuned worn on a Steam Frame. Standard C++ only: test_hand_scroll.cpp runs it with made-up hands.
//
// What it gives is a deflection of the free hand's own thumbstick (hand_device.h), with the dashboard open only, which SteamVR scrolls by as for a
// controller: Steam's page, SteamVR's settings, Desktop mode's windows and Encore alike. SteamVR makes `deflection * kStickUnits * time` of it
// (vrclient's "scroll" mode, "smooth"), so the hand's way becomes the page's by giving a rate, and what is left to give is kept (`left`).
#pragma once

#include "hand_draw.h"

#include <algorithm>
#include <cmath>

namespace q1hand
{

//! The pinch, metres between the tips' joints (touching tips read 15 to 20 mm). Closed as the index finger's; open later than its 28 mm: the tracker
//! sees the middle finger worse, and a drag cut in two is worse than one that ends a moment late.
constexpr double kMiddleClosedM = 0.022, kMiddleOpenM = 0.030;
//! The index finger pinches: the click. A middle pinch begins with the index finger away from the thumb, further than the middle one by that much
constexpr double kIndexAwayM = 0.028, kNearerM = 0.006;
constexpr double kAfterIndexS = 0.15; //!< none right after a click either: the fingers open together
constexpr double kTwoSamplesS = 0.015; //!< a pinch begins, and ends, with two hand samples in a row (20 to 30 a second): one alone may be noise

//! The hand's way is the ray's angle up or down. A still hand's samples step 0.2 to 0.3 degrees (docs/hand-tracking.md, "Still hands"), and fingers
//! that move take it 2 to 3 mm along (0.3 degrees): nothing scrolls before kStartRad, and from then on what stays within kSlackRad is no move.
constexpr double kDeg = M_PI / 180, kStartRad = 1.5 * kDeg, kSlackRad = 0.5 * kDeg;

constexpr double kStickUnits = 20;  //!< what SteamVR scrolls in a second at full deflection (smooth_scroll_joystick_max_scroll_velocity)
constexpr double kFullRadS = 0.45;  //!< the hand's speed that is full deflection (UmeFrame's full_speed)
constexpr double kUnitsPerRad = kStickUnits / kFullRadS;
//! Steam's browser cuts each frame's scroll to whole pixels, and in its library full deflection is 2 to 3 of them: 0.2 scrolled nothing, 0.4 did (issue
//! #220). Discrete scrolling (Desktop's windows, Encore) has a dead zone of 0.1. So never less than this: a slow hand scrolls by turns.
constexpr double kLeast = 0.4;
//! A fast hand goes past full deflection (controllers.cpp, "/input/joystick/y"). Where SteamVR stops at 1 the page only follows less far.
constexpr double kMost = 3;
constexpr double kSmoothS = 0.05; //!< from one hand sample to the next
constexpr double kBehindS = 0.1;  //!< of kMost, at most: more is forgotten, a page does not run on after a hand that stopped

constexpr double kGlideFromRadS = 0.2, kGlideEndRadS = 0.15, kGlideS = 0.25; //!< let go faster than that: it slows down to a third every kGlideS
constexpr double kSpeedS = 0.1;  //!< the speed at the release: over the last samples
constexpr double kNoSampleS = 0.12; //!< without one for that long, the hand is somewhere else when it comes back

class HandScroll
{
public:
	struct Sample
	{
		double middle, index; //!< thumb tip to that finger's, metres
		double others;        //!< ... to the nearer of the ring and the little finger's
		double up;            //!< the ray's elevation, radians
	};
	//! A pinch that ended, for the log
	struct Drag
	{
		const char *why = nullptr;
		double lasted = 0, closest = 1, indexNearest = 1, degrees = 0, most = 0;
	};

	//! Each update of the driver: the stick's deflection, up positive. `sample` is null without a new one; `may`: the dashboard is open and the hand is
	//! the device; `mayStart`: and its palm is not towards the user (that pinch is the floating button's); `indexDown`: the index finger pinches.
	double Step(double now, const Sample *sample, bool may, bool mayStart, bool indexDown)
	{
		const double dt = std::min(0.05, std::max(0.0, now - lastAt));
		lastAt = now;
		if (!may) {
			Stop("the dashboard closed, or the hand was lost");
			blocked = true; // (a pinch that goes on is no new one)
			return 0;
		}
		if (indexDown)
			indexAt = now;
		if (sample)
			Take(now, *sample, mayStart);
		else if (now - sampleAt > kNoSampleS)
			left = state == GLIDE ? left : 0;
		if (state == GLIDE) {
			speed *= exp(-dt / kGlideS);
			left -= speed * dt * kUnitsPerRad;
			if (fabs(speed) < kGlideEndRadS)
				Stop("let go, and glided");
		}
		return Give(dt);
	}

	//! The index finger has just pinched: whether that press is no click. One that comes while the page moves only stops it, or does nothing while
	//! the middle finger holds it; before anything has scrolled the click wins, and the middle pinch is over.
	bool TakesIndexPinch(bool system)
	{
		if (state == GLIDE) {
			Stop("stopped by a pinch");
			return !system;
		}
		if (state == PINCHED) {
			Stop("the index finger pinched");
			blocked = true;
		}
		return state == SCROLL;
	}
	//! A pinch of the other hand
	void StopGlide()
	{
		if (state == GLIDE)
			Stop("stopped by the other hand");
	}
	void Reset()
	{
		Stop("the hand was lost");
		blocked = true;
	}
	//! The page moves: the laser stays on it
	bool Moving() const { return state == SCROLL || state == GLIDE; }
	//! A middle pinch that ended since the last call
	bool Ended(Drag *d)
	{
		if (!ended.why)
			return false;
		*d = ended;
		ended = Drag();
		return true;
	}

private:
	enum State { IDLE, PINCHED, SCROLL, GLIDE };

	void Take(double now, const Sample &s, bool mayStart)
	{
		const bool gap = now - sampleAt > kNoSampleS;
		sampleAt = now;
		const bool closed = s.middle < (state == IDLE ? kMiddleClosedM : kMiddleOpenM);
		if (s.middle >= kMiddleOpenM)
			blocked = false;
		const bool otherWas = otherDown;
		otherDown = s.others < (otherDown ? 0.028 : 0.022);
		if (state != IDLE) {
			drag.closest = std::min(drag.closest, s.middle);
			drag.indexNearest = std::min(drag.indexNearest, s.index);
		}
		switch (state) {
		case IDLE:
			if (closed && now - indexAt < kAfterIndexS)
				blocked = true;
			if (!closed || blocked || !mayStart || s.index < kIndexAwayM || s.index < s.middle + kNearerM) {
				since = 0;
			} else if (!since || gap) {
				since = now;
			} else if (now - since >= kTwoSamplesS) {
				state = PINCHED;
				drag = Drag();
				drag.closest = s.middle;
				drag.indexNearest = s.index;
				startedAt = since;
				since = 0;
				Rebase(now, s.up);
			}
			return;
		case GLIDE:
			if (closed && now - glideAt < kSpeedS) { // one sample took the pinch for open: it goes on
				state = SCROLL;
				Rebase(now, s.up);
				return;
			}
			if (s.middle < kMiddleClosedM)
				Stop("stopped by a pinch"); // (which may hold it again)
			else if (otherDown && !otherWas)
				Stop("stopped by a pinch");
			return;
		case PINCHED:
		case SCROLL:
			break;
		}
		if (!closed) {
			if (state == SCROLL && !since && Speed(now) && fabs(speed) > kGlideFromRadS) {
				state = GLIDE;
				glideAt = now;
			} else if (!since) {
				since = now;
			} else if (now - since >= kTwoSamplesS) {
				Stop(state == SCROLL ? "let go" : "let go without a move");
			}
			return;
		}
		since = 0;
		if (gap) {
			Rebase(now, s.up);
			return;
		}
		at[n % kKept] = now;
		up[n++ % kKept] = s.up;
		const double e = s.up - from;
		if (state == PINCHED) {
			if (fabs(e) >= kStartRad) {
				state = SCROLL;
				from = s.up - std::copysign(kSlackRad, e);
			} else if (n <= 5) { // where it was pinched: the first samples' middle, one alone may be a tremble's far end
				from += e / n;
			}
			return;
		}
		if (fabs(e) <= kSlackRad)
			return;
		const double moved = e - std::copysign(kSlackRad, e);
		from += moved;
		drag.degrees += fabs(moved) / kDeg;
		left -= moved * kUnitsPerRad; // the page goes with the hand: up is further down in it
	}
	void Rebase(double now, double u)
	{
		from = u;
		n = 0;
		at[n % kKept] = now;
		up[n++ % kKept] = u;
	}
	//! the hand's speed over its last pinched samples
	bool Speed(double now)
	{
		speed = 0;
		if (n < 2)
			return false;
		const int last = n - 1;
		int k = last;
		while (k > 0 && last - k < kKept - 1 && at[last % kKept] - at[(k - 1) % kKept] <= kSpeedS)
			k--;
		const double t = at[last % kKept] - at[k % kKept];
		if (t < kTwoSamplesS || now - at[last % kKept] > kNoSampleS)
			return false;
		speed = (up[last % kKept] - up[k % kKept]) / t;
		return true;
	}
	double Give(double dt)
	{
		if (!Moving() || dt <= 0)
			return 0;
		const double most = kMost * kStickUnits, least = kLeast * kStickUnits;
		left = std::max(-most * kBehindS, std::min(most * kBehindS, left));
		const double rate = std::max(least, std::min(most, fabs(left) / kSmoothS));
		// by turns of two pictures at least, so that each one has some of it
		if (fabs(left) < rate * (giving ? dt : 0.028)) {
			giving = false;
			return 0;
		}
		giving = true;
		const double v = std::copysign(rate, left);
		left -= v * dt;
		drag.most = std::max(drag.most, rate / kStickUnits);
		return v / kStickUnits;
	}
	void Stop(const char *why)
	{
		if (state != IDLE) {
			ended = drag;
			ended.why = why;
			ended.lasted = lastAt - startedAt;
		}
		state = IDLE;
		since = left = speed = 0;
		giving = false;
	}

	static constexpr int kKept = 8;
	State state = IDLE;
	bool blocked = false;   //!< this middle pinch is none until the finger opens
	bool otherDown = false; //!< the ring or the little finger pinches
	bool giving = false;
	double lastAt = 0, sampleAt = -10, indexAt = -10, startedAt = 0, glideAt = 0;
	double since = 0; //!< the first sample that said otherwise (closed, or open)
	double from = 0;  //!< the elevation up to which the hand's way is counted
	double left = 0;  //!< units still to be scrolled
	double speed = 0; //!< rad/s, the glide's
	double at[kKept] = {}, up[kKept] = {};
	int n = 0;
	Drag drag, ended;
};

//! The laser stays where it was while the page moves: the hand's own way would take it off the page, and SteamVR scrolls what is under it. Then it goes
//! back to the hand in kBackS.
class HeldRay
{
public:
	//! `p` and `d` (origin and direction, unit) go in as the hand's and come out as shown; whether they differ
	bool Step(double now, bool hold, Vec &p, Vec &d)
	{
		if (hold) {
			if (!held && !back)
				sp = p, sd = d;
			held = true;
			back = false;
			hp = sp, hd = sd;
		} else if (held) {
			held = false;
			back = true;
			since = now;
		}
		if (back) {
			const double k = (now - since) / kBackS;
			if (k >= 1) {
				back = false;
				return false;
			}
			const double s = k * k * (3 - 2 * k);
			auto mix = [s](const Vec &a, const Vec &b) { return Vec{a.x + s * (b.x - a.x), a.y + s * (b.y - a.y), a.z + s * (b.z - a.z)}; };
			sp = mix(hp, p);
			const Vec m = mix(hd, d);
			const double l = sqrt(m.x * m.x + m.y * m.y + m.z * m.z);
			sd = l > 1e-6 ? Vec{m.x / l, m.y / l, m.z / l} : d;
		}
		if (!held && !back)
			return false;
		p = sp, d = sd;
		return true;
	}
	bool Away() const { return held || back; }
	void Reset() { held = back = false; }

private:
	static constexpr double kBackS = 0.12;
	bool held = false, back = false;
	double since = 0;
	Vec sp, sd, hp, hd; //!< shown last, and held
};

} // namespace q1hand
