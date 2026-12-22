// pointer_still.h: which of the laser's moves over an app's overlay are worth a mouse move.
//
// 2026-12-22: SteamVR sends a VREvent_MouseMove at every one of its frames while the laser is on the overlay, moved or not,
// and each became an X motion event: with the headset and the controllers lying still, a YouTube page got 48 mouse moves a
// second, all on the same pixel. A page answers each one (hit test, hover styles, its scripts, YouTube's controls shown
// again): 141 % of a core for Chromium against 71 % for the same clip alone, and dropped pictures.
// A hand also trembles by a pixel or two. So a move goes out when it leaves a square of STILL_PX around the last one sent;
// it then goes to the exact place. With a button held (a drag, a selection) every new pixel counts.
#pragma once
#include <cstdlib>

struct PointerStill {
	static constexpr int STILL_PX = 2; // of 1280: 4 mm on the app's panel
	int x = -1, y = -1;                // the last place sent
	unsigned held = 0;                 // buttons down

	//! Whether the pointer goes to (nx, ny); exact: any change counts (a click lands where the laser is)
	bool move(int nx, int ny, bool exact = false)
	{
		int still = held || exact ? 0 : STILL_PX;
		if (x >= 0 && std::abs(nx - x) <= still && std::abs(ny - y) <= still)
			return false;
		x = nx, y = ny;
		return true;
	}

	void button(unsigned b, bool down) { held = down ? held | 1u << b : held & ~(1u << b); }
};
