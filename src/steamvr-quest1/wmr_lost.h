// wmr_lost.h: where a WMR controller is shown once the cameras and the IMU no longer place it, as Meta's tracker does for
// the Touch controllers (2026-12-20).
//
// Until then a lost controller was held where it was last placed, in the room (as Windows does; user, 2026-12-18: no arm
// model's guess). Worn (2026-12-20) the user missed Meta's behaviour: "no Meta prediction when it loses the tracking".
// Read in Meta's tracker (libtrackingengines, its controller loss handling; nothing copied): the IMU dead-reckons the
// position for a time that depends on how many camera fixes came before and on the speed (0.2 s when slow), then the
// position comes from its 3DoF pipeline, a "3dof fallback pose": the IMU's orientation on a body model.
//
// A first try (same evening) kept the lost controller at a fixed place relative to the head: turning the wrist did not move
// it, "a head lock, not Meta's prediction" (user). Now, from the last placed position and velocity:
//  - it goes on in the direction it was going, slowing down (its velocity fades with kTauS, kMaxTravelM at most), so a
//    controller swung out of view does not stop dead;
//  - and it moves over to an arm model, the one our Touch controllers fall back to when Meta's tracking gives no position
//    (controllers_update.cpp): an elbow beside and below the head, turning with its heading, and a forearm of kForearmM
//    along the controller's pointing direction. Turning or tilting the controller swings it about the elbow, as a hand
//    does; turning round carries it round; a nod does not move it (heading only). It starts where it was lost: the
//    difference to the arm fades with kSettleS, kept in the head's heading so that a turn meanwhile does not drag it.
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
	static constexpr double kSettleS = 0.5;     //!< the difference to the arm model fades by e in this
	static constexpr double kForearmM = 0.30;   //!< as the Touch controllers' arm model
	//! the elbow in the head's heading (x right, y up, -z ahead), right hand; x mirrored on the left
	static constexpr double kElbowX = 0.17, kElbowY = -0.45, kElbowZ = -0.05;

	explicit Lost(bool left = false) : left(left) {}
	void Hand(bool isLeft) { left = isLeft; }

	//! Where the arm model puts the controller: the head at hp turned hr, the controller pointing along fwd (unit, world)
	V3 Arm(const V3 &hp, const M3 &hr, const V3 &fwd) const
	{
		return hp + TurnY(V3(left ? -kElbowX : kElbowX, kElbowY, kElbowZ), Yaw(hr)) + fwd * kForearmM;
	}

	//! lost at t (s), last placed at p moving at v, the head then at hp turned hr (head: false when its pose is not known),
	//! the controller pointing along fwd
	void Start(double t, const V3 &p, const V3 &v, bool head, const V3 &hp, const M3 &hr, const V3 &fwd)
	{
		t0 = t, p0 = p;
		const double reach = v.Norm() * kTauS;
		v0 = reach > kMaxTravelM ? v * (kMaxTravelM / reach) : v;
		haveHead = head;
		if (head) {
			yaw0 = Yaw(hr);
			arm0 = Arm(hp, hr, fwd);
		}
	}
	//! where it is shown at t, the head now at hp turned hr (head: known), the controller pointing along fwd
	V3 At(double t, bool head, const V3 &hp, const M3 &hr, const V3 &fwd) const
	{
		const double dt = std::max(0.0, t - t0);
		const V3 p = p0 + v0 * (kTauS * (1 - exp(-dt / kTauS)));
		if (!haveHead || !head)
			return p;
		const double yaw = Yaw(hr);
		return Arm(hp, hr, fwd) + TurnY(p - arm0, yaw - yaw0) * exp(-dt / kSettleS);
	}

private:
	bool left;
	double t0 = 0, yaw0 = 0;
	V3 p0, v0, arm0;
	bool haveHead = false;
};

} // namespace q1wmrlost
