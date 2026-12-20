// The ring a frame set goes to (camtap_pick.h)
#include <assert.h>
#include <stdio.h>

#include "camtap_pick.h"

int main(void)
{
	const uint32_t headset[4] = {2, 2, 2, 2}, controller[4] = {3, 3, 3, 3}, hand[4] = {4, 4, 4, 4};
	const uint32_t mixed[4] = {3, 3, 2, 2};
	unsigned f = 99;
	assert(q1cam_pick_ring(headset, 4, 1, 1, &f) == 0 && f == 0);
	assert(q1cam_pick_ring(controller, 4, 1, 1, &f) == 1 && f == 0);
	// nobody wants it: nothing copied
	assert(q1cam_pick_ring(controller, 4, 1, 0, &f) == -1);
	assert(q1cam_pick_ring(headset, 4, 0, 1, &f) == -1);
	// HAND frames (hands mode) go nowhere
	assert(q1cam_pick_ring(hand, 4, 1, 1, &f) == -1);
	// both types in one set: the passthrough first, the controllers' ring when the passthrough is off
	assert(q1cam_pick_ring(mixed, 4, 1, 1, &f) == 0 && f == 2);
	assert(q1cam_pick_ring(mixed, 4, 0, 1, &f) == 1 && f == 0);
	assert(q1cam_pick_ring(headset, 0, 1, 1, &f) == -1);
	// images win over times; a file not touched for more than 3 s, or missing, counts for nothing
	assert(q1cam_want(0, 0) == Q1CAM_WANT_IMAGES);
	assert(q1cam_want(3, -1) == Q1CAM_WANT_IMAGES);
	assert(q1cam_want(-1, 1) == Q1CAM_WANT_TIMES);
	assert(q1cam_want(60, 2) == Q1CAM_WANT_TIMES);
	assert(q1cam_want(-1, 4) == Q1CAM_WANT_NOTHING);
	assert(q1cam_want(-1, -1) == Q1CAM_WANT_NOTHING);
	puts("test_camtap_pick: ok");
	return 0;
}
