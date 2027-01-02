// quest1_games_focus.h: a VR game is told by SteamVR's events that the dashboard took the controllers ("captured") and that it gives them back
// ("released"). Valve's plugin for Unity stops the game's clock at the first and halves its picture. With QUEST1_VR_FOCUS=1 the two are kept in
// order for each part of a game that asks for events:
// - a second "captured" without a "released" between them is left out: the plugin would take the stopped clock for the one to go back to
// - a "released" that did not come (the engine asks for events too, and an event goes to whoever asks first) is made up once SteamVR has said
//   for FOCUS_WAIT seconds that the controllers are the game's
// Seen in Aperture Hand Lab, which stayed black and paused (2026-12-30). No engine is named here.
#ifndef QUEST1_GAMES_FOCUS_H
#define QUEST1_GAMES_FOCUS_H
#include <stdbool.h>
#include <stdint.h>

enum { FOCUS_CAPTURED = 400, FOCUS_RELEASED = 401 };
#define FOCUS_WAIT 1.0
struct focus {
	bool away;    //!< the last thing that this asker was told
	double since; //!< the controllers are the game's again since then; 0: they are not, or not looked at
};

//! An event is about to be handed over: its type, and whom it is about (process and the one before). False: leave it out
static bool focus_event(struct focus *f, uint32_t type, uint32_t process, uint32_t before)
{
	if (type == FOCUS_CAPTURED && !before) {
		if (f->away)
			return false;
		f->away = true, f->since = 0;
	} else if (type == FOCUS_RELEASED && !process) {
		f->away = false;
	}
	return true;
}

//! No event is left. True: this asker is to be told "released"
static bool focus_missed(struct focus *f, bool available, double now)
{
	if (!f->away || !available) {
		f->since = 0;
		return false;
	}
	if (!(f->since > 0))
		f->since = now;
	if (now - f->since < FOCUS_WAIT)
		return false;
	f->away = false, f->since = 0;
	return true;
}
#endif
