// dash_close.h: the dashboard is closed by one press of the system button that is sure to be heard (vrdash close; docs/quest-games.md, "A game
// started right after another").
//
// While a game loads (all measured on the headset, 2026-12-27):
// - SteamVR learns of a controller at its first press when none was awake, the player's hands alone or a gamepad being used. A press of
//   0.2 s was over before the controller's bindings were there: nothing happened, and the dashboard stayed over the game.
// - The dashboard answers a press after 2 to 7 s. The button opens as well as it closes: a second press made after 1.5 s opened it again.
// So the controller comes first, then a press, and another one only when that one had more time than any took.
#pragma once
#include <chrono>

namespace q1dash {

constexpr std::chrono::milliseconds kWake{3000};   //!< at most, until SteamVR has the controller
constexpr std::chrono::milliseconds kSettle{1500}; //!< ... and its bindings
constexpr std::chrono::milliseconds kAnswer{9000};
constexpr int kPresses = 2;

//! Whether the dashboard is closed at the end. The caller's: is_open(), awake() (SteamVR has the controller), wake() and press() (false: it
//! cannot be done), wait(milliseconds), now() (a time_point).
template <class IsOpen, class Awake, class Wake, class Press, class Wait, class Now>
bool Close(IsOpen is_open, Awake awake, Wake wake, Press press, Wait wait, Now now)
{
	constexpr std::chrono::milliseconds look{50};
	if (is_open() && !awake()) {
		if (!wake())
			return false;
		for (const auto until = now() + kWake; !awake() && now() < until;)
			wait(look);
		for (const auto until = now() + kSettle; is_open() && now() < until;)
			wait(look);
	}
	for (int i = 0; i < kPresses && is_open(); i++) {
		if (!press())
			return false;
		for (const auto until = now() + kAnswer; is_open() && now() < until;)
			wait(look);
	}
	return !is_open();
}

} // namespace q1dash
