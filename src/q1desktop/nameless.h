// nameless.h: which windows wait before they get a panel in VR (test_app_frames.cpp)
//
// Steam and Proton open windows without a name or a class for some 2 s as they start. Each had a panel of its own at once: black, without an icon, in
// front of whoever looked. A window without a name gets its panel when it has one, or when it has been there for 3 s.
// Another of Wine's stays as long as the game does, 1 x 1 pixel and see-through: its panel was the second, black window beside a game's (Terraria,
// 2026-12-30). A window with nothing to show gets none, until it grows.
#pragma once

#include <map>

inline bool NothingToShow(int w, int h, bool overrideRedirect) { return overrideRedirect && (w <= 1 || h <= 1); }

//! Window `w` is about to be shown in its group, which has no panel yet. That comes with the group's main window: when that one is gone meanwhile, or has nothing to
//! show, `w` leads the group's other windows from now on. (2026-12-30, by reading: Proton's first window without a name goes after 2 s. A menu, a splash screen
//! or a dialog that was opened meanwhile was in its group, and got no panel for as long as it lived.)
template <class Id, class Wins> void Lead(Wins &wins, Id w)
{
	const Id group = wins[w].group;
	const auto main = wins.find(group);
	if (main != wins.end() && !NothingToShow(main->second.w, main->second.h, main->second.override_redirect))
		return;
	for (auto &e : wins)
		if (e.second.group == group && e.first != group)
			e.second.group = w;
}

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
	//! It is looked at in the next turn, when what came with this event is known: an application that ends takes its windows away one by one
	void Next(Id w, double now) { since.emplace(w, now); }
	bool Any() const { return !since.empty(); }

	std::map<Id, double> since;
};
