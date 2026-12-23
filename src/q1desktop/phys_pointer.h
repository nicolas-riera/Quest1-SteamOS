// phys_pointer.h: who moves the pointer on an app's overlay, the laser or a real mouse. No X, no SteamVR: test_phys_pointer.cpp.
//
// As gamescope's OpenVR backend on the Steam Frame (3.16.17, src/Backends/OpenVRBackend.cpp, m_bUsingVRMouse): a move of the
// mouse takes the pointer, from where it was; the laser's moves then count for nothing, until it comes onto the overlay again or
// presses. That press only takes the pointer back: it is no click.
#pragma once
#include <algorithm>

struct PhysPointer {
	bool on = false;     // the mouse has the pointer
	double x = 0, y = 0; // where it is, in pixels from the top left
	unsigned swallow = 0; // the laser's button whose release goes with the press that took the pointer back

	//! The mouse moved by (dx, dy) on a w x h screen; (lx, ly): the pointer now, if the laser had it.
	void move(double dx, double dy, int w, int h, int lx, int ly)
	{
		if (!on) {
			on = true;
			x = lx, y = ly;
		}
		x = std::clamp(x + dx, 0.0, w - 1.0);
		y = std::clamp(y + dy, 0.0, h - 1.0);
	}

	//! Whether the laser's move goes to the app.
	bool laser_move() const { return !on; }

	//! Whether the laser's button b goes to the app.
	bool laser_button(unsigned b, bool down)
	{
		if (down && on) {
			on = false;
			swallow = b;
			return false;
		}
		if (!down && swallow == b) {
			swallow = 0;
			return false;
		}
		return true;
	}

	//! The laser came onto the overlay.
	void laser_enter() { on = false; }
};

//! Whole wheel notches out of a wheel's 1/120ths (a fine wheel sends a few at a time).
struct WheelNotches {
	double left = 0;
	int add(double v120)
	{
		if (v120 * left < 0)
			left = 0; // the other way: what was left of a notch is forgotten
		left += v120 / 120;
		int n = (int)left;
		left -= n;
		return n;
	}
};
