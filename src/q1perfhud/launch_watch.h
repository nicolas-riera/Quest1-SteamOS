// Which game launch ended before its game ever connected to SteamVR (pure logic, tests: test_launch_watch.cpp).
//
// 2026-12-21, user: a game that did not start (Open Brush: Lepton without podman, its process gone after 3 s) stayed in
// the dashboard as running and could not be closed. Steam gives vrserver the launched process's pid, and vrserver only
// forgets the pid of a process that had connected to it: this one never did, so the application stayed "Starting" with a
// dead pid until SteamVR restarted. The pid is steam-launch-wrapper's, which stays as long as the game does.
#pragma once
#include <cstdint>
#include <string>

struct LaunchWatch {
	std::string key; // the application followed, empty: none
	uint32_t pid = 0;
	int dead = 0;

	// One look, twice a second. starting: the application SteamVR says is starting ("" when none);
	// pid_of(key): the pid SteamVR has for it (0: none); alive(pid). True, once: that launch is over, end it.
	template <class PidOf, class Alive>
	bool Step(const std::string &starting, PidOf pid_of, Alive alive)
	{
		if (!starting.empty() && starting != key) {
			key = starting;
			pid = 0;
			dead = 0;
		}
		if (key.empty())
			return false;
		if (pid && alive(pid)) {
			dead = 0;
			return false;
		}
		const uint32_t now = pid_of(key);
		if (now == 0) { // not launched yet, or it had connected and SteamVR saw it end
			pid = 0;
			dead = 0;
			if (starting.empty())
				key.clear();
			return false;
		}
		if (now != pid) { // another process took the application over (the game itself, once connected)
			pid = now;
			dead = 0;
		}
		// twice in a row: SteamVR clears a game that had connected by itself, a moment after its process ended
		if (alive(pid) || ++dead < 2)
			return false;
		key.clear();
		return true;
	}
};
