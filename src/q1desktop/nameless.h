// nameless.h: which windows wait before they get a panel in VR (test_app_frames.cpp)
//
// Steam and Proton open windows without a name or a class for some 2 s as they start. Each had a panel of its own at once: black, without an icon, in
// front of whoever looked. A window without a name gets its panel when it has one, or when it has been there for 3 s.
// Another of Wine's stays as long as the game does, 1 x 1 pixel and see-through: its panel was the second, black window beside a game's (Terraria,
// 2026-12-30). A window with nothing to show gets none, until it grows.
#pragma once

#include <map>

inline bool NothingToShow(int w, int h, bool overrideRedirect) { return overrideRedirect && (w <= 1 || h <= 1); }

template <class Id> class Nameless
{
public:
	static constexpr double kWait = 3; // s

	//! Whether this window waits
	bool Waits(Id w, bool named, double now)
	{
		auto it = since.find(w);
		if (named || (it != since.end() && now - it->second >= kWait)) {
			if (it != since.end())
				since.erase(it);
			return false;
		}
		if (it == since.end())
			since[w] = now;
		return true;
	}
	void Gone(Id w) { since.erase(w); }
	bool Any() const { return !since.empty(); }

	std::map<Id, double> since;
};
