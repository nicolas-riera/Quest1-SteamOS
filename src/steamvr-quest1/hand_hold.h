// Whether a controller that lies still is held in a hand, for the switch between controllers and hands
// (controllers_update.cpp). Nothing here but the decision: tested by test_hand_hold.cpp.
#pragma once

namespace q1hand
{

//! A hand seen at a controller: its palm this close to where the controller was put down.
constexpr double kAtControllerM = 0.12;
//! ... for this long, with holes of up to kHoldGapS in the hand's tracking (a hand around a controller is often lost).
constexpr double kHoldS = 0.4, kHoldGapS = 0.25;
//! A controller awake that no camera has seen yet: held still this long before it counts as put down.
constexpr double kUnseenQuietS = 10.0;

//! 2026-12-23 (user): the controllers still and nothing on them touched, but a hand on one of them: it must stay with the
//! controllers (the Windows Mixed Reality ones have no touch sensors, so holding one still looked like putting it down).
//! The hands are only seen once their mode began, so this ends the try: true when the hand is holding the controller.
//! A hand that became the device already does not count: it may work above a controller on the table.
class HeldStill
{
	double since = 0, last = -10;

public:
	void Reset() { since = 0, last = -10; }
	bool Step(double now, bool handSeen, bool isDevice, double toControllerM)
	{
		if (isDevice || (handSeen && toControllerM > kAtControllerM) || now - last > kHoldGapS)
			since = 0;
		if (isDevice || !handSeen || toControllerM > kAtControllerM)
			return false;
		last = now;
		if (since == 0)
			since = now;
		return now - since >= kHoldS;
	}
};

//! How long a controller must have been quiet to count as put down. 2026-12-23 (user): at the start, one controller and one
//! hand. The controllers were in the hands, not moving, and had not been seen by the cameras yet: with no place known for
//! them, the hand that held one was taken as a hand.
inline double QuietNeeded(bool awake, bool placeKnown, double awakeS, double asleepS)
{
	return !awake ? asleepS : placeKnown ? awakeS : kUnseenQuietS;
}

} // namespace q1hand
