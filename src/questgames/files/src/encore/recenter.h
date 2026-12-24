// The arithmetic of a recenter, apart from the runtime: tests/test_encore.py compiles it alone.
//
// Meta's contract on the Quest: a recenter puts LOCAL and the floor-level space where the head is, in x, z and yaw, and keeps
// the floor's height; STAGE is never moved. SteamVR's recenter is heard of by an event, and the engine then places the game's
// spaces in STAGE itself (xr/reference_spaces.cpp). A pose is anything with .orientation{x,y,z,w} and .position{x,y,z}
// (XrPosef), up is +y and forward -z.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>

namespace encore {

// The heading of an orientation, radians about +y; 0 looking straight up or down.
template <class Q> float heading(const Q& q) {
  const float fx = -2 * (q.x * q.z + q.w * q.y), fz = -(1 - 2 * (q.x * q.x + q.y * q.y));
  return std::atan2(-fx, -fz);
}

// Where a recentered space's origin goes: under the head, turned as it is; at the floor's height for the floor-level space,
// at the head's for LOCAL.
template <class Pose> Pose origin_at_head(const Pose& head, bool floor) {
  const float half = heading(head.orientation) / 2;
  Pose o = head;
  o.orientation.x = 0, o.orientation.y = std::sin(half), o.orientation.z = 0, o.orientation.w = std::cos(half);
  if (floor) o.position.y = 0;
  return o;
}

}  // namespace encore
