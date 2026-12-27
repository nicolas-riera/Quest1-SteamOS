// roomview_dark.h: which of camtap's two rings the room view is drawn from (docs/passthrough.md, "The dark view"): the pictures taken for the head's
// tracking, or, with driver_quest1/passthroughDark, the ones taken for the controllers' LEDs, whose exposure is so short that little else shows.
// These come only while Meta's tracking follows controllers: with the hands in use, or no controller awake, the first ones again.
//
// Pure logic: test_roomview_dark.cpp.
#pragma once

#include <cstdint>

namespace roomview {

constexpr int64_t kDarkGoneNs = 500000000; //!< without a new one for this long there are none (30 a second otherwise)

class Dark
{
public:
	//! At each round. on: the setting; count: the controllers' ring's write_count (0: no ring), images: its newest frame set has pictures.
	bool Use(bool on, uint32_t count, bool images, int64_t now)
	{
		if (!on || !count) {
			known = false;
			return false;
		}
		if (known && count != last && images)
			newAt = now, any = true;
		else if (!known)
			any = false;
		known = true, last = count;
		return any && now - newAt < kDarkGoneNs;
	}

private:
	bool known = false, any = false;
	uint32_t last = 0;
	int64_t newAt = 0;
};

} // namespace roomview
