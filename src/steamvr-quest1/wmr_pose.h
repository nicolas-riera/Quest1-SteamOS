// Where a WMR controller's grip is on the pose Meta's tracking gives for it (docs/wmr-controllers.md).
//
// Meta's tracker follows the controller as if it were the Touch controller of that hand (src/q1track/q1wmrhal.c) and
// reports the pose of a Touch controller's handle, not of the LED model it was given. The step from there to the WMR
// controller's own frame (its configuration's, centred on the LED ring, which its LEDs were then given in) was
// measured on 2026-12-19 on a left reference controller, Meta's pose against the one our former LED tracker found in
// the same frames: 11.1 degrees about x, 9 mm towards the thumb's side, 5 mm up, 9 mm forward; the right hand is its
// mirror image (not measured).
// Then Monado's offsets per model: the aim in that frame, the grip in the aim's (thaytan's
// dev-constellation-controller-tracking branch, wmr_controller_og.c / wmr_controller_hp.c, BSL-1.0). The reference
// controller's grip in the aim is the inverse of the immersive-web model's POINTING_POSE (35 degrees, 2.6 / 7.9 cm).
#pragma once

#include <cmath>
#ifndef M_PI /* not in strict C++ (MinGW with -std=c++17): the Windows CI */
#define M_PI 3.14159265358979323846
#endif
#include <cstdint>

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

//! The controller's own frame in Meta's pose. [hand: 0 left, 1 right]
inline Pose BodyInMeta(int hand)
{
	const double a = 11.1 * M_PI / 180;
	return {{cos(a / 2), sin(a / 2), 0, 0}, {hand ? 0.0088 : -0.0088, 0.0049, -0.0091}};
}

// [kind: Q1WMR_KIND_*, q1wmr_shm.h][hand]
static const Pose kAim[4][2] = {
    {},
    {{{0.994056, 0, 0.108867, 0}, {-0.014322, 0.018838, 0}}, {{0.994056, 0, -0.108867, 0}, {0.014322, 0.018838, 0}}},
    {{{0.971366, -0.076448, -0.017649, 0.224258}, {-0.020508, 0.018774, 0}},
     {{0.971366, -0.076448, 0.017649, -0.224258}, {0.020508, 0.018774, 0}}},
    {{{1, 0, 0, 0}, {0, 0, 0}}, {{1, 0, 0, 0}, {0, 0, 0}}},
};
static const Pose kAimGrip[4][2] = {
    {},
    {{{0.953717, 0.300706, 0, 0}, {0, -0.026310, 0.078693}}, {{0.953717, 0.300706, 0, 0}, {0, -0.026310, 0.078693}}},
    {{{0.953717, 0.300706, 0, 0}, {0, -0.079738, -0.035449}}, {{0.953717, 0.300706, 0, 0}, {0, -0.079738, -0.035449}}},
    {{{0.953717, 0.300705, 0, 0}, {0.000683, -0.015332, 0.068270}},
     {{0.953717, 0.300705, 0, 0}, {-0.000683, -0.015332, 0.068270}}},
};

//! The centre of the LED ring, the origin of the controller's configuration (and of Monado's offsets), in Meta's pose.
//! Meta's tracker is given the LEDs around the IMU (src/q1track/q1wmrhal.h); ring: the ring's centre in that frame
//! (q1wmr_shm.h, ring_pos).
inline Pose RingInMeta(int hand, const V &ring)
{
	return Compose(BodyInMeta(hand), Pose{Q{}, ring});
}

//! The grip, which is the render model's origin, in Meta's pose
inline Pose GripInMeta(uint32_t kind, int hand, const V &ring)
{
	return Compose(Compose(RingInMeta(hand, ring), kAim[kind][hand]), kAimGrip[kind][hand]);
}

} // namespace q1wmrpose
