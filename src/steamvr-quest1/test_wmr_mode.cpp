// Unit test of wmr_mode.h: what a WMR controller does to the hands / controllers switch.
// g++ -std=c++17 test_wmr_mode.cpp && ./a.out
#include <cstdio>

#include "wmr_mode.h"

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

int main()
{
	// a WMR controller that connects brings the controllers back from the hands, in both switch modes; one that stays
	// connected does not keep them away (hands asked from the quick menu, or the controllers put down)
	CHECK(WmrBringsControllersBack(true, true, false));
	CHECK(!WmrBringsControllersBack(true, true, true));
	CHECK(!WmrBringsControllersBack(true, false, true));
	CHECK(!WmrBringsControllersBack(false, true, false));
	// re-arming the switch to the hands once no controller is left: a WMR controller counts as listed
	CHECK(WmrRearmsNoController(false, true));
	CHECK(WmrRearmsNoController(true, false));
	CHECK(!WmrRearmsNoController(false, false));
	// both Touch controllers, one WMR controller: the Touch one of its hand only (called for each hand)
	CHECK(WmrReplacesTouch(true, true, false));
	CHECK(!WmrReplacesTouch(false, true, true));
	CHECK(!WmrTakesOtherHand(true, true, true, false));
	// one Touch controller and the WMR one of the same side: both stay, one in each hand
	CHECK(!WmrReplacesTouch(true, false, false));
	CHECK(WmrTakesOtherHand(true, true, false, false));
	// one Touch controller and both WMR ones: the WMR ones
	CHECK(WmrReplacesTouch(true, false, true));
	CHECK(!WmrTakesOtherHand(true, true, false, true));
	// a WMR controller alone, or of the other side: its own hand
	CHECK(!WmrTakesOtherHand(true, false, false, false));
	CHECK(!WmrTakesOtherHand(true, false, true, false));
	// 2026-12-21: the right Touch asleep (listed, no pose for minutes), one update without q1handsd: still listed
	CHECK(ListedWithoutQ1handsd(true, 0.02, 300, 5));
	CHECK(!WmrTakesOtherHand(true, true, ListedWithoutQ1handsd(true, 0.02, 300, 5), false));
	// q1handsd gone for longer: the pose decides, as before
	CHECK(!ListedWithoutQ1handsd(true, 6, 300, 5));
	CHECK(ListedWithoutQ1handsd(false, 6, 1, 5));
	// hotswap: one controller of a kind alone is the one in use
	{
		WmrHotswap h;
		CHECK(h.Step(0, false, true, false, false));
		WmrHotswap t;
		CHECK(!t.Step(0, true, false, false, false));
	}
	// both: the WMR one turned on is taken; a press on the Touch one moves to it, once the cooldown is over
	{
		WmrHotswap h;
		CHECK(!h.Step(0, true, false, false, false));
		CHECK(h.Step(1, true, true, false, true)); // turned on with its button held: taken, the press not passed on
		CHECK(h.Swallow());
		CHECK(h.Step(1.2, true, true, false, false));
		CHECK(!h.Swallow());
		CHECK(h.Step(2.0, true, true, true, false)); // pressed within the cooldown (1.5 s from the connection): no
		CHECK(h.Step(2.2, true, true, false, false));
		CHECK(!h.Step(3.0, true, true, true, false)); // a new press: the Touch one
		CHECK(h.Switched() && !h.Switched());
		CHECK(h.Swallow());
		CHECK(!h.Step(3.1, true, true, true, false));
		CHECK(h.Swallow());
		CHECK(!h.Step(3.2, true, true, false, false));
		CHECK(!h.Swallow());
		CHECK(!h.Step(3.5, true, true, false, true)); // back on the WMR one at once: the cooldown
		CHECK(!h.Step(3.6, true, true, false, false));
		CHECK(h.Step(5.0, true, true, false, true)); // later: yes
	}
	// a press on the other one while the one in use was pressed less than 0.5 s ago (both in hand): no switch
	{
		WmrHotswap h;
		h.Step(0, true, true, false, false);
		h.Step(5.0, true, true, false, true); // the WMR one in use, its trigger pulled until 5.29
		h.Step(5.29, true, true, false, true);
		h.Step(5.3, true, true, false, false);
		CHECK(h.Step(5.5, true, true, true, false)); // 0.21 s after the WMR press
		h.Step(5.6, true, true, false, false);
		CHECK(!h.Step(6.2, true, true, true, false)); // 0.9 s after: the Touch one
	}
	// a button held while the Touch controller wakes (it comes) is no press; nor one pressed 0.1 s after a release
	{
		WmrHotswap h;
		h.Step(0, false, true, false, false);
		CHECK(h.Step(5, true, true, true, false));
		CHECK(h.Step(6, true, true, true, false));
		CHECK(h.Step(6.1, true, true, false, false));
		CHECK(h.Step(6.2, true, true, true, false)); // 0.1 s after its release: not a new press yet
		CHECK(h.Step(6.3, true, true, false, false));
		CHECK(!h.Step(6.7, true, true, true, false)); // 0.4 s after: yes
	}
	// the WMR one turned off: the Touch one; on again: the WMR one; a Touch one that connects then does not take over
	{
		WmrHotswap h;
		h.Step(0, true, true, false, false);
		CHECK(!h.Step(1, true, false, false, false));
		CHECK(h.Step(2, true, true, false, false));
		CHECK(h.Step(3, false, true, false, false));
		CHECK(h.Step(4, true, true, false, false));
	}
	// a press on the one in use changes nothing
	{
		WmrHotswap h;
		h.Step(0, true, true, false, false);
		CHECK(h.Step(5, true, true, false, true));
		CHECK(!h.Swallow() && !h.Switched());
	}
	printf(fails ? "test_wmr_mode: %d failure(s)\n" : "test_wmr_mode: ok\n", fails);
	return fails ? 1 : 0;
}
