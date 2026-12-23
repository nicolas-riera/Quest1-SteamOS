// The ring a frame set goes to (camtap_pick.h), how long a CONTROLLER frame set waits for the IMU (camtap_hold.h), and the
// virtual Touch controllers' LEDs drawn into it (q1vtouch_shm.h)
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../q1wmr/q1vtouch_shm.h"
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
	// a CONTROLLER frame set captured at t waits until every stand-in's IMU is past t + 6 ms, 25 ms at most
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
	int64_t none[2] = {0, 0}; // no stand-in (Touch controllers alone): never held
	assert(!q1cam_hold(t, none, 2, now, 0));

	// the stand-ins: on while the driver writes; the set of a capture within 3 ms
	static struct q1vtouch_shm v;
	memset(&v, 0, sizeof(v));
	v.magic = Q1VTOUCH_MAGIC, v.version = Q1VTOUCH_VERSION, v.update_ns = now - 1000000, v.on[1] = 1;
	assert(!q1vtouch_on(&v, 0, now) && q1vtouch_on(&v, 1, now) && !q1vtouch_on(&v, 2, now) && !q1vtouch_on(NULL, 1, now));
	assert(!q1vtouch_on(&v, 1, now + Q1VTOUCH_STALE_NS)); // the driver stopped writing
	v.version = 0;
	assert(!q1vtouch_on(&v, 1, now));
	v.version = Q1VTOUCH_VERSION;
	// a copy of the header: none while the driver is in its write (seq odd); a failed copy keeps the last decision for as
	// long as a writer may be silent, not after, and not without a good copy before it (2026-12-20: the stand-ins went
	// off and on every few seconds)
	static struct q1vtouch_shm head;
	memset(&head, 0, sizeof(head));
	v.seq = 4;
	assert(q1vtouch_read_head(&v, &head, 4) && q1vtouch_on(&head, 1, now) && head.update_ns == v.update_ns);
	v.seq = 5;
	memset(&head, 0, sizeof(head));
	assert(!q1vtouch_read_head(&v, &head, 4) && !head.magic);
	v.seq = 6;
	assert(q1vtouch_keep(0, now, now - 1000000) && !q1vtouch_keep(1, now, now - 1000000));
	assert(!q1vtouch_keep(0, now, now - Q1VTOUCH_STALE_NS) && !q1vtouch_keep(0, now, 0));
	v.set[0].capture_ns = t, v.set[1].capture_ns = t + 33333333, v.set[2].capture_ns = 0;
	assert(q1vtouch_find(&v, t + 2000000) == &v.set[0]);
	assert(q1vtouch_find(&v, t + 32000000) == &v.set[1]);
	assert(q1vtouch_find(&v, t + 16000000) == NULL); // between two: none
	assert(q1vtouch_find(&v, 0) == NULL);
	// a spot: its peak on its pixel, added to what is there, clamped, nothing far from it, nothing outside the picture
	static uint8_t px[480][640];
	memset(px, 10, sizeof(px));
	struct q1vtouch_set *s0 = &v.set[0];
	s0->count[2] = 3;
	s0->blob[2][0] = (struct q1vtouch_blob){100, 200, 150, 1.0f};
	s0->blob[2][1] = (struct q1vtouch_blob){300, 50, 400, 1.2f};
	s0->blob[2][2] = (struct q1vtouch_blob){-3, 479.5f, 200, 1.0f};
	q1vtouch_draw(s0, 2, &px[0][0], 640, 480, 640);
	assert(px[200][100] == 160 && px[200][101] > 90 && px[200][101] < 110 && px[200][105] == 10);
	assert(px[50][300] == 255);
	assert(px[479][0] > 10 && px[100][400] == 10);
	uint8_t before = px[200][100];
	q1vtouch_draw(s0, 1, &px[0][0], 640, 480, 640); // another camera's: none
	q1vtouch_draw(s0, 7, &px[0][0], 640, 480, 640);
	assert(px[200][100] == before);

	// what they are drawn on: with a real Touch controller on, the camera's picture; without, none of the WMR controller's own LEDs
	static uint8_t cam[480][640], out[480][640];
	memset(cam, 10, sizeof(cam));
	cam[240][320] = 255;
	q1vtouch_base(&out[0][0], &cam[0][0], sizeof(cam), 0);
	assert(out[240][320] == 255 && out[0][0] == 10);
	q1vtouch_base(&out[0][0], &cam[0][0], sizeof(cam), 1);
	assert(out[240][320] == Q1VTOUCH_DARK && out[0][0] == Q1VTOUCH_DARK && out[479][639] == Q1VTOUCH_DARK);
	q1vtouch_draw(NULL, 2, &out[0][0], 640, 480, 640); // out of our sight: nothing for Meta's tracker to follow
	assert(out[240][320] == Q1VTOUCH_DARK);
	puts("test_camtap_pick: ok");
	return 0;
}
