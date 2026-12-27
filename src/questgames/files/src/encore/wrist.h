// wrist.h: which way a tracked hand's wrist points (patches/47-wrist.patch, docs/quest-games.md).
//
// A Quest's wrist joint points at the knuckle of the middle finger, its back along the back of the hand. SteamVR makes the wrist from its own hand
// skeleton, whose wrist points 17 degrees nearer the thumb and 12 out of the hand's plane, while every finger joint is right to 0.2 degree. Meta's older hand
// skeleton has no bone in the palm for the index, middle and ring fingers, so OVRPlugin turns those three by what the wrist is off: worn,
// 2026-12-27, Hand Physics Lab, "three of my fingers are too near the thumb". The three knuckles are one rigid piece with the wrist, however
// the fingers bend, and say how it should lie. A runtime whose wrist is right already gets it back as it was, to 2 degrees.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>
#include <optional>

namespace encore {
struct Axis { float x, y, z; };
struct Turn { float x, y, z, w; };

// The wrist's orientation, as OpenXR has it (-Z towards the fingers, +Y out of the back of the hand); nothing when the joints lie on a line.
inline std::optional<Turn> wrist_turn(bool left, Axis wrist, Axis index, Axis middle, Axis ring) {
  const auto sub = [](Axis a, Axis b) { return Axis{a.x - b.x, a.y - b.y, a.z - b.z}; };
  const auto dot = [](Axis a, Axis b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
  const auto cross = [](Axis a, Axis b) { return Axis{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
  const auto unit = [&](Axis& a) {
    const float l = std::sqrt(dot(a, a));
    if (!(l > 0.005f)) return false;
    a = {a.x / l, a.y / l, a.z / l};
    return true;
  };
  Axis z = sub(wrist, middle);  // the fingers are at -Z
  Axis x = left ? sub(index, ring) : sub(ring, index);  // +X is to the right with the palm down: a left hand's thumb, a right hand's little finger
  if (!unit(z)) return std::nullopt;
  const float along = dot(x, z);
  x = {x.x - along * z.x, x.y - along * z.y, x.z - along * z.z};
  if (!unit(x)) return std::nullopt;
  const Axis y = cross(z, x);
  // from the rotation matrix whose columns are x, y, z
  const float trace = x.x + y.y + z.z;
  Turn q{};
  if (trace > 0) {
    const float s = std::sqrt(trace + 1) * 2;
    q = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, s / 4};
  } else if (x.x > y.y && x.x > z.z) {
    const float s = std::sqrt(1 + x.x - y.y - z.z) * 2;
    q = {s / 4, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
  } else if (y.y > z.z) {
    const float s = std::sqrt(1 + y.y - x.x - z.z) * 2;
    q = {(y.x + x.y) / s, s / 4, (z.y + y.z) / s, (z.x - x.z) / s};
  } else {
    const float s = std::sqrt(1 + z.z - x.x - y.y) * 2;
    q = {(z.x + x.z) / s, (z.y + y.z) / s, s / 4, (x.y - y.x) / s};
  }
  return q;
}

// The 26 joints of XR_EXT_hand_tracking as a runtime gave them: the wrist (1) turned by its knuckles (7, 12, 17), where all four are seen.
template <class Joint>
void straighten_wrist(bool left, Joint* joints, unsigned position_valid) {
  const auto at = [&](int j) { return Axis{joints[j].pose.position.x, joints[j].pose.position.y, joints[j].pose.position.z}; };
  for (int j : {1, 7, 12, 17})
    if ((joints[j].locationFlags & position_valid) == 0) return;
  if (const auto q = wrist_turn(left, at(1), at(7), at(12), at(17))) {
    auto& to = joints[1].pose.orientation;
    to.x = q->x, to.y = q->y, to.z = q->z, to.w = q->w;
  }
}
}  // namespace encore
