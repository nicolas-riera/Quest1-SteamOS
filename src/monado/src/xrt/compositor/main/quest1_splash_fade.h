// quest1_splash_fade.h: the fade between the boot animation's last frame (the Steam logo) and SteamVR's first picture.
// Used by q1splash (src/q1splash), which darkens the logo, and by Monado, which brightens what comes after it.
//
// Until 2026-12-25 vrcompositor's own fade at a change of refresh rate happened to come at that moment: the panels go from 72 to 90 Hz 0.3 s after
// Monado takes them over. Told not to fade there any more (85e3e78e, for the Quest games' sake), it left a cut (issue #257). This one is ours: at any
// rate, and at the start alone.
//
// Monado makes Q1_FADE_FILE when SteamVR has a picture to show, and waits; q1splash shows the logo darker at each vsync, to black, and unlinks it.
// Then Monado takes the panels and lets the brightness come up. No q1splash there any more, or an older one: Monado goes on after Q1_FADE_WAIT_MS.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define Q1_FADE_FILE "/run/quest1-splash-fade"
#define Q1_FADE_OUT_FRAMES 18  //!< q1splash's, at the boot's 72 Hz: a quarter of a second
#define Q1_FADE_IN_NS 400000000
#define Q1_FADE_WAIT_MS 600    //!< q1splash looks every 20 ms

//! 0 to 1 as x goes from 0 to 1, slow at both ends; of the encoded values (sRGB, or the panels' colour gains), so even to the eye
static inline float
q1_fade(float x)
{
	return x <= 0 ? 0 : x >= 1 ? 1 : x * x * (3 - 2 * x);
}

//! Black for longer, `ns` after the takeover? The panels flash white, whatever is on them but black, when their rate changes (worn, 2026-12-21 and
//! 2026-12-26), and SteamVR's is asked for with its first pictures: 72 to 90 Hz took 0.25 to 0.36 s. hz: what they run at, measured; want: what is
//! asked for, 0 until SteamVR's first picture, each of which says its rate. Until 2026-12-27 that 0 was taken for "nothing to wait for": the
//! brightness came up after 0.1 s and the rate changed in the middle of it, white. Not beyond Q1_FADE_DARK_MAX_NS: a rate may not come (seen: 3.2 s,
//! asked for three times).
#define Q1_FADE_DARK_NS 100000000
#define Q1_FADE_DARK_MAX_NS 4000000000
static inline bool
q1_fade_dark(int64_t ns, uint32_t hz, uint32_t want)
{
	const uint32_t off = hz > want ? hz - want : want - hz;
	return ns < Q1_FADE_DARK_NS || ((want == 0 || off > 1) && ns < Q1_FADE_DARK_MAX_NS);
}

//! What the panels' gains are multiplied by, `ns` after Monado took them over from the logo
static inline float
q1_fade_in(int64_t ns)
{
	return q1_fade((float)ns / (float)Q1_FADE_IN_NS);
}

//! A pixel of the logo (RGBA, 8 bits each) in frame i of Q1_FADE_OUT_FRAMES, 1 to that: the last one is black. m: q1_fade_out_gain(i)
static inline uint32_t
q1_fade_out_gain(int i)
{
	return (uint32_t)(256 * (1 - q1_fade((float)i / Q1_FADE_OUT_FRAMES)) + 0.5f);
}

static inline uint32_t
q1_fade_pixel(uint32_t p, uint32_t m)
{
	return 0xff000000 | (((p & 0xff00ff) * m >> 8) & 0xff00ff) | (((p & 0xff00) * m >> 8) & 0xff00);
}
