// SteamVR's raw tracking space for driver_quest1 (meta 6DoF mode).
//
// Meta's tracking has no persistent map here: its world origin is wherever the headset was when the
// stack started. So that the floor and the boundary saved in chaperone_info.vrchap stay valid after a reboot, the driver
// defines the raw space itself:
// - Meta's persisted map is recognized (q1anchord, device/q1anchord.py, writes /run/q1track/frame-state "static"): its
//   frame is stable, the raw space is that frame, y offset by the eye height.
// - until then the head is put, once worn, at the centre of the room as SteamVR saved it, facing its front, at the user's
//   last eye height above its floor (chaperone_anchor.h; QUEST1_EYE_HEIGHT until one was measured).
// - when the tracking changes its frame meanwhile (a loss: it starts another map) the head stays where it was in the raw
//   space, until the saved map is back. Put on again after at least 20 s off, during which the tracking was lost: at the
//   room's centre again.
// In 3DoF mode (position never tracked) nothing is anchored: y = eye height.
#pragma once

#include <openvr_driver.h>
#include <openxr/openxr.h>

//! Eye height above the floor in the raw space (1.65 m, QUEST1_EYE_HEIGHT).
void Quest1FrameInit(float eyeHeight);
//! Head pose in the OpenXR local space, called for each head pose; positionTracked = 6DoF.
void Quest1FrameUpdate(const XrPosef &head, bool positionTracked);
//! Sets qWorldFromDriverRotation and vecWorldFromDriverTranslation of a pose in the local space.
void Quest1FrameApply(vr::DriverPose_t &pose);
