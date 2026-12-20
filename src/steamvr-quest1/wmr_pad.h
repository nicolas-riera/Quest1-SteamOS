// The trackpad of the reference and Samsung WMR controllers as the Touch controller's two buttons, for Steam Link VR
// (docs/wmr-controllers.md, "Steam Link VR").
//
// The PC's driver_vrlink takes no WMR controller: vrlink shows them as Touch controllers, and reads their controls by
// the Touch's paths (src/v4l2shim/quest1_vrlink.c). The G2 has A, B, X and Y; the reference and Samsung controllers have
// a trackpad there. The user, 2026-12-20: the trackpad must give A / B (X / Y on the left), touched and clicked, by where
// the thumb is, the lower half or the upper one, as the Touch's two buttons sit (A below B). So the driver gives those
// controllers the Touch's button components too, from the half of the trackpad the thumb is on.
#pragma once

namespace q1wmrpad {

struct Halves
{
	enum
	{
		NONE,
		LOWER, // A, or X on the left
		UPPER  // B, or Y
	};
	int half = NONE;

	//! y: the trackpad's, +1 at the top (towards the LED ring). The half changes only past the middle by kHysteresis, so a
	//! thumb resting on the middle does not flicker between the two buttons.
	void Update(bool touch, float y)
	{
		if (!touch)
			half = NONE;
		else if (half == NONE)
			half = y < 0 ? LOWER : UPPER;
		else if (half == LOWER && y > kHysteresis)
			half = UPPER;
		else if (half == UPPER && y < -kHysteresis)
			half = LOWER;
	}
	bool Touched(int h) const { return half == h; }
	bool Clicked(int h, bool click) const { return click && half == h; }

	static constexpr float kHysteresis = 0.15f;
};

} // namespace q1wmrpad
