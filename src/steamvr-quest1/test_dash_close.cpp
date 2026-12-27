// dash_close.h: a dashboard over a game is closed, with a controller that SteamVR does not know yet and a SteamVR that is busy, and never opened
// again by one press too many.
#include "dash_close.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			exit(1); \
		} \
	} while (0)

using ms = std::chrono::milliseconds;

struct SteamVR
{
	bool open = true, known = true, writable = true;
	ms learns{20};  //!< from the controller's first sign to SteamVR's having it
	ms binds{1200}; //!< ... and to its presses being heard
	ms takes{300};  //!< from a press to the dashboard's change
	int presses = 0;
	bool woken = false;
	ms t{0}, since{0};
	std::vector<ms> changes;
	void Step(ms d)
	{
		t += d;
		if (woken && t >= since + learns)
			known = true;
		for (size_t i = 0; i < changes.size();)
			if (t >= changes[i])
				open = !open, changes.erase(changes.begin() + long(i));
			else
				i++;
	}
	bool Close()
	{
		return q1dash::Close([&] { return open; }, [&] { return known; },
		                     [&] { return writable && (woken = true, since = t, true); },
		                     [&] {
			                     presses++;
			                     if (!woken || t >= since + binds)
				                     changes.push_back(t + takes);
			                     return writable;
		                     },
		                     [&](ms d) { Step(d); }, [&] { return std::chrono::steady_clock::time_point(t); });
	}
	bool Stays() // whatever was still to come
	{
		Step(ms(30000));
		return !open;
	}
};

int main()
{
	SteamVR awake;
	CHECK(awake.Close() && awake.presses == 1 && awake.Stays());
	SteamVR asleep;
	asleep.known = false;
	CHECK(asleep.Close() && asleep.presses == 1 && asleep.Stays());
	SteamVR busy; // as a game loads
	busy.known = false, busy.takes = ms(7400);
	CHECK(busy.Close() && busy.presses == 1 && busy.Stays());
	SteamVR unheard; // the first press all the same
	unheard.known = false, unheard.binds = ms(4000);
	CHECK(unheard.Close() && unheard.presses == 2 && unheard.Stays());
	SteamVR closed;
	closed.open = false, closed.known = false;
	CHECK(closed.Close() && closed.presses == 0 && !closed.woken && closed.Stays());
	SteamVR player; // the player closes it while the controller wakes
	player.known = false, player.changes = {ms(700)};
	CHECK(player.Close() && player.presses == 0 && player.Stays());
	SteamVR deaf;
	deaf.binds = ms(600000), deaf.known = false;
	CHECK(!deaf.Close() && deaf.presses == q1dash::kPresses && deaf.t < ms(25000));
	SteamVR unwritable;
	unwritable.writable = false;
	CHECK(!unwritable.Close());
	unwritable.known = false;
	CHECK(!unwritable.Close());
	printf("the dashboard: closed\n");
	return 0;
}
