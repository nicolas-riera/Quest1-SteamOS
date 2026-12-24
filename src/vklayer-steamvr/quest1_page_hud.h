// quest1_page_hud: whether a head-locked overlay is in the way of a panel that Monado reads itself (quest1_pagecut.c). No Vulkan in here:
// test_page_hud.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdbool.h>

//! How far the head can turn between a frame's render and the panels, in parts of the eye's buffer (~4 degrees): the overlay stays with the
//! head, the panel does not
#define Q1_HUD_TURN 0.04f

//! hud, page: u0, v0, u1, v1 of the eye's buffer; an empty one (u1 <= u0) is over nothing.
static inline bool q1_hud_over_page(const float hud[4], const float page[4])
{
	const float m = Q1_HUD_TURN;
	return hud[2] > hud[0] && hud[3] > hud[1] && page[2] > page[0] && page[3] > page[1] && hud[0] - m < page[2] && hud[2] + m > page[0] &&
	       hud[1] - m < page[3] && hud[3] + m > page[1];
}
