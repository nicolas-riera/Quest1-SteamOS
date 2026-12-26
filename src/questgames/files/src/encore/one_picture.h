// one_picture.h: pictures over the whole view are one for SteamVR (patches/33-one-picture.patch, docs/quest-games.md).
//
// A game of VrApi may lay a second picture over the first, as large as the view, and give each a colour scale: a fade, or Phantom: Covert Ops, which hands
// over its scene at half its brightness, to be doubled, with its menus in another picture above (2026-12-26). SteamVR's OpenXR has no colour scale, so
// the engine drew the one that has it by itself and gave SteamVR a translucent panel before each eye. All that SteamVR and Monado put on the panels
// then went through it, at every frame of the panels: Monado's warp took 8 to 10 ms of the GPU instead of 2.3, vrcompositor had 25 frames a second, and
// Phantom, with what was left of the GPU, 3. In that state it loaded, and never got out of it.
//
// So with such a picture in a frame all of them are drawn in one, once for each of the game's frames, and SteamVR is given one picture for the eyes, as
// from any game. One that is wholly transparent, a fade between two, is not drawn at all.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace encore {
constexpr std::int32_t kPicture = 1;  // VRAPI_LAYER_TYPE_PROJECTION2
// ovrFrameLayerBlend: 0 nothing, 1 all, 2 the source's alpha, 5 one less it
template <class Header>
bool coloured(const Header& h) {
  const auto& c = h.color_scale;
  return c.x != 1 || c.y != 1 || c.z != 1 || c.w != 1 || (h.src_blend == 5 && h.dst_blend == 2);
}
// Nothing of it can show: its alpha is scaled to nothing, and so is its colour where that is added as it is.
template <class Header>
bool unseen(const Header& h) {
  const auto& c = h.color_scale;
  if (h.type != kPicture || h.dst_blend != 5 || c.w != 0) return false;
  return h.src_blend == 2 || (h.src_blend == 1 && c.x == 0 && c.y == 0 && c.z == 0);
}
// Whether the frame has a picture for the eyes that no layer of SteamVR's can show, besides others.
template <class Header>
bool one_picture(const Header* const* layers, std::uint32_t count) {
  std::uint32_t pictures = 0;
  bool one = false;
  for (std::uint32_t i = 0; i < count; ++i) {
    const auto* h = layers[i];
    if (!h || h->type != kPicture || unseen(*h)) continue;
    ++pictures;
    one = one || coloured(*h);
  }
  return one && pictures > 1;
}
}  // namespace encore
