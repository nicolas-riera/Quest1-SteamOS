// wmr_acquire.h: which WMR controller Meta's tracking may look for, when it can't tell them apart (docs/wmr-controllers.md,
// "Left or right").
//
// A Touch controller is found again with an LED model of its own hand; a WMR controller's LEDs all light on every
// exposure and the two hands' layouts are mirror images, so Meta's brute matching, run for a lost controller, may take
// the other controller's LEDs for its own (worn 2026-12-19: a lost left controller settled on the right one and stayed
// there while the right one was lost). Microsoft's driver tells them apart with its fuser's prediction
// (Correspondence\UseFuserErrorForDisambiguation, ControllersVeryCloseDistanceMeters); Meta's can't be told anything.
// What can be done from outside: hide one controller from it for a while (its LEDs at the lowest brightness), so that
// only one set of LEDs is there to match. Its IMU records go on: until 2026-12-20 they were held back too, and the
// controller listed asleep, which reset Meta's 6DoF and attitude filters at every turn (q1wmrhal.c, ids_update_one):
// - both awake and lost for kBothLostS: one hidden, the other one's turn; kTurnS without it found, the other way round;
// - the visible one found: the hidden one back, the visible one tracked (its blobs explained by its prediction);
// - both tracked but their LED rings closer than kTogetherM (the rings are 12 cm wide: one sits on the other's LEDs):
//   the one found last is hidden for kWrongS at least, until the other is tracked.
// Plain logic, no SteamVR: test_wmr_acquire.cpp.
#pragma once

namespace q1wmracq {

constexpr double kBothLostS = 0.5;
constexpr double kTurnS = 3.0;
constexpr double kTogetherM = 0.07;
constexpr double kWrongS = 1.5;

class Acquire
{
public:
	//! now: seconds; awake: connected and not resting; known: Meta's tracking gives its position; dist: between the two
	//! LED rings' centres (m), < 0 when not both known. Returns the hand to hide (0 left, 1 right), -1 for none.
	int Update(double now, const bool awake[2], const bool known[2], double dist)
	{
		for (int h = 0; h < 2; h++)
			knownSince[h] = known[h] ? (knownSince[h] < 0 ? now : knownSince[h]) : -1;
		if (!awake[0] || !awake[1]) {
			hidden = -1, bothLostSince = -1;
			return hidden;
		}
		if (hidden >= 0) {
			const int visible = 1 - hidden;
			if (known[visible] && now >= minUntil) {
				hidden = -1, bothLostSince = -1;
			} else if (!known[visible] && now - since >= kTurnS) {
				next = hidden;
				Hide(visible, now, now);
			}
			return hidden;
		}
		if (known[0] && known[1] && dist >= 0 && dist < kTogetherM) {
			Hide(knownSince[0] > knownSince[1] ? 0 : 1, now, now + kWrongS);
			return hidden;
		}
		if (known[0] || known[1]) {
			bothLostSince = -1;
			return hidden;
		}
		if (bothLostSince < 0)
			bothLostSince = now;
		if (now - bothLostSince >= kBothLostS) {
			Hide(next, now, now);
			next = 1 - next;
		}
		return hidden;
	}
	int Hidden() const { return hidden; }

private:
	void Hide(int h, double now, double until)
	{
		hidden = h, since = now, minUntil = until;
	}
	int hidden = -1, next = 1; // the right one hidden first: the left one is looked for first
	double since = 0, minUntil = 0, bothLostSince = -1, knownSince[2] = {-1, -1};
};

} // namespace q1wmracq
