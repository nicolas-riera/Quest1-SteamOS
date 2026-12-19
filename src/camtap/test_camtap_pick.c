// The ring a frame set goes to (camtap_pick.h)
#include <assert.h>
#include <stdio.h>

#include "camtap_hold.h"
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
	// a CONTROLLER frame set captured at t waits until every awake WMR controller's IMU is past t + 6 ms, 25 ms at most
	const int64_t t = 10000000000ll, now = t + 12000000;
	int64_t imu[2] = {t - 5000000, t + 7000000}; // the left one 5 ms behind the capture: wait
	assert(q1cam_hold(t, imu, 2, now, 0));
	assert(!q1cam_hold(t, imu, 2, now, Q1CAM_HOLD_MAX_NS)); // but not past the limit
	imu[0] = t + 5000000; // 5 ms past: within the margin, still waits
	assert(q1cam_hold(t, imu, 2, now, 0));
	imu[0] = t + Q1CAM_HOLD_MARGIN_NS;
	assert(!q1cam_hold(t, imu, 2, now, 0));
	imu[0] = 0; // asleep or gone: not waited for
	assert(!q1cam_hold(t, imu, 2, now, 0));
	imu[0] = now - Q1CAM_HOLD_STALE_NS; // no sample for 200 ms: not waited for
	assert(!q1cam_hold(t, imu, 2, now, 0));
	int64_t none[2] = {0, 0}; // no WMR controller (Touch controllers): never held
	assert(!q1cam_hold(t, none, 2, now, 0));
	puts("test_camtap_pick: ok");
	return 0;
}
