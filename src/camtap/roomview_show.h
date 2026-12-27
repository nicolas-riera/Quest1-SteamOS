// What q1-ptprovider tells vrcompositor of the room view, beside the pictures: the "params" of IVRCameraPassthroughInternal (GetParams/SetParams, vrclient
// 0x1a49d8/0x1a4bf8), 5 bytes at state + 2 of the shared state. On the Steam Frame the driver sets them (passthrough on/off).
//   state[2]  vrcompositor shows the room view while it is set (GetParams(nullptr) returns it; read each frame).
//   state[3]  each eye has its own camera in the 3D room view; without it both take the left eye's.
//   state[4]  which of its two kinds of cameras vrcompositor should use. It compares it with the one it uses at each frame of a shown room view; when
//             they differ it frees every record, lets go of all the pictures it imported, and imports them again ("Late initialization").
//
// The second time it does that with the same pictures, the room is black until SteamVR restarts (2.19.3; docs/passthrough.md, "Black after a sleep").
// Until 2026-12-27 a pause of the cameras for 2 s cleared all three and the next picture set them again: a headset put to sleep with the room view
// shown woke up with a black one. So a pause leaves state[4] alone.
//
// No SteamVR in here: test_roomview_show.cpp plays its part.
#pragma once

#include <cstdint>

namespace roomview
{
//! A picture is in place: the room view may show.
inline void Show(uint8_t *state) { state[2] = state[3] = state[4] = 1; }

//! No pictures for now (the cameras stopped, the headset sleeps): nothing to show, the pictures stay imported.
inline void Pause(uint8_t *state) { state[2] = 0; }

//! No provider any more. The next one brings pictures of its own.
inline void Hide(uint8_t *state) { state[2] = state[3] = state[4] = 0; }
} // namespace roomview
