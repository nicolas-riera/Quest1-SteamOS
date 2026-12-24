// pull.h: a page scrolled by pulling it (test_model.cpp).
#pragma once
#include <algorithm>
#include <cmath>

//! A page held and pulled, as on a phone: past a few pixels it scrolls, and letting go presses nothing.
struct Pull {
	bool held = false, moved = false;
	double from = 0, scroll = 0;
	void press(double y, double now) { held = true, moved = false, from = y, scroll = now; }
	//! The page's new scroll, or what it was.
	double move(double y, double now, double most)
	{
		if (!held || (!moved && std::abs(y - from) < 14)) // a laser is never still
			return now;
		if (!moved)
			moved = true, from = y; // from here on, without a jump
		return std::clamp(scroll + from - y, 0.0, std::max(0.0, most));
	}
	//! True when it was a press, not a pull.
	bool release() { const bool press = held && !moved; held = false; return press; }
};
