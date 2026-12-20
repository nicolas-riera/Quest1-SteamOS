// wmr_leds.h: the WMR controllers' LED brightness, set at each frame set from the one that lit it, without a headset.
#include "wmr_leds.h"

#include <cstdio>

using namespace q1wmrleds;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

//! what the cameras see of a LED at that distance (m): 160 DN at 1 m and brightness 100, measured 2026-12-20
static int Amplitude(double distance, int level)
{
	const double a = kLight * level / (distance * distance);
	return a > 250 ? 250 : (int)a;
}

int main()
{
	// the packet that lights a frame set was asked for two frame sets before: the loop must not hunt
	for (const double d : {0.3, 0.5, 0.8, 1.2, 2.0}) {
		Brightness b;
		int asked[3] = {kStart, kStart, kStart}, settled = -1;
		for (int i = 0; i < 40; i++) {
			const int lit = asked[2], a = Amplitude(d, lit);
			asked[2] = asked[1], asked[1] = asked[0], asked[0] = b.Seen(a, lit);
			const double want = kTarget * d * d / kLight, best = want < kMin ? kMin : want > kMax ? kMax : want;
			if (fabs(asked[0] - best) > 1 + 0.15 * best)
				settled = -1;
			else if (settled < 0)
				settled = i;
		}
		CHECK(settled >= 0 && settled <= 6); // 0.2 s, saturated at first or not
	}
	// in the dead band: kept
	Brightness b;
	CHECK(b.Seen((int)(kTarget * 1.05), kStart) == kStart);
	// lost: kept for a moment, then every brightness in turn, all of them within half a second, again and again
	for (int i = 0; i < 12; i++)
		b.Seen(Amplitude(0.15, b.Value()), b.Value());
	const int near = b.Value();
	CHECK(near < 10);
	CHECK(b.Missed() == near && b.Missed() == near);
	int n = 2;
	while (b.Value() < kMax && n < 100)
		b.Missed(), n++;
	CHECK(n <= 15);
	for (int turn = 0; turn < 2; turn++) {
		n = 0;
		while (b.Value() > kAgain && n < 100)
			b.Missed(), n++;
		CHECK(n <= 3 + 10);
		while (b.Value() < kMax && n < 100)
			b.Missed(), n++;
		CHECK(n <= 15);
	}
	// the brightness that lit the frame set not known: the last asked for
	b.Reset();
	CHECK(b.Seen((int)(kTarget / 2), 0) == 2 * kStart && b.Value() == 2 * kStart);
	printf(fails ? "test_wmr_leds: %d failure(s)\n" : "test_wmr_leds: ok\n", fails);
	return fails ? 1 : 0;
}
