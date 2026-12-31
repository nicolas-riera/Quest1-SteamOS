// hand_scroll.h with made-up hands: the ray's elevation and the fingers' distances at 22 to 30 samples a second with the tracker's noise, the driver's
// updates, and SteamVR's side (vrclient's scroll modes and Steam's whole pixels, docs/hand-tracking.md "2026-12-30 Scrolling with the hands").
#include "hand_scroll.h"

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <random>
#include <vector>

#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			exit(1); \
		} \
	} while (0)

using namespace q1hand;

struct Hand
{
	double up = 0;                       //!< degrees
	double middle = 0.045, index = 0.06; //!< metres
	double others = 0.07;
	bool seen = true;
};

struct Run
{
	HandScroll scroll;
	double units = 0;    //!< what SteamVR's smooth scrolling has given, up positive
	int notches = 0;     //!< ... its discrete one
	int storePx = 0, libraryPx = 0;
	double units1 = 0;   //!< ... had it stopped at a deflection of 1
	double most = 0, movedUntil = 0;
	int clicks = 0, swallowed = 0;
	HandScroll::Drag last;
	int drags = 0;
	std::vector<double> frames; //!< smooth scrolling's units, a frame each
	double fps = 72;
	//! how far the page still went after that time
	double After(double t) const
	{
		double sum = 0;
		for (size_t i = (size_t)(t * fps); i < frames.size(); i++)
			sum += fabs(frames[i]);
		return sum;
	}
};

//! `hand` over `seconds`, from 1 s on; noise times the tracker's
static Run Play(double seconds, const std::function<Hand(double)> &hand, double noise = 1, unsigned seed = 1, double rate = 25, double fps = 72)
{
	Run r;
	r.fps = fps;
	std::mt19937 g(seed);
	// (the standard's distributions give other numbers on macOS than on Linux from the same seed: there one tremble of 40 went past the threshold)
	auto part = [](std::mt19937 &from) { return (from() + 0.5) / 4294967296.0; };
	auto n = [part](std::mt19937 &from) {
		const double size = sqrt(-2 * log(part(from)));
		return size * cos(2 * M_PI * part(from));
	};
	auto u = [part](std::mt19937 &from) { return 0.8 + 0.45 * part(from); };
	double nextSample = 0, nextUpdate = 0, nextFrame = 0, stick = 0, accum = 0;
	bool indexDown = false;
	double indexFlip = 0, seenIndex = 0.06;
	for (double t = 0; t < seconds; t += 0.0005) {
		if (t >= nextUpdate) {
			nextUpdate = t + 0.011;
			const Hand h = hand(t);
			HandScroll::Sample s, *fresh = nullptr;
			if (h.seen && t >= nextSample) {
				nextSample = t + u(g) / rate;
				s = {h.middle + 0.0015 * noise * n(g), h.index + 0.001 * noise * n(g), h.others + 0.002 * noise * n(g), (h.up + 0.15 * noise * n(g)) * kDeg};
				seenIndex = s.index;
				fresh = &s;
			}
			// the driver's index pinch (controllers_update.cpp)
			const bool raw = seenIndex < (indexDown ? 0.028 : 0.022);
			if (raw == indexDown)
				indexFlip = 0;
			else if (!indexFlip)
				indexFlip = t;
			else if (t - indexFlip >= (raw ? 0.02 : 0.03)) {
				indexDown = raw, indexFlip = 0;
				if (raw)
					(r.scroll.TakesIndexPinch(false) ? r.swallowed : r.clicks)++;
			}
			stick = r.scroll.Step(t + 1, fresh, true, true, indexDown);
			HandScroll::Drag d;
			if (r.scroll.Ended(&d))
				r.last = d, r.drags++;
			r.most = std::max(r.most, fabs(stick));
			if (stick)
				r.movedUntil = t;
		}
		if (t >= nextFrame) {
			nextFrame += 1 / fps;
			auto past = [](double v, double dead) { return fabs(v) < dead ? 0 : std::copysign((fabs(v) - dead) / (1 - dead), v); };
			const double delta = past(stick, 0.01) * 20 / fps;
			r.units += delta;
			r.frames.push_back(delta);
			r.units1 += past(std::max(-1.0, std::min(1.0, stick)), 0.01) * 20 / fps;
			r.storePx += (int)(delta * 61);
			r.libraryPx += (int)(delta * 10);
			accum += past(stick, 0.1) * 20;
			if (fabs(accum) > 120)
				r.notches += accum > 0 ? 1 : -1, accum = 0;
		}
	}
	return r;
}

static double Ramp(double t, double from, double to, double a, double b)
{
	return t <= from ? a : t >= to ? b : a + (b - a) * (t - from) / (to - from);
}
//! Pinched from `a` to `b`, the fingers closing and opening in 0.1 s
static double Pinch(double t, double a, double b, double open = 0.045, double closed = 0.016)
{
	return t < b ? Ramp(t, a, a + 0.1, open, closed) : Ramp(t, b, b + 0.1, closed, open);
}

int main()
{
	for (unsigned seed = 1; seed <= 40; seed++) {
		// a hand that trembles, 3 times the tracker's noise and 5 Hz of its own, the middle finger pinched for 10 s: nothing
		Run r = Play(12, [](double t) { return Hand{0.4 * sin(2 * M_PI * 5 * t), Pinch(t, 1, 11)}; }, 1.5, seed);
		CHECK(r.units == 0 && r.clicks == 0 && !r.scroll.Moving());
		CHECK(r.drags == 1 && r.last.degrees == 0);

		// the click, with the hand moving under it, the middle finger close by and closing after: a click, no scroll
		r = Play(3, [](double t) { return Hand{2 * sin(3 * t), Pinch(t, 1.08, 1.3, 0.05, 0.02), Pinch(t, 1, 1.35, 0.06)}; }, 1, seed);
		CHECK(r.clicks == 1 && r.swallowed == 0 && r.units == 0);
		// held and dragged (a slider, a window): the same
		r = Play(4, [](double t) { return Hand{Ramp(t, 1.5, 2.5, 0, 25), 0.026, Pinch(t, 1, 3, 0.06)}; }, 1, seed);
		CHECK(r.clicks == 1 && r.units == 0);
		// both fingers at once: the click
		r = Play(3, [](double t) { return Hand{0, Pinch(t, 1, 1.4), Pinch(t, 1, 1.4, 0.045)}; }, 1, seed);
		CHECK(r.clicks == 1 && r.units == 0);

		// no pinch, a hand that waves about: nothing
		r = Play(4, [](double t) { return Hand{30 * sin(5 * t), 0.04}; }, 1, seed);
		CHECK(r.units == 0 && r.drags == 0);

		// a slow drag, 20 degrees down in 4 s: the page comes down with the hand by its way less what is no move, and stops with it
		for (double way : {-20.0, 20.0}) {
			r = Play(8, [way](double t) { return Hand{Ramp(t, 1.5, 5.5, 0, way), Pinch(t, 1, 6.5)}; }, 1, seed);
			const double want = -way * kDeg * kUnitsPerRad;
			CHECK(r.units / want > 0.8 && r.units / want < 1.05);
			CHECK(r.units1 / want > 0.8);
			CHECK(r.clicks == 0 && r.After(5.8) < 0.5 && r.notches * way < 0);
			// Steam cuts to whole pixels: the library's 10 a unit (issue #220) still come
			CHECK(r.libraryPx / (want * 10) > 0.5 && r.storePx / (want * 61) > 0.75);
			CHECK(!r.scroll.Moving());
		}

		// a fast one and a stop: past SteamVR's full deflection, and the page stops with the hand
		r = Play(4, [](double t) { return Hand{Ramp(t, 1.5, 2, 0, -30), Pinch(t, 1, 3)}; }, 1, seed);
		CHECK(r.most > 1.5 && r.most <= kMost && r.units > 0.8 * 30 * kDeg * kUnitsPerRad);
		CHECK(r.After(2.3) < 0.5 && r.units1 > 0.3 * r.units); // (where SteamVR stops at 1, less far)

		// let go while moving: it goes on, slower and slower, and ends by itself
		const auto flick = [](double t) { return Hand{Ramp(t, 1.4, 1.9, 0, -25), Pinch(t, 1, 1.75)}; };
		r = Play(4, flick, 1, seed);
		const double glided = r.units;
		CHECK(r.movedUntil > 2.0 && r.movedUntil < 2.9 && !r.scroll.Moving());
		CHECK(glided > 1.1 * 17 * kDeg * kUnitsPerRad);
		// ... stopped by an index pinch, which is no click; the next one is
		r = Play(5, [&](double t) {
			Hand h = flick(t);
			h.index = t < 3 ? Pinch(t, 1.95, 2.1, 0.06) : Pinch(t, 3, 3.2, 0.06);
			return h;
		}, 1, seed);
		CHECK(r.swallowed == 1 && r.clicks == 1 && r.movedUntil < 2.15 && r.units < glided);
		// ... by the middle finger again, or by another
		r = Play(4, [&](double t) {
			Hand h = flick(t);
			h.middle = t > 1.95 ? Pinch(t, 1.95, 2.5) : h.middle;
			return h;
		}, 0.5, seed);
		CHECK(r.movedUntil < 2.15 && r.units < glided && r.drags == 2);
		r = Play(4, [&](double t) {
			Hand h = flick(t);
			h.others = Pinch(t, 1.95, 2.1, 0.07);
			return h;
		}, 0.5, seed);
		CHECK(r.movedUntil < 2.15 && r.units < glided);

		// the index finger near the thumb while the page moves: no click
		r = Play(4, [](double t) { return Hand{Ramp(t, 1.4, 3, 0, 30), Pinch(t, 1, 3.2), Pinch(t, 2, 2.4, 0.05)}; }, 1, seed);
		CHECK(r.clicks == 0 && r.swallowed == 1 && r.units < -0.8 * 28 * kDeg * kUnitsPerRad);

		// one sample in the middle takes the pinch for open: one drag
		r = Play(5, [](double t) { return Hand{Ramp(t, 1.4, 3.4, 0, -40), t > 2.2 && t < 2.235 ? 0.036 : Pinch(t, 1, 3.8)}; }, 0.5, seed);
		CHECK(r.drags == 1 && r.units > 0.8 * 38 * kDeg * kUnitsPerRad);

		// the hand lost for 0.25 s in the middle, 15 degrees further when it comes back: no jump, and the drag goes on
		r = Play(5, [](double t) {
			Hand h{Ramp(t, 1.4, 3.4, 0, -40), Pinch(t, 1, 3.8)};
			h.up -= t > 2.25 ? 15 : 0;
			h.seen = t < 2 || t > 2.25;
			return h;
		}, 0.5, seed);
		CHECK(r.drags == 1 && r.units < 38 * kDeg * kUnitsPerRad && r.units > 0.75 * 33 * kDeg * kUnitsPerRad);
	}

	// at 104 Hz too, and with 15 samples a second
	for (double fps : {60., 104.}) {
		const Run r = Play(8, [](double t) { return Hand{Ramp(t, 1.5, 4.5, 0, -30), Pinch(t, 1, 6)}; }, 1, 7, 15, fps);
		CHECK(fabs(r.units / (30 * kDeg * kUnitsPerRad) - 0.95) < 0.1);
	}

	// the dashboard closes in the middle: nothing more at once, and the pinch that goes on starts nothing when it is open again
	{
		HandScroll s;
		double t = 1, out = 0;
		auto step = [&](double up, bool may, double middle = 0.016) {
			HandScroll::Sample x{middle, 0.06, 0.07, up * kDeg};
			out = s.Step(t += 0.035, &x, may, true, false);
		};
		for (int i = 0; i < 20; i++)
			step(-i, true);
		CHECK(out > 0 && s.Moving());
		step(-21, false);
		CHECK(out == 0 && !s.Moving());
		for (int i = 0; i < 20; i++) {
			step(-i, true);
			CHECK(out == 0);
		}
		step(0, true, 0.045);
		for (int i = 0; i < 20; i++)
			step(-i, true);
		CHECK(out > 0);
		// the palm towards the user: the floating button's pinch, not this one
		HandScroll p;
		for (int i = 0; i < 20; i++) {
			HandScroll::Sample x{0.016, 0.06, 0.07, -i * kDeg};
			CHECK(p.Step(t += 0.035, &x, true, false, false) == 0);
		}
	}

	// the laser: held where it was, then back to the hand without a jump
	{
		HeldRay ray;
		auto at = [](double deg) { return Vec{0, sin(deg * kDeg), -cos(deg * kDeg)}; };
		Vec p{0, 0, 0}, d = at(5);
		CHECK(!ray.Step(0, false, p, d) && !ray.Away());
		for (int i = 0; i < 50; i++) {
			p = {0, 0.01 * i, 0}, d = at(5 + i);
			CHECK(ray.Step(0.011 * i, true, p, d));
			CHECK(p.y == 0 && fabs(d.y - sin(5 * kDeg)) < 1e-12);
		}
		double before = d.y;
		int n = 0;
		for (double t = 0.55; n < 50; t += 0.011, n++) {
			p = {0, 0.49, 0}, d = at(54);
			if (!ray.Step(t, false, p, d))
				break;
			CHECK(d.y >= before && d.y - before < 0.2 && fabs(d.x * d.x + d.y * d.y + d.z * d.z - 1) < 1e-9);
			before = d.y;
		}
		CHECK(n > 5 && n < 15 && !ray.Away() && d.y > 0.8);
	}
	printf("ok\n");
	return 0;
}
