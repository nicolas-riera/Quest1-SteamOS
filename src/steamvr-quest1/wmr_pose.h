// Where a WMR controller's grip is on the controller (docs/wmr-controllers.md).
//
// Our tracker (wmr_track.h) gives the pose of the controller's body: OpenXR axes, origin at its IMU. The configuration's
// own origin is the centre of the LED ring (q1wmr_shm.h, ring_pos), and from there Monado's offsets per model: the aim in
// that frame, the grip in the aim's (thaytan's dev-constellation-controller-tracking branch, wmr_controller_og.c /
// wmr_controller_hp.c, BSL-1.0). The reference controller's grip in the aim is the inverse of the immersive-web model's
// POINTING_POSE (35 degrees, 2.6 / 7.9 cm).
#pragma once

#include <cmath>
#ifndef M_PI /* not in strict C++ (MinGW with -std=c++17): the Windows CI */
#define M_PI 3.14159265358979323846
#endif
#include <cstdint>

#include "../q1wmr/q1wmr_shm.h"

namespace q1wmrpose {

struct Q
{
	double w = 1, x = 0, y = 0, z = 0;
};
struct V
{
	double x = 0, y = 0, z = 0;
};
struct Pose
{
	Q r;
	V t;
};

inline Q Mul(const Q &a, const Q &b)
{
	return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
	        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
inline V Rot(const Q &q, const V &v)
{
	const double tx = 2 * (q.y * v.z - q.z * v.y), ty = 2 * (q.z * v.x - q.x * v.z), tz = 2 * (q.x * v.y - q.y * v.x);
	return {v.x + q.w * tx + (q.y * tz - q.z * ty), v.y + q.w * ty + (q.z * tx - q.x * tz),
	        v.z + q.w * tz + (q.x * ty - q.y * tx)};
}
inline Pose Compose(const Pose &a, const Pose &b) // b in a's frame
{
	const V t = Rot(a.r, b.t);
	return {Mul(a.r, b.r), {a.t.x + t.x, a.t.y + t.y, a.t.z + t.z}};
}

// [kind: Q1WMR_KIND_*, q1wmr_shm.h][hand]
static const Pose kAim[Q1WMR_KINDS][2] = {
    {},
    {{{0.994056, 0, 0.108867, 0}, {-0.014322, 0.018838, 0}}, {{0.994056, 0, -0.108867, 0}, {0.014322, 0.018838, 0}}},
    {{{0.971366, -0.076448, -0.017649, 0.224258}, {-0.020508, 0.018774, 0}},
     {{0.971366, -0.076448, 0.017649, -0.224258}, {0.020508, 0.018774, 0}}},
    {{{1, 0, 0, 0}, {0, 0, 0}}, {{1, 0, 0, 0}, {0, 0, 0}}},
};
static const Pose kAimGrip[Q1WMR_KINDS][2] = {
    {},
    {{{0.953717, 0.300706, 0, 0}, {0, -0.026310, 0.078693}}, {{0.953717, 0.300706, 0, 0}, {0, -0.026310, 0.078693}}},
    {{{0.953717, 0.300706, 0, 0}, {0, -0.079738, -0.035449}}, {{0.953717, 0.300706, 0, 0}, {0, -0.079738, -0.035449}}},
    {{{0.953717, 0.300705, 0, 0}, {0.000683, -0.015332, 0.068270}},
     {{0.953717, 0.300705, 0, 0}, {-0.000683, -0.015332, 0.068270}}},
};

//! The grip, which is the render model's origin, in the body's frame. [hand: 0 left, 1 right] ring: the LED ring's centre
//! in that frame.
inline Pose GripInBody(uint32_t kind, int hand, const V &ring)
{
	// The Sense is a Touch controller to SteamVR: the pose wanted is the Touch's raw one, whose aim is 39 degrees down from its
	// -z (openxr_aim in both controllers' render models). Its IMU is in the handle, (-5, -5, 104) mm in that frame. From the
	// LEDs laid on the shell of the PS VR2 app's model, the same for both hands to 2 mm (2026-12-26).
	if (kind == Q1WMR_KIND_SENSE)
		return {{0.923880, 0.382683, 0, 0}, {0.005, 0.0771, -0.0700}};
	return Compose(Compose(Pose{Q{}, ring}, kAim[kind][hand]), kAimGrip[kind][hand]);
}

} // namespace q1wmrpose
