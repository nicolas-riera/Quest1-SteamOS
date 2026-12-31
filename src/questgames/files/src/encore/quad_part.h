// quad_part.h: the panel that a game's drawn layers are shown on, before one eye (patches/62-one-picture-an-eye.patch, docs/quest-games.md).
//
// What SteamVR has no layer for is drawn by the engine, as each eye sees it, and shown on a quad before that eye. Two faults of it (2026-12-29):
// - both quads took their picture from one chain, the left eye's in its first layer and the right eye's in its second. SteamVR shows a quad
//   the first layer whatever imageArrayIndex says (checked with a program of our own: a red layer and a green one, both eyes saw red). So the
//   right eye had the left one's picture over its own view, whose middle is elsewhere: Phantom: Covert Ops' texts far too much to the side.
//   Each eye has a chain of its own now;
// - the quads were as large as the view, for a line of text too. Everything below then goes through two translucent panels over the whole
//   view, at every frame of the panels (one_picture.h has what that costs). They are as large as what is drawn on them now.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace encore {
// Pixels of the eye's picture, from its top left; empty at first.
struct Part {
  std::int32_t x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
  void add(std::int32_t x, std::int32_t y, std::uint32_t width, std::uint32_t height) {
    if (!width || !height) return;
    x0 = std::min(x0, x), y0 = std::min(y0, y);
    x1 = std::max(x1, x + std::int32_t(width)), y1 = std::max(y1, y + std::int32_t(height));
  }
  // Inside the picture, with two clear pixels around for the filter; never empty: SteamVR refuses such a quad, and the frame with it.
  Part within(std::int32_t width, std::int32_t height) const {
    if (x0 >= x1 || y0 >= y1) return {0, 0, std::min(8, width), std::min(8, height)};
    Part p{std::clamp(x0 - 2, 0, width - 1), std::clamp(y0 - 2, 0, height - 1), 0, 0};
    p.x1 = std::clamp(x1 + 2, p.x0 + 1, width), p.y1 = std::clamp(y1 + 2, p.y0 + 1, height);
    return p;
  }
};
// Where that part lies on the plane one metre before the eye, whose view reaches from the tangents `left` to `right` and `down` to `up`.
struct Plane {
  float x, y, width, height;  // its middle, its size
};
inline Plane plane_of(const Part& p, std::int32_t width, std::int32_t height, float left, float right, float up, float down) {
  const float w = (right - left) / float(width), h = (up - down) / float(height);
  return {left + w * float(p.x0 + p.x1) / 2, up - h * float(p.y0 + p.y1) / 2, w * float(p.x1 - p.x0), h * float(p.y1 - p.y0)};
}
}  // namespace encore
