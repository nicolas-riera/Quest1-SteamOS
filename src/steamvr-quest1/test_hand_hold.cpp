// Unit test of hand_hold.h: a controller held still is not one that was put down, whether a hand is seen at it or its own
// motion says so.
// g++ -std=c++17 test_hand_hold.cpp && ./a.out
#include <cmath>
#include <cstdio>
#include <initializer_list>

#include "hand_hold.h"

using namespace q1hand;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

//! Seconds until the hand counts as holding, -1 if it does not within 3 s: seen(t), device(t), distance(t)
template <class S, class D, class M> static double Until(S seen, D device, M metres)
{
	HeldStill h;
	for (int i = 0; i < 270; i++) {
		const double t = i / 90.0;
		if (h.Step(100 + t, seen(t), device(t), metres(t)))
			return t;
	}
	return -1;
}

// --- synthetic controllers ------------------------------------------------------------------------------------
// No recording of a held or lying controller was there (2026-12-23). Where the numbers come from: a controller on a
// table turns at 0.00-0.01 rad/s and one held still at ~0.05 (vrserver logs, 2026-12-02; docs/hand-tracking.md 12);
// physiological tremor is 6-12 Hz and a held hand's posture drifts by about a degree (the usual figures, not
// measured here); a WMR gyroscope's left-over bias is up to 0.04 rad/s (docs/wmr-controllers.md).

struct Signal
{
	double tremor = 0;    // rad/s, amplitude at 8 Hz
	double sway = 0;      // degrees of tilt, at 0.4 Hz
	double shake = 0;     // rad/s, amplitude at shakeHz: the table, not a hand
	double shakeHz = 50;
	double knock = 0;     // rad/s, 20 ms every 180 ms: typing
	double noise = 0.005; // rad/s, each axis
	double tiltOnly = 0;  // degrees, of the tilt alone: the cameras' corrections, which no gyroscope feels
	double bias = 0;      // rad/s, about the vertical and one other axis
	double turn = 0;      // rad/s about the vertical
};

static unsigned seed = 1;
static double Noise() // -1..1
{
	seed = seed * 1103515245u + 12345u;
	return (int)(seed >> 16 & 0x7fff) / 16383.5 - 1;
}

static void Feed(Motion &m, const Signal &g, double from, double to, double hz, bool tilt = true)
{
	const double pi = 3.14159265358979323846;
	for (double t = from; t < to; t += 1 / hz) {
		const double a = g.sway * pi / 180 * sin(2 * pi * 0.4 * t) - g.tremor / (2 * pi * 8) * cos(2 * pi * 8 * t) -
		                 g.shake / (2 * pi * g.shakeHz) * cos(2 * pi * g.shakeHz * t) +
		                 g.tiltOnly * pi / 180 * sin(2 * pi * 0.4 * t) + 0.3;
		const double da = g.sway * pi / 180 * 2 * pi * 0.4 * cos(2 * pi * 0.4 * t) + g.tremor * sin(2 * pi * 8 * t) +
		                  g.shake * sin(2 * pi * g.shakeHz * t) + (fmod(t, 0.18) < 0.02 ? g.knock : 0);
		const double w[3] = {da + g.noise * Noise(),
		                     g.bias + g.turn + 0.7 * g.tremor * sin(2 * pi * 9.3 * t) + g.noise * Noise(),
		                     g.bias + g.noise * Noise()};
		const double up[3] = {0, cos(a), sin(a)};
		m.Add(t, w, tilt ? up : nullptr);
	}
}

static Stillness Of(const Signal &g, double hz, bool tilt = true)
{
	Motion m;
	Feed(m, g, 100, 104, hz, tilt);
	return m.At(104);
}

static bool Lies(const Signal &g, double hz, bool tilt = true)
{
	const Stillness s = Of(g, hz, tilt);
	return s.known && !s.moving;
}

//! When one controller counts as put down, fed at 90 updates a second; -1: never in 20 s
static double PutDownAfter(const Signal &g, bool touched, bool awake, bool placeKnown)
{
	Motion m;
	PutDown d;
	for (double t = 100; t < 120; t += 1.0 / 90) {
		if (awake)
			Feed(m, g, t, t + 0.001, 90);
		if (d.Step(t, touched, awake, placeKnown, m.At(t), 2.0, 1.5))
			return t - 100;
	}
	return -1;
}

static void TestMotion()
{
	const Signal table{};
	Signal held;
	held.tremor = 0.04, held.sway = 1.0;
	for (double hz : {90.0, 200.0}) { // a Touch controller at the driver's rate, a WMR one at its IMU's
		CHECK(Lies(table, hz));
		CHECK(!Lies(held, hz));
		CHECK(Of(held, hz).known);
		// a shaking table: a fan, a subwoofer, typing
		Signal fan = table, sub = table, typing = table;
		fan.shake = 0.15;
		sub.shake = 0.1, sub.shakeHz = 30;
		typing.knock = 0.3;
		CHECK(Lies(fan, hz));
		CHECK(Lies(sub, hz));
		CHECK(Lies(typing, hz));
		// on a thigh or a sofa with the hand around it: less of both
		Signal thigh;
		thigh.tremor = 0.03, thigh.sway = 0.35;
		CHECK(!Lies(thigh, hz));
		// a hand so steady that it hardly trembles still does not keep one tilt
		Signal steady;
		steady.tremor = 0.005, steady.sway = 1.0;
		CHECK(!Lies(steady, hz));
		// a WMR gyroscope's bias on a table is no motion
		Signal biased = table;
		biased.bias = 0.04;
		CHECK(Lies(biased, hz));
		// turned steadily about the vertical, which the tilt does not see
		Signal turning = table;
		turning.turn = 0.3;
		CHECK(!Lies(turning, hz));
	}
	// a WMR controller at rest: a sample every 50 ms
	CHECK(Of(table, 20).known && Lies(table, 20));
	// without a tilt (libossdk's turn rate alone, a controller the cameras have not seen)
	CHECK(Lies(table, 90, false));
	CHECK(!Lies(held, 90, false));
	// not a whole window yet, or old samples only: nothing is known
	Motion m;
	Feed(m, table, 100, 101, 90);
	CHECK(!m.At(101).known);
	Feed(m, table, 101, 103, 90);
	CHECK(m.At(103).known);
	CHECK(!m.At(106).known);
	m.Reset();
	CHECK(!m.At(103).known);
}

//! Worn, 2026-12-26: the figures of vrserver.txt when a controller held still, nothing touched, was taken for one put down,
//! and those of the other one, lying beside. As signals: a tremor and a sway that give these figures.
static void TestWorn()
{
	for (double hz : {90.0, 200.0}) {
		for (double tremor : {0.02, 0.03, 0.05})
			for (double sway : {0.03, 0.11, 0.14, 0.34}) {
				Signal g;
				g.tremor = tremor, g.sway = sway, g.noise = 0.002;
				const Stillness s = Of(g, hz);
				CHECK(s.wanderDeg > 0.02 && s.wanderDeg < 0.5 && s.moving);
			}
		// the steadiest hold measured, 0.006 with 0.09 and 0.18 (#258): taken for one put down with a threshold of 0.008
		for (double sway : {0.09, 0.18}) {
			Signal g;
			g.tremor = 0.006, g.sway = sway, g.noise = 0.002;
			const Stillness s = Of(g, hz);
			CHECK(s.rms > 0.0045 && s.rms < 0.0078 && s.moving);
		}
		// lying: 0.002-0.003, and a tilt that the cameras correct by up to 0.5 degrees is no hand
		for (double sway : {0.0, 0.07, 0.5}) {
			Signal lying;
			lying.noise = 0.002, lying.bias = 0.007, lying.tiltOnly = sway;
			const Stillness s = Of(lying, hz);
			CHECK(s.rms < 0.0035 && !s.moving);
		}
	}
}

//! When a controller turning as turn(t) is taken along in a try for the hands; -1: not within 3 s
template <class T> static double AlongAfter(T turn, bool heard = true, bool handTaken = false, bool handThere = true)
{
	TakenAlong a;
	for (double t = 0; t < 3; t += 1.0 / 90)
		if (a.Step(100 + t, heard, turn(t), handTaken, handThere))
			return t;
	return -1;
}

static void TestAlong()
{
	auto lifted = [](double t) { return t < 1 ? 0.03 : 1.2; };
	const double t = AlongAfter(lifted);
	CHECK(t >= 1 + kTakenS && t < 1.15 + kTakenS);
	CHECK(AlongAfter(lifted, true, true) < 0); // a hand is taken: a touch or a button only
	CHECK(AlongAfter(lifted, true, false, false) < 0); // no hand at a controller: the same
	CHECK(AlongAfter(lifted, false) < 0);
	CHECK(AlongAfter([](double) { return 0.05; }) < 0);
	CHECK(AlongAfter([](double) { return 0.9; }) < 0); // a rate that stopped there as it went to sleep
	CHECK(AlongAfter([](double t) { return fmod(t, 0.5) < 0.05 ? 2.0 : 0.01; }) < 0); // knocks on the table
}

//! A try ended by a hand that holds a controller is made again later and later, until a controller moves
static void TestAgain()
{
	Again a;
	CHECK(!a.Due(1e6));
	double now = 100;
	for (double wait : {5., 10., 20., 40., 40.}) {
		a.Held(now);
		CHECK(!a.Due(now + wait - 0.1) && a.Due(now + wait) && !a.Due(now + wait + 1));
		now += wait + 3;
	}
	a.Held(now);
	a.Moved();
	CHECK(!a.Due(now + 100));
	a.Held(now);
	CHECK(a.Due(now + 5));
}

//! The headset put on: the controllers first, the hands kPutOnS later
static void TestPutOn()
{
	PutOn p;
	CHECK(!p.Step(10, true) && !p.Just(10)); // SteamVR started with the headset on: nothing waits
	CHECK(!p.Step(20, false) && !p.Step(30, false));
	CHECK(p.Step(40, true) && !p.Step(40.1, true));
	CHECK(p.Just(40.1) && p.Just(40 + kPutOnS - 0.1) && !p.Just(40 + kPutOnS));
}

static void TestPutDown()
{
	const Signal table{};
	Signal held;
	held.tremor = 0.04, held.sway = 1.0;
	Signal fan = table;
	fan.shake = 0.15;
	// on a table, shaking or not: within a few seconds
	const double t = PutDownAfter(table, false, true, true), v = PutDownAfter(fan, false, true, true);
	CHECK(t >= 2.0 && t < 2.3);
	CHECK(v >= 2.0 && v < 2.3);
	// held still, or touched: never
	CHECK(PutDownAfter(held, false, true, true) < 0);
	CHECK(PutDownAfter(table, true, true, true) < 0);
	// asleep, off, dead batteries: as before, at once
	const double a = PutDownAfter(table, false, false, true);
	CHECK(a >= 1.5 && a < 1.6);
	CHECK(PutDownAfter(table, false, false, false) < 1.6);
	// awake and never seen by the cameras: kUnseenQuietS, and never while held
	const double u = PutDownAfter(table, false, true, false);
	CHECK(u >= kUnseenQuietS && u < kUnseenQuietS + 2.1);
	CHECK(PutDownAfter(held, false, true, false) < 0);
	// one controller only (the other off): the one there decides
	CHECK(PutDownAfter(held, false, true, true) < 0 && PutDownAfter(table, false, false, false) >= 0);
	// picked up: the hands are not for it from the first updates on; put down again: after the window
	Motion m;
	PutDown d;
	double putAt = -1, again = -1;
	for (double s = 0; s < 20; s += 1.0 / 90) {
		const bool inHand = s >= 6 && s < 10;
		Feed(m, inHand ? held : table, 100 + s, 100 + s + 0.001, 90);
		const bool q = d.Step(100 + s, false, true, true, m.At(100 + s), 2.0, 1.5);
		if (q && putAt < 0)
			putAt = s;
		if (inHand && s > 7)
			CHECK(!q);
		if (!q && s >= 10)
			again = -1;
		else if (s >= 10 && again < 0)
			again = s;
	}
	CHECK(putAt > 0 && putAt < 2.5);
	CHECK(again > 10 && again < 14);
}

//! A controller in a hand, lost by the cameras after 4 s: when it counts as put down after that; -1: never in 20 s.
//! heard: seconds that libossdk still hears it move
static double LostAfter(const Signal &g, double heard, bool back = false)
{
	Motion m;
	PutDown d;
	if (back) // the controllers are back in use, this one not awake yet
		d.Reset();
	for (double t = 0; t < 24; t += 1.0 / 90) {
		const bool awake = t < 4 && !back;
		if (awake)
			Feed(m, g, 100 + t, 100 + t + 0.001, 90);
		if (d.Step(100 + t, false, awake, true, m.At(100 + t), 2.0, 1.5, !awake && t < 4 + heard) && t >= 4)
			return t - 4;
	}
	return -1;
}

static void TestLost()
{
	Signal held;
	held.tremor = 0.04, held.sway = 1.0;
	// worn, 2026-12-23: 1.5 s after a controller in a hand left the cameras' sight, the hands came
	const double out = LostAfter(held, 0), heard = LostAfter(held, 5);
	CHECK(out >= kUnseenQuietS && out < kUnseenQuietS + 0.1);
	CHECK(heard >= 5 + kUnseenQuietS && heard < 5.1 + kUnseenQuietS);
	// one that lay there and went to sleep: put down already
	CHECK(LostAfter(Signal(), 0) >= 0 && LostAfter(Signal(), 0) < 0.1);
	// back from the hands and not heard of yet: in a hand
	const double b = LostAfter(held, -4, true);
	CHECK(b > kUnseenQuietS - 4.1 && b < kUnseenQuietS - 3.9);
	PutDown d;
	CHECK(d.Lay());
	d.Reset();
	CHECK(!d.Lay());
}

static void TestTake()
{
	// both hands away from the controllers
	CHECK(MayTake(0.5, 0.5, false, false));
	// one beside them, not touching: neither hand
	CHECK(!MayTake(0.2, 0.2, false, false) && !MayTake(0.6, 0.6, true, false));
	// a place that is not sure any more keeps only a hand right at it
	CHECK(MayTake(0.2, 1e3, false, false) && !MayTake(0.1, 1e3, false, false));
	// the hands in use, or asked for from the quick menu: beside a controller they stay hands
	CHECK(MayTake(0.2, 0.2, true, true) && !MayTake(0.1, 0.1, false, true));
}

static void TestWayBack()
{
	// 2026-12-23 (user): the controllers are not to be seen at their last place while the cameras look for them
	CHECK(!ShowOnWayBack(true, false, true, false) && !ShowOnWayBack(true, false, false, false));
	CHECK(!ShowOnWayBack(true, true, true, false));
	// never gone: a hand near them ended the try before any hand was taken
	CHECK(ShowOnWayBack(true, true, false, false));
	CHECK(!ShowOnWayBack(true, true, false, true) && !ShowOnWayBack(false, true, false, false));
}

int main()
{
	TestMotion();
	TestWorn();
	TestAlong();
	TestPutDown();
	// the controllers left shown while the hands come: both go with the first hand taken
	CHECK(ShowPutDown(true, false, false, false));
	CHECK(!ShowPutDown(true, true, false, false) && !ShowPutDown(true, false, true, false));
	CHECK(!ShowPutDown(false, false, false, false) && !ShowPutDown(true, false, false, true));
	auto yes = [](double) { return true; };
	auto no = [](double) { return false; };
	auto at = [](double) { return 0.05; };
	const double held = Until(yes, no, at);
	CHECK(held >= kHoldS && held < kHoldS + 0.05);
	// beside it, as far as before: the figures of the worn session of 2026-12-26 (#258)
	const double beside = Until(yes, no, [](double t) { return 0.17 + 0.01 * sin(9 * t); });
	CHECK(beside >= kBesideS && beside < kBesideS + 0.05);
	const double besideHoles = Until([](double t) { return fmod(t, 0.6) < 0.3; }, no, [](double) { return 0.2; });
	CHECK(besideHoles >= kBesideS && besideHoles < kBesideS + 0.4);
	// one that leaves the controller it just put down, or works beside it
	CHECK(Until(yes, no, [](double t) { return 0.14 + 0.1 * t; }) < 0);
	CHECK(Until(yes, no, [](double t) { return 0.19 + 0.04 * sin(6 * t); }) < 0);
	CHECK(Until(yes, yes, [](double) { return 0.17; }) < 0);
	TestAgain();
	TestPutOn();
	// away from it, or never seen
	CHECK(Until(yes, no, [](double) { return 0.30; }) < 0);
	CHECK(Until(no, no, at) < 0);
	// passing over it on the way to something else
	CHECK(Until(yes, no, [](double t) { return t < 0.3 ? 0.08 : 0.4; }) < 0);
	// the hand's tracking has holes around a controller
	const double holes = Until([](double t) { return (int)(t * 90) % 18 < 6; }, no, at);
	CHECK(holes >= kHoldS && holes < 0.8);
	// but two sights a second apart are not a hold
	CHECK(Until([](double t) { return (int)(t * 90) % 90 < 3; }, no, at) < 0);
	// a hand in use already works above the controller on the table
	CHECK(Until(yes, yes, at) < 0);
	// at the start: awake and not seen by the cameras yet, it may be in a hand; seen, or asleep, as before
	CHECK(QuietNeeded(true, false, true, 2.0, 1.5) == kUnseenQuietS);
	CHECK(QuietNeeded(true, true, true, 2.0, 1.5) == 2.0);
	CHECK(QuietNeeded(false, false, true, 2.0, 1.5) == 1.5);
	CHECK(QuietNeeded(false, true, false, 2.0, 1.5) == kUnseenQuietS);
	TestLost();
	TestTake();
	TestWayBack();
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
