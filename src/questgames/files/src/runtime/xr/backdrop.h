// Black behind a frame that has no picture of its own for the eyes.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A game may show nothing but a panel: QuakeQuest's menu is one cylinder, a loading screen often one quad. The headset's own runtime puts them
// on black. SteamVR takes such a frame, and shows black alone: it draws panels over an application's eyes, and there are none
// (headset, 2026-12-24: 1800 frames of Quake taken, nothing to see). Venture knew it of the layers it draws itself
// (hle/vrapi/drawn_layers.h), which became most of them; SteamVR 2.19.3 takes cylinders, so they are handed over now.
//
// So such a frame gets a projection layer below: a small black picture, drawn once a session.
#pragma once

#include <memory>
#include <vector>

#include "xr/api.h"

namespace venture::xr::backdrop {
// The game's End with the picture below, owning all that `info` points to (and `game`, which the caller's layers point into).
struct Frame {
  std::shared_ptr<const void> game;
  std::vector<const XrCompositionLayerBaseHeader*> layers;
  XrCompositionLayerProjectionView views[2]{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
  XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
};
// nullptr: the frame needs none, or there is no making one. In Session::end, under the session's lock.
std::shared_ptr<const Frame> extend(XrSession, const XrFrameEndInfo&, std::shared_ptr<const void> game);
void reset_session(XrSession);
}  // namespace venture::xr::backdrop
