// quest1_vrlink_rates.h: the refresh rates Steam Link VR tells the PC (docs/direct-scanout.md, "90 Hz").
//
// vrlink sends the PC the whole list of the headset (Prop_DisplayAvailableFrameRates_Float_Array), and the PC takes from it the
// one its own SteamVR prefers: 90, unless somebody changed it there. The headset's setting would then count for nothing as soon
// as a stream starts. So the PC is told one rate, the one the panels run at.
//
// No vrlink in here: test_vrlink_rates.c.
#pragma once
#include <stdint.h>
#include <string.h>

//! `list` holds `bytes` of floats; `now`: the panels' rate, 0 when it is not known. Returns the bytes left.
static inline uint32_t q1_rates_told(void *list, uint32_t bytes, float now)
{
	const uint32_t n = bytes / sizeof(float);
	if (n < 2 || !(now > 0))
		return bytes;
	float best = 0, off = 1e9f;
	for (uint32_t i = 0; i < n; i++) {
		float v;
		memcpy(&v, (const char *)list + i * sizeof(v), sizeof(v));
		const float d = v > now ? v - now : now - v;
		if (d < off)
			off = d, best = v;
	}
	if (off > 1) // not one of them: nothing is known, all are told
		return bytes;
	memcpy(list, &best, sizeof(best));
	return sizeof(best);
}
