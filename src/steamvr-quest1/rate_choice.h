// rate_choice.h: the refresh rate chosen, and who may change it (docs/direct-scanout.md, "one choice, one change").
//
// It lives in SteamVR's own setting (steamvr/preferredRefreshRate), which anything may write. On 2026-12-25 it went from 90 to 72 on a headset that
// lay on a table, two minutes after it had been taken off, through SteamVR's settings and by none of our programs; who wrote it was not found. So the
// rule is about the choice, not the writer: a rate is chosen by somebody who wears the headset, or has just taken it off. What is written at
// any other time, and what the panels do not take, is put back to the last choice.
//
// Rates by their names: 72, 90. No SteamVR in here: test_rate_choice.cpp checks it on the PC.
#pragma once
#include <cstdint>

namespace q1rate {

//! A choice counts for that long after the headset was taken off: the page sends a slider's last value a moment later
constexpr double kAfterWorn = 3;

struct Choice
{
	uint32_t chosen = 0; //!< 0: nothing read yet
	double worn = -1;    //!< when the headset was last seen worn

	//! The setting reads `set` (0: no rate the panels take); `takes`: they still take the rate chosen before; `base`: 72.
	//! Returns the rate that belongs there
	uint32_t Read(uint32_t set, bool takes, bool isWorn, double now, uint32_t base)
	{
		if (isWorn)
			worn = now;
		if (chosen && !takes)
			chosen = base; // it did not hold: Monado took it off its list
		if (!chosen) // SteamVR's start: what the last session left
			chosen = set ? set : base;
		else if (set && set != chosen && worn >= 0 && now - worn < kAfterWorn)
			chosen = set;
		return chosen;
	}
};

} // namespace q1rate
