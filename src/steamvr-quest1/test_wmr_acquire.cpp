// test_wmr_acquire.cpp: wmr_acquire.h, which WMR controller Meta's tracking may look for.
//   g++ -std=c++17 -o /tmp/ta test_wmr_acquire.cpp && /tmp/ta
#include "wmr_acquire.h"

#include <cstdio>

using namespace q1wmracq;

static int fails = 0;
#define CHECK(c)                                                                                               \
	do {                                                                                                       \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                                \
			fails++;                                                                                           \
		}                                                                                                      \
	} while (0)

int main()
{
	const bool awake[2] = {true, true}, oneAwake[2] = {true, false};
	const bool none[2] = {false, false}, left[2] = {true, false}, right[2] = {false, true}, both[2] = {true, true};
	{ // both lost: nothing at first, then the right one hidden (the left one looked for), turns every kTurnS
		Acquire a;
		CHECK(a.Update(0, awake, none, -1) == -1);
		CHECK(a.Update(kBothLostS, awake, none, -1) == 1);
		CHECK(a.Update(kBothLostS + kTurnS - 0.1, awake, none, -1) == 1);
		CHECK(a.Update(kBothLostS + kTurnS, awake, none, -1) == 0);
		CHECK(a.Update(kBothLostS + 2 * kTurnS, awake, none, -1) == 1);
		// the visible one (left) found: both visible again, the right one looked for with the left one tracked
		CHECK(a.Update(10, awake, left, -1) == -1);
		CHECK(a.Update(11, awake, left, -1) == -1);
		CHECK(a.Update(12, awake, both, 0.3) == -1);
	}
	{ // one lost, the other tracked: nobody hidden
		Acquire a;
		for (double t = 0; t < 5; t += 0.2)
			CHECK(a.Update(t, awake, right, -1) == -1);
	}
	{ // both tracked, too close: the one found last hidden for kWrongS at least, then back
		Acquire a;
		CHECK(a.Update(0, awake, right, -1) == -1);
		CHECK(a.Update(1, awake, both, 0.03) == 0); // the left one, found at 1 on the right one's LEDs
		CHECK(a.Update(1 + kWrongS - 0.1, awake, right, -1) == 0);
		CHECK(a.Update(1 + kWrongS, awake, right, -1) == -1);
		CHECK(a.Update(3, awake, both, 0.25) == -1); // found again where it is
	}
	{ // one controller resting or off: nothing hidden, and a hiding stops
		Acquire a;
		CHECK(a.Update(0, awake, none, -1) == -1);
		CHECK(a.Update(1, awake, none, -1) == 1);
		CHECK(a.Update(1.2, oneAwake, none, -1) == -1);
		CHECK(a.Update(5, oneAwake, none, -1) == -1);
	}
	printf(fails ? "test_wmr_acquire: %d failure(s)\n" : "test_wmr_acquire: ok\n", fails);
	return fails ? 1 : 0;
}
