// The hand drawn from the tracker's samples (hand_draw.h), on the simulator (hand_sim.h).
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
	if (argc > 6)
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

#endif // HAND_DRAW_H

int main(int argc, char **argv)
{
#ifndef HAND_DRAW_H
	if (argc < 2 || strcmp(argv[1], "table")) {
		TestSamples();
		printf(fails ? "test_hand_draw: %d failure(s)\n" : "test_hand_draw: ok\n", fails);
		return fails ? 1 : 0;
	}
#endif
	Table(argc, argv);
	return 0;
}
