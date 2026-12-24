// art.h: which of a game's pictures goes where, and how it is placed: cropped a little, or whole on a dark copy of itself, never
// stretched. Numbers only: test_art.cpp. The kinds are encore-cli's (landscape 16:9, hero about 3:1, square, portrait, logo, icon).
#pragma once
#include <algorithm>
#include <string>
#include <vector>

struct Slot {
	const char *file; // what `encore-app --art` writes, and encore-setup.py gives to Steam
	int w, h;
	std::vector<const char *> from; // the best first
};

//! Steam's places (its sizes: capsule 600x900, header 920x430, hero 1920x620), and ours.
inline const std::vector<Slot> &steam_slots()
{
	static const std::vector<Slot> slots = {
	    {"portrait.jpg", 600, 900, {"portrait", "square", "landscape", "hero"}},
	    {"wide.jpg", 920, 430, {"landscape", "hero", "square", "portrait"}},
	    {"hero.jpg", 1920, 620, {"hero", "landscape", "square", "portrait"}},
	    {"icon.png", 256, 256, {"icon", "square", "landscape", "hero", "portrait"}},
	};
	return slots;
}
inline const std::vector<const char *> &tile_kinds()
{
	static const std::vector<const char *> kinds = {"landscape", "hero", "square", "portrait"};
	return kinds;
}

struct Place {
	double x, y, w, h; // the picture, in the slot's pixels; it may go past the edges
	bool whole;	   // it does not cover the slot: something goes behind
};

//! A picture pw x ph in a slot w x h. Up to a fifth of it may be cut; more would take the title off a cover.
inline Place place(double pw, double ph, double w, double h, double most = .2)
{
	const double cover = std::max(w / pw, h / ph), fit = std::min(w / pw, h / ph);
	const bool whole = 1 - fit / cover > most + 1e-9;
	const double k = whole ? fit : cover;
	return {(w - pw * k) / 2, (h - ph * k) / 2, pw * k, ph * k, whole};
}
