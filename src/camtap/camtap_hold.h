// SPDX-License-Identifier: MIT
// How long a CONTROLLER frame set waits in camtap before Meta's tracking gets it (docs/wmr-controllers.md, "IMU timing").
//
// A WMR controller's IMU samples reach Meta's tracking 9 to 18 ms after they were taken (Bluetooth, 2026-12-19), a
// Touch controller's within a ms or two. Meta's constellation tracker waits 5 ms for the IMU to reach a camera frame's
// time ("Camera is ahead of IMU ... Sleeping vision thread"), then drops the frame ("Cam ahead of IMU ... Ignore this
// pose sample"). The samples were given ~6.7 ms later than they were taken so that few frames were dropped, which put
// the IMU and the cameras that much apart: at speed, "LED Mahalanobis distance p50 too high", "Too large Mahalanobis
// distance" up to 2085, flyaways. Microsoft's fuser is made for late IMU samples instead: it takes inputs up to 1 s late
// (Fuser\MaximumAllowableDelayInFilterInputUs, 1000000 by default in MotionControllerSystem.dll, read 2026-12-19). Meta's
// can't be changed, so the frame set is held here until the IMU of every awake WMR controller has passed its capture time
// (q1wmrhal then gives the samples at the time they were taken): the optical fix comes later, the IMU is on time.
#pragma once
#include <stdint.h>

/* The IMU past the capture by this much. 2 ms left Meta's tracker short of IMU by 1.2 ms (median) to 3.4 ms (p99) for
 * 627 frames in 14 min, some dropped even after its 5 ms wait: the samples come in bursts (2026-12-19, 21:24-21:38). */
#define Q1CAM_HOLD_MARGIN_NS 6000000ll
#define Q1CAM_HOLD_MAX_NS 25000000ll   /* never more: a frame set every 33 ms, the IMU 18 ms late at p90 */
#define Q1CAM_HOLD_STALE_NS 200000000ll /* a controller without a sample for this long is not waited for */

// 1 while the frame set captured at capture_ns should still wait, after waited_ns: newest_ns[i] is the time of WMR
// controller i's newest IMU sample (0: none, asleep or not connected), now_ns the clock now (CLOCK_MONOTONIC).
static inline int q1cam_hold(int64_t capture_ns, const int64_t *newest_ns, int n, int64_t now_ns, int64_t waited_ns)
{
	if (waited_ns >= Q1CAM_HOLD_MAX_NS || capture_ns <= 0)
		return 0;
	for (int i = 0; i < n; i++)
		if (newest_ns[i] > 0 && now_ns - newest_ns[i] < Q1CAM_HOLD_STALE_NS &&
		    newest_ns[i] < capture_ns + Q1CAM_HOLD_MARGIN_NS)
			return 1;
	return 0;
}
