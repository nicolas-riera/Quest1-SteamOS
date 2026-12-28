// SPDX-License-Identifier: MIT
// menus_seen.h: whether a page of Steam's or SteamVR's web UIs is wanted on screen. q1-memguard lets those pages stand still beside a PC game while
// none is (src/memguard/q1_menuhold.h), and the keyboard is one of them: a game can ask for it with the dashboard closed. SteamVR tells everybody
// (KeyboardOpened_Global) before the page has done anything, also while it stands still (6 ms after the call, 2026-12-28), so that event wakes them,
// and until the keyboard closes they count as seen: they would be stopped again 15 s later, under the hands of who is typing.
#pragma once

#include <cstdint>

struct MenusSeen {
	// vr::EVREventType's numbers (driver_quest1.cpp compares them), so that the test needs no SDK
	static constexpr uint32_t DashboardActivated = 502, DashboardDeactivated = 503, KeyboardOpened = 1203, KeyboardClosed = 1204;

	bool dashboard = true; // until SteamVR says that it is hidden: nothing is stopped on a guess
	bool keyboard = false;

	//! Whether the event is about them
	bool OnEvent(uint32_t type)
	{
		if (type == DashboardActivated || type == DashboardDeactivated)
			dashboard = type == DashboardActivated;
		else if (type == KeyboardOpened || type == KeyboardClosed)
			keyboard = type == KeyboardOpened;
		else
			return false;
		return true;
	}
	bool Any() const { return dashboard || keyboard; }
};
