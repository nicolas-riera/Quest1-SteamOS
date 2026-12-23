// Unit test of hand_hold.h: a controller held still is not one that was put down.
// g++ -std=c++17 test_hand_hold.cpp && ./a.out
#include <cstdio>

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

int main()
{
	auto yes = [](double) { return true; };
	auto no = [](double) { return false; };
	auto at = [](double) { return 0.05; };
	const double held = Until(yes, no, at);
	CHECK(held >= kHoldS && held < kHoldS + 0.05);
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
	CHECK(QuietNeeded(true, false, 2.0, 1.5) == kUnseenQuietS);
	CHECK(QuietNeeded(true, true, 2.0, 1.5) == 2.0);
	CHECK(QuietNeeded(false, false, 2.0, 1.5) == 1.5);
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
