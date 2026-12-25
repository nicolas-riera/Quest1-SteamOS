// test_page_ring.c: when the half-size level of a panel's texture can be read (quest1_page_ring.h). Exits non-zero on a failure.
#include "quest1_page_ring.h"

#include <stdio.h>

int main(void)
{
	int fails = 0;
#define CHECK(c) \
	do \
		if (!(c)) \
			fails++, printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	while (0)
	// SteamVR's settings: two textures in turn, the levels of each made before it is shown
	struct q1_page_ring r[2] = {{0}};
	for (int k = 0; k < 12; k++) {
		r[k & 1].made++;
		const bool good = q1_ring_shown(&r[k & 1], k > 0);
		CHECK(good == (k >= 2)); // from the third picture on
		CHECK(q1_ring_shown(&r[k & 1], false) == good); // the other eye, and the frames after with the same picture
	}
	for (int k = 0; k < 500; k++) // it stands still
		CHECK(q1_ring_shown(&r[1], false));
	// Steam's page: one texture, its levels made when it was given and never again while Steam draws into it
	struct q1_page_ring steam = {0};
	steam.made++;
	for (int k = 0; k < 500; k++)
		CHECK(!q1_ring_shown(&steam, false));
	// closed and opened again, given again: still none
	steam.made++;
	CHECK(!q1_ring_shown(&steam, false));
	// in the place of another panel of its size, and back, with no levels made
	CHECK(!q1_ring_shown(&steam, true));
	// a texture of the ring that comes back with its old levels: its full size until it proves itself again
	CHECK(!q1_ring_shown(&r[0], true));
	r[1].made++;
	CHECK(q1_ring_shown(&r[1], true));
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
