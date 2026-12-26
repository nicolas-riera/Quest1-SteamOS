// pull.h: a page scrolled by the wheel or by pulling it (test_model.cpp).
#pragma once
#include <algorithm>
#include <cmath>

//! Which page the view's scroll is of: the library keeps its place while another page is shown, any other starts at its top.
struct Places {
	int page = -1;
	double library = 0;
	double turn(int to, int library_page, double scroll)
	{
		if (to == page)
			return scroll;
		if (page == library_page)
			library = scroll;
		page = to;
		return to == library_page ? library : 0;
	}
};

//! The wheel (or a controller's stick) by `by` pixels. On a page that does not scroll the library keeps its place.
inline double wheel(double now, double by, double most) { return most > 0 ? std::clamp(now + by, 0.0, most) : now; }

//! The stick reaches this window as the wheel does, a notch at a time (q1apps turns SteamVR's discrete scroll events into X's
//! buttons 4 and 5): drawn where each notch put it, the page jumped 90 pixels and stood until the next (#219). It now goes
//! there over time, as a spring that does not swing: the speed has no step, a notch during the move only moves the goal, and
//! where the page is depends on the time passed, not on how many frames could be drawn.
struct Glide {
	static constexpr double Stiff = 16; // per second: nine tenths of one notch in a quarter of a second
	double to = 0, speed = 0;
	bool on = false; // false: nothing moves, and nothing wakes the program for it
	void push(double at, double by, double most)
	{
		if (most <= 0)
			return; // a page that does not scroll leaves the library's place alone
		to = wheel(on ? to : at, by, most);
		on = to != at;
		if (!on)
			speed = 0;
	}
	void stop() { on = false, speed = 0; }
	//! Where the page is `dt` seconds after it was at `at`.
	double step(double at, double dt)
	{
		if (!on)
			return at;
		const double x = at - to, c = speed + Stiff * x, e = std::exp(-Stiff * dt), next = (x + c * dt) * e;
		speed = (speed - Stiff * c * dt) * e;
		if (next * x < 0 || (std::abs(next) < .5 && std::abs(speed) < 20)) { // there
			stop();
			return to;
		}
		return to + next;
	}
};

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
		if (most <= 0) // a page that does not scroll leaves the library's place alone
			return now;
		return std::clamp(scroll + from - y, 0.0, most);
	}
	//! True when it was a press, not a pull.
	bool release() { const bool press = held && !moved; held = false; return press; }
};
