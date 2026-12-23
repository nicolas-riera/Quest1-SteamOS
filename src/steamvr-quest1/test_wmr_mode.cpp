// Unit test of wmr_mode.h: what a WMR controller does to the hands / controllers switch.
// g++ -std=c++17 test_wmr_mode.cpp && ./a.out
#include <cstdio>
#include <initializer_list>

#include "../q1wmr/q1vtouch_hal_shm.h"
#include "wmr_mode.h"

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

// The driver's decision for each hand (controllers_update.cpp, UpdateHand), round the loop it is part of: what stands in changes what
// the sensors HAL lists (q1vtouch_hal_shm.h), then what libossdk lists, 0.6 s later, and longer once it is gone.
struct World
{
	double now = 100;
	bool touch[2] = {}, wmr[2] = {}, press[2] = {}; // real Touch controllers and WMR ones that are on; a press on the Touch one
	bool listed[2] = {}, standIn[2] = {}, other[2] = {}, everOther = false;
	bool said = true;                               // the sensors HAL tells the driver
	double oursUntil[2] = {}, ossdkOurs[2] = {}, lingerS = 3;
	TouchListed list[2];
	WmrHotswap hot[2];
	q1vthal_shm hal{};
	double onAt[2] = {};
	void Run(double s)
	{
		for (const double end = now + s; now < end; now += 0.011) {
			const int64_t ns = (int64_t)(now * 1e9);
			hal.update_ns = ns;
			for (int h = 0; h < 2; h++) {
				hal.real[h] = touch[h];
				if (press[h])
					hal.down_ns[h] = ns;
				if (standIn[h]) {
					hal.ours_ns[h] = ns;
					if (now - onAt[h] > 0.6)
						ossdkOurs[h] = now + lingerS; // libossdk has ours, and keeps it for a while
				}
				const q1vthal_shm *p = said ? &hal : nullptr;
				const int real = q1vthal_real(p, h, ns);
				const bool there = RealTouchListed(touch[h] || now < ossdkOurs[h], q1vthal_ours(p, h, ns), real);
				listed[h] = list[h].Step(now, true, true, true, there, real == 0, 1e9, 5);
			}
			for (int h = 0; h < 2; h++) {
				// Meta's software gives none of its buttons: ours was never tracked
				const bool w = hot[h].Step(now, listed[h], wmr[h], q1vthal_down(&hal, h, (int64_t)(now * 1e9)), false);
				const bool on = WmrReplacesTouch(wmr[h], listed[h], listed[!h], wmr[!h]) && w;
				if (on && !standIn[h])
					onAt[h] = now;
				standIn[h] = on;
				other[h] = WmrTakesOtherHand(wmr[h], listed[h], listed[!h], wmr[!h]);
				everOther = everOther || other[h];
			}
		}
	}
};

int main()
{
	// a WMR controller alone, no Touch controller ever: it keeps its own hand and stands in, from the first second to the last,
	// switched off and on, whatever time libossdk keeps ours
	for (const double linger : {0.2, 3.0, 9.0})
		for (int h = 0; h < 2; h++) {
			World w;
			w.lingerS = linger;
			w.Run(1);
			w.wmr[h] = true;
			w.Run(0.1);
			CHECK(w.standIn[h]);
			w.Run(20);
			CHECK(w.standIn[h] && !w.everOther && !w.listed[h]);
			w.wmr[h] = false;
			w.Run(1);
			w.wmr[h] = true;
			w.Run(20);
			CHECK(w.standIn[h] && !w.everOther && !w.standIn[!h]);
		}
	{ // without what the HAL says ours is taken for a real one: the WMR one goes to the other hand (the fault this prevents)
		World w;
		w.said = false;
		w.wmr[1] = true;
		w.Run(20);
		CHECK(w.everOther);
	}
	{ // a Touch controller of the same side switched on: a press on it takes the hand; then both, one in each hand
		World w;
		w.wmr[0] = true;
		w.Run(8);
		w.touch[0] = true;
		w.Run(2);
		CHECK(w.listed[0]);
		CHECK(!w.standIn[0] && w.other[0]); // one Touch and one WMR controller of a side: a hand each, as before
	}
	{ // the other hand has a Touch controller: the WMR one stands in with the real one of its hand there or not, and gives it back
		World w;
		w.touch[0] = w.touch[1] = w.wmr[0] = true;
		w.Run(8);
		CHECK(w.standIn[0] && w.listed[0] && !w.everOther);
		w.press[0] = true;
		w.Run(0.2);
		w.press[0] = false;
		CHECK(!w.standIn[0]);
		w.Run(8); // ours lingers, then is gone: the real one is there all along
		CHECK(!w.standIn[0] && w.listed[0] && !w.everOther);
		w.touch[0] = false; // its battery out: the WMR one again
		w.Run(6);
		CHECK(w.standIn[0] && !w.listed[0]);
	}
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
	CHECK(WmrReplacesTouch(true, true, true, false));
	CHECK(!WmrReplacesTouch(false, true, true, true));
	CHECK(!WmrTakesOtherHand(true, true, true, false));
	// one Touch controller and the WMR one of the same side: both stay, one in each hand
	CHECK(!WmrReplacesTouch(true, true, false, false));
	CHECK(WmrTakesOtherHand(true, true, false, false));
	// one Touch controller and both WMR ones: the WMR ones
	CHECK(WmrReplacesTouch(true, true, false, true));
	CHECK(!WmrTakesOtherHand(true, true, false, true));
	// a WMR controller alone, or of the other side: its own hand, and that hand's place in Meta's tracking
	CHECK(WmrReplacesTouch(true, false, false, false) && WmrReplacesTouch(true, false, true, false));
	CHECK(!WmrReplacesTouch(false, false, false, false));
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
