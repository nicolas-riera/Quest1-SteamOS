// quest1_page_ring: whether the half-size level of a panel's texture holds the picture that its full size does (quest1_pagecut.c).
//
// vrcompositor makes the smaller levels when a page hands it another texture: SteamVR's own pages have two and draw into the one that is not
// shown, so a picture never changes once its levels are made. Steam's page is one texture that Steam draws into again and again, without a word to
// vrcompositor: its full size is always right, its levels are those of whenever it was given (traced on the headset, 2026-12-25: no level
// made in 500 passes while the library scrolled). So the level is good for a texture that took the place of another one in the panel, as large, and
// was shown before, and whose levels were made again in between. Anything else is read at its full size.
// No Vulkan in here: test_page_ring.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct q1_page_ring
{
	uint32_t made;  //!< how often its levels were made
	uint32_t shown; //!< ... when it was shown last
	bool seen;      //!< it was shown
	bool good;
};

//! The panel shows this texture; `took`: it took the place of another one of its size, shown until now. Returns whether its levels are good
static inline bool q1_ring_shown(struct q1_page_ring *r, bool took)
{
	if (took)
		r->good = r->seen && r->made != r->shown;
	r->seen = true;
	r->shown = r->made;
	return r->good;
}
