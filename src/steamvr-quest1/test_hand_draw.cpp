// The hand drawn from the tracker's samples (hand_draw.h), on the simulator (hand_sim.h): each kind of motion must stay
// within the figures below, and as good as or better than the drawing before 2026-12-23 (docs/hand-tracking.md, "The hand
// simulator", which has the whole table).
//   test_hand_draw                          the checks
//   test_hand_draw table [seed] [runs] ...  the figures; then: more age (s), noise in motion (s), dropped (0..1),
//                                           SteamVR's prediction (s)
// Another version's table, for a comparison: `git show <commit>:src/steamvr-quest1/hand_draw.h > /tmp/other.h`, then
// build with -DHAND_DRAW_H='"/tmp/other.h"' (the table only).
#ifdef HAND_DRAW_H
#include HAND_DRAW_H
#else
#include "hand_draw.h"
#endif
#include "hand_sim.h"

#include <cstdlib>

using namespace handsim;
using Draw = q1hand::HandDraw<Vec>;

static void Table(int argc, char **argv)
{
	const int seed = argc > 2 ? atoi(argv[2]) : 5000, runs = argc > 3 ? atoi(argv[3]) : 8;
	Engine e;
	e.ageBase += argc > 4 ? atof(argv[4]) : 0;
	e.moveNoise = argc > 5 ? atof(argv[5]) : e.moveNoise;
	if (argc > 6 && atof(argv[6]) >= 0) // -1: as they are
		e.drop = e.dropAgain = atof(argv[6]);
	e.predict = argc > 7 ? atof(argv[7]) : e.predict;
	std::vector<double> ages, gaps;
	printf("%-18s | %6s %7s %7s %6s %6s %6s %6s %6s | %6s %6s %6s %6s | %5s\n", "", "lag ms", "err mm", "err deg",
	       "over", "shake", "jerk", "jump", "", "finger", "over", "shake", "jerk", "delay");
	for (int m = 0; m < MOTIONS; m++) {
		const Figures f = Measure<Draw>(m, e, seed, runs, 30, &ages, &gaps);
		printf("%-18s | %6.0f %7.1f %7.2f %6.1f %6.3f %6.3f %6.1f %6s | %6.0f %6.1f %6.3f %6.3f | %5.0f\n", Name(m), f.lag,
		       f.err, f.turnErr, f.over, f.shake, f.jerk, f.jump, "", f.tipLag, f.tipOver, f.tipShake, f.tipJerk, f.delay);
	}
	double sum = 0;
	for (double g : gaps)
		sum += g;
	printf("samples: %.0f ms old when the driver sees them (median; p90 %.0f), %.1f a second\n", Quantile(ages, 0.5) * 1e3,
	       Quantile(ages, 0.9) * 1e3, gaps.size() / std::max(1e-9, sum));
}

#ifndef HAND_DRAW_H
static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

//! The samples are what docs/hand-tracking.md measured: 20-25 a second, 56 ms old (p90 75) in q1handsd's memory
static void TestSamples()
{
	std::vector<double> ages, gaps;
	Measure<Draw>(STILL, Engine(), 5000, 4, 20, &ages, &gaps);
	double sum = 0;
	for (double g : gaps)
		sum += g;
	CHECK(gaps.size() / sum > 20 && gaps.size() / sum < 25);
	CHECK(fabs(Quantile(ages, 0.5) - 0.058) < 0.006 && fabs(Quantile(ages, 0.9) - 0.075) < 0.006);
}

//! Seeds the constants were not tuned on. The numbers are those measured (2026-12-23) and some room.
static void TestMotions()
{
	struct
	{
		int m;
		double lag, over, jerk; // ms, mm, m/s: at most
		double lagBefore;       // the drawing before 2026-12-23, same seeds
	} const want[] = {{REACH, 104, 5, 0.55, 115},  {WAVE, 107, 29, 1.0, 117},  {SWING, 104, 35, 1.3, 116},
	                  {TURN, 104, 9, 0.42, 117},   {GRAB, 104, 13.5, 0.45, 116}, {GESTURE, 112, 25, 0.65, 119},
	                  {DRIFT, 136, 1, 0.095, 134}};
	for (const auto &w : want) {
		const Figures f = Measure<Draw>(w.m, Engine(), 5000, 4, 30);
		if (f.lag > w.lag || f.over > w.over || f.jerk > w.jerk)
			printf("%s: lag %.0f ms (%.0f before), over %.1f mm, jerk %.3f m/s\n", Name(w.m), f.lag, w.lagBefore, f.over,
			       f.jerk);
		CHECK(f.lag <= w.lag);
		CHECK(f.over <= w.over);
		CHECK(f.jerk <= w.jerk);
	}
	const Figures still = Measure<Draw>(STILL, Engine(), 5000, 4, 30);
	CHECK(still.shake < 0.16); // 0.16 before; 0.17-0.22 replayed from a worn recording
	CHECK(still.tipShake < 0.063);
	const Figures pinch = Measure<Draw>(PINCH, Engine(), 5000, 4, 30);
	CHECK(pinch.shake < 2.1);
	CHECK(pinch.tipLag < 124); // 138
	CHECK(pinch.tipOver < 4);
}

//! Exact samples, a constant speed: nothing is overshot or shaken, and the hand is where it was `delay` ago
static void TestSteady()
{
	Draw d;
	Vec tips[5];
	Draw::Drawn o;
	double next = 0.06, last = -1;
	for (double now = 0; now < 3; now += 1 / 90.0) {
		if (now >= next) {
			const double t = next - 0.06;
			d.Add(t, now, {0.5 * t, 0, 0}, Turn({0, t, 0}), tips) = Vec{t, 0, 0};
			next += 1 / 22.0;
		}
		if (now < 1 || !d.At(now, o))
			continue;
		CHECK(o.p.x >= last); // never back
		last = o.p.x;
		CHECK(fabs(o.p.x - 0.5 * o.t) < 0.015); // carried on damped: a little short
		CHECK(o.v.x > 0.2 && o.v.x < 0.55);
		double sum = 0;
		o.Each([&](const Vec &, double w) { sum += w; });
		CHECK(fabs(sum - 1) < 1e-9);
	}
}

//! A hand that brakes to a stop is not carried past it
static void TestStop()
{
	Draw d;
	Vec tips[5];
	Draw::Drawn o;
	double next = 0.06, worst = 0;
	for (double now = 0; now < 2; now += 1 / 90.0) {
		if (now >= next) {
			const double t = next - 0.06;
			d.Add(t, now, {0.4 * MinJerk((t - 0.5) / 0.6, 1), 0, 0}, Quat{}, tips);
			next += 1 / 22.0;
		}
		if (d.At(now, o))
			worst = std::max(worst, o.p.x + 0.5 * 0.035 * o.v.x - 0.4);
	}
	CHECK(worst < 0.002);
}

//! Rotations summed with negative weights, and with a sample given as -q
static void TestQuatSum()
{
	const Quat a = Turn({0, 0, 0.10}), b = Turn({0, 0, 0.30});
	const Quat bn{-b.w, -b.x, -b.y, -b.z};
	for (const Quat &q : {b, bn}) {
		q1hand::QuatSum s;
		s.Add(a, -0.5);
		s.Add(q, 1.5);
		CHECK(Degrees(s.Get(), Turn({0, 0, 0.40})) < 0.1);
	}
}

//! After a loss the drawing starts again from nothing
static void TestReset()
{
	Draw d;
	Vec tips[5];
	Draw::Drawn o;
	for (int i = 0; i < 12; i++)
		d.Add(i * 0.045, i * 0.045 + 0.06, {i * 0.02, 0, 0}, Quat{}, tips), d.At(i * 0.045 + 0.06, o);
	d.Reset();
	CHECK(!d.At(1, o));
	d.Add(2, 2.06, {5, 0, 0}, Quat{}, tips);
	CHECK(!d.At(2.06, o));
	d.Add(2.045, 2.105, {5, 0, 0}, Quat{}, tips);
	CHECK(d.At(2.105, o) && fabs(o.p.x - 5) < 1e-9 && Len(o.v) < 1e-9);
}

#endif // HAND_DRAW_H

int main(int argc, char **argv)
{
#ifndef HAND_DRAW_H
	if (argc < 2 || strcmp(argv[1], "table")) {
		TestSamples();
		TestMotions();
		TestSteady();
		TestStop();
		TestQuatSum();
		TestReset();
		printf(fails ? "test_hand_draw: %d failure(s)\n" : "test_hand_draw: ok\n", fails);
		return fails ? 1 : 0;
	}
#endif
	Table(argc, argv);
	return 0;
}
