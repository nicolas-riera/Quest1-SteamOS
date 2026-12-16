// The room view button drives two states of vrcompositor (2.19.3), and which one shows depends on what is on screen:
//  - with a scene app shown: a byte of the system layer, off at each app's start;
//  - with SteamVR's grid shown, the headset's or the streaming PC's: camera.enableConstructRoomView, a saved setting.
// So a room view turned on in the grid came back by itself each time the game froze long enough for the grid to show, and
// a toggle made during the freeze was undone by the game's return (issue #9, worn on 2026-12-16).
//
// The rule here: a grid that comes back over a scene app shows what the app showed, a toggle made there goes with the app
// when it returns, and the grid gets its own setting back once the app has ended. The decision alone, without SteamVR
// (tested by test_roomview_sync.cpp); ptprovider.cpp reads the states and sends the orders.
#pragma once

namespace roomview
{
//! A grid shown for longer than this is not a freeze but a game left: what is toggled there stays the grid's.
constexpr double kFreezeMaxS = 30.0;
//! Orders are repeated (a message to vrcompositor can be lost or arrive as the picture changes), then given up.
constexpr double kRetryS = 0.25;
constexpr int kMaxTries = 20;

struct State
{
	bool app = false;   //!< a scene app runs (Steam Link VR is one)
	bool shown = false; //!< its picture shows; on a stream, the PC's app's too. False = a grid shows
	bool grid = false;  //!< the grid's room view (camera.enableConstructRoomView)
	bool scene = false; //!< the scene apps' room view
};

struct Order
{
	enum What { None, SetGrid, SetScene } what = None;
	bool on = false;
};

struct Sync
{
	int saved = -1;          //!< the grid's own setting, to put back when the app ends (-1: no freeze seen)
	bool wasShown = false;   //!< the app's picture has shown since it started
	bool inGrid = false;     //!< the grid came back over the app
	bool matched = false;    //!< and shows the app's state since: a difference now is the user's toggle
	double gridSinceS = 0, lastOrderS = -1e9;
	int tries = 0;

	Order Update(const State &s, double now)
	{
		if (!s.app) {
			if (inGrid || wasShown)
				tries = 0;
			wasShown = inGrid = matched = false;
			if (saved < 0)
				return {};
			if (s.grid == (saved != 0) || tries >= kMaxTries) {
				saved = -1;
				tries = 0;
				return {};
			}
			return Send(Order::SetGrid, saved != 0, now);
		}
		if (s.shown) {
			if (inGrid && matched && now - gridSinceS < kFreezeMaxS && s.grid != s.scene) {
				if (tries < kMaxTries)
					return Send(Order::SetScene, s.grid, now);
			}
			wasShown = true;
			inGrid = matched = false;
			tries = 0;
			return {};
		}
		if (!wasShown)
			return {}; // the app starts: the grid is still the grid's
		if (!inGrid) {
			inGrid = true;
			gridSinceS = now;
			tries = 0;
		}
		if (saved < 0)
			saved = s.grid;
		if (matched) { // the user's from here on
			if (now - gridSinceS >= kFreezeMaxS && s.grid != s.scene)
				saved = s.grid;
			return {};
		}
		if (s.grid == s.scene || tries >= kMaxTries) {
			matched = s.grid == s.scene;
			tries = 0;
			if (!matched)
				wasShown = false; // not obeyed: left alone until the app's picture shows again
			return {};
		}
		return Send(Order::SetGrid, s.scene, now);
	}

private:
	Order Send(Order::What what, bool on, double now)
	{
		if (now - lastOrderS < kRetryS && tries > 0)
			return {};
		lastOrderS = now;
		tries++;
		return {what, on};
	}
};
} // namespace roomview
