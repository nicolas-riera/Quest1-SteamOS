// wmr_lost.h: where a WMR controller is shown once the cameras and the IMU no longer place it, as Meta's tracker does for
// the Touch controllers (2026-12-20).
//
// Until then a lost controller was held where it was last placed, in the room (as Windows does; user, 2026-12-18: no arm
// model's guess). Worn (2026-12-20) the user missed Meta's behaviour: "no Meta prediction when it loses the tracking". Read
// in Meta's tracker (its controller loss handling): the IMU dead-reckons it for a time that depends on its speed, then its
// position is a "3dof fallback pose" kept with the body. So here, from the last placed position and velocity:
//  - it goes on in the direction it was going, slowing down (its velocity fades with kTauS, kMaxTravelM at most): a
//    controller swung out of view does not stop dead;
//  - and it keeps its place relative to the head's position and heading (yaw only: nodding does not swing it), so turning
//    round does not leave it behind in the room.
// Its orientation stays the IMU's (wmr.cpp, Shown). Found again, wmr.cpp fades the difference out.
//
// Plain logic: test_wmr_lost.cpp.
#pragma once

#include <algorithm>
#include <cmath>

#include "wmr_optical.h"

namespace q1wmrlost {

using q1opt::M3;
using q1opt::V3;

//! The heading of a rotation about the vertical (y up): the angle about y of its z axis, or of its x axis when z is
//! nearly vertical (looking straight up or down)
inline double Yaw(const M3 &r)
{
	const double zx = r.m[0][2], zz = r.m[2][2], xx = r.m[0][0], xz = r.m[2][0];
	return zx * zx + zz * zz >= xx * xx + xz * xz ? atan2(zx, zz) : atan2(-xz, xx);
}

//! v turned by a about y
inline V3 TurnY(const V3 &v, double a)
{
	const double c = cos(a), s = sin(a);
	return V3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
}

class Lost
{
public:
	static constexpr double kTauS = 0.15;       //!< its velocity fades by e in this
	static constexpr double kMaxTravelM = 0.25; //!< the farthest it goes on

	//! lost at t (s), last placed at p moving at v, the head then at hp turned hr; head: false when its pose is not known
	void Start(double t, const V3 &p, const V3 &v, bool head, const V3 &hp, const M3 &hr)
	{
		t0 = t, p0 = p;
		const double reach = v.Norm() * kTauS;
		v0 = reach > kMaxTravelM ? v * (kMaxTravelM / reach) : v;
		haveHead = head, hp0 = hp, yaw0 = head ? Yaw(hr) : 0;
	}
	//! where it is shown at t, the head now at hp turned hr (head: known)
	V3 At(double t, bool head, const V3 &hp, const M3 &hr) const
	{
		const double dt = std::max(0.0, t - t0);
		const V3 p = p0 + v0 * (kTauS * (1 - exp(-dt / kTauS)));
		if (!haveHead || !head)
			return p;
		return hp + TurnY(p - hp0, Yaw(hr) - yaw0);
	}

private:
	double t0 = 0, yaw0 = 0;
	V3 p0, v0, hp0;
	bool haveHead = false;
};

} // namespace q1wmrlost
