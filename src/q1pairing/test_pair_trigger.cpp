// Unit test of q1pair_trigger.h: q1pairing looks for controllers in pairing mode only in short bursts (holding the
// sensors HAL's management client stops the controllers' input), when a connected controller drops or a slot is free,
// and never because of the drops its own bursts cause.
// Build: g++ -std=c++17 -O2 test_pair_trigger.cpp -o test_pair_trigger
#include "q1pair_trigger.h"

#include <cstdio>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

using V = std::vector<PairTrigger::Seen>;

int main()
{
	const V both{{"L", true}, {"R", true}}, rightDown{{"L", true}, {"R", false}}, bothDown{{"L", false}, {"R", false}};

	// both paired and connected, page open: never look (the 2026-12-18 bug: a scan every 2 s cut both controllers)
	{
		PairTrigger t;
		t.WindowStarted();
		for (double s = 0; s < 120; s += 0.1)
			CHECK(!t.Update(s, both, true, false));
	}
	// the user holds the right controller's pairing buttons: it drops, one burst
	{
		PairTrigger t;
		t.WindowStarted();
		CHECK(!t.Update(0, both, true, false));
		CHECK(t.Update(1, rightDown, true, false));
		// during the burst the HAL stops input: both look disconnected, no new burst
		CHECK(!t.Update(1.5, bothDown, true, true));
		CHECK(!t.Update(5, bothDown, true, true));
		t.BurstEnded(6);
		// after it, the reconnection (and any last drop the HAL reports) starts nothing
		CHECK(!t.Update(6.2, bothDown, true, false));
		CHECK(!t.Update(6.5, rightDown, true, false));
		CHECK(!t.Update(7, both, true, false));
		CHECK(!t.Update(8, rightDown, true, false)); // a drop within k_settle of the burst
		CHECK(!t.Update(12, both, true, false));
		// later, a real drop again: a new burst
		CHECK(t.Update(30, rightDown, true, false));
	}
	// Steam opens a new window right after a burst (its page is still open): the burst's own drops still start nothing
	{
		PairTrigger t;
		t.WindowStarted();
		CHECK(!t.Update(0, both, true, false));
		CHECK(t.Update(1, rightDown, true, false));
		t.BurstEnded(13);
		t.WindowStarted();
		CHECK(!t.Update(13.1, bothDown, true, false));
		CHECK(!t.Update(13.5, both, true, false));
		CHECK(!t.Update(14, rightDown, true, false));
		CHECK(!t.Update(15, both, true, false));
	}
	// the drop comes in the 0.1 s between two of Steam's windows (both drops of the 2026-12-18 test): looked for as soon
	// as the next window opens
	{
		PairTrigger t;
		CHECK(!t.Update(0, both, true, false));
		CHECK(!t.Update(30.0, both, false, false)); // window ended
		CHECK(!t.Update(30.9, rightDown, false, false));
		t.WindowStarted();
		CHECK(t.Update(31.0, rightDown, true, false));
	}
	// a controller off for long: each visit of the page looks once (the user came back to pair it, 2026-12-18), Steam's
	// own new windows do not
	{
		PairTrigger t;
		CHECK(!t.Update(0, both, false, false));
		CHECK(!t.Update(1, rightDown, false, false));
		CHECK(!t.Update(100, rightDown, false, false));
		t.WindowStarted(); // first visit
		CHECK(t.Update(100.1, rightDown, true, false));
		t.BurstEnded(112);
		CHECK(!t.Update(120, rightDown, true, false));
		t.WindowStarted(); // Steam's new window, page still open
		CHECK(!t.Update(131, rightDown, true, false));
		t.UserLeft();
		t.WindowStarted(); // the user is back
		CHECK(t.Update(140, rightDown, true, false));
	}
	// a visit with both connected looks for nothing, and a later drop in it still does
	{
		PairTrigger t;
		t.WindowStarted();
		CHECK(!t.Update(0, both, true, false));
		CHECK(!t.Update(5, both, true, false));
		CHECK(t.Update(6, rightDown, true, false));
	}
	// a drop that came back before the page opened: nothing
	{
		PairTrigger t;
		CHECK(!t.Update(0, both, false, false));
		CHECK(!t.Update(1, rightDown, false, false));
		CHECK(!t.Update(2, both, false, false));
		CHECK(!t.Update(3, both, true, false));
	}
	// a burst that found nothing is not repeated for the same drop while the page stays open (Steam's own new windows
	// included), but leaving the page and coming back looks again (the user's report, 2026-12-18)
	{
		PairTrigger t;
		t.WindowStarted(); // the user opens the page
		CHECK(!t.Update(0, both, true, false));
		CHECK(t.Update(1, rightDown, true, false));
		t.BurstEnded(13);
		CHECK(!t.Update(20, rightDown, true, false));
		t.WindowStarted(); // Steam's new window, page still open
		CHECK(!t.Update(31, rightDown, true, false));
		t.UserLeft();
		CHECK(!t.Update(33, rightDown, false, false));
		t.WindowStarted(); // the user is back
		CHECK(t.Update(35, rightDown, true, false));
		t.BurstEnded(47);
		// coming back again looks again (a visit with a controller missing)
		t.UserLeft();
		t.WindowStarted();
		CHECK(t.Update(70, rightDown, true, false));
	}
	// one controller paired, a free slot: a burst at once, then every k_retry s, not more often
	{
		PairTrigger t;
		const V one{{"L", true}};
		t.WindowStarted();
		CHECK(t.Update(0, one, true, false));
		CHECK(!t.Update(1, one, true, true));
		t.BurstEnded(3);
		CHECK(!t.Update(4, one, true, false));
		CHECK(!t.Update(12.9, one, true, false));
		CHECK(t.Update(13.1, one, true, false));
		// none paired at all (a headset whose controllers were all forgotten): the same
		PairTrigger u;
		u.WindowStarted();
		CHECK(u.Update(0, V{}, true, false));
	}
	// a controller never seen before appears disconnected: not a drop
	{
		PairTrigger t;
		t.WindowStarted();
		CHECK(!t.Update(0, both, true, false));
		CHECK(!t.Update(1, V{{"L", true}, {"R", true}, {"X", false}}, true, false));
	}

	if (fails)
		return 1;
	printf("test_pair_trigger: ok\n");
	return 0;
}
