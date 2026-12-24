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
// While no playspace is saved (floor_height.h NothingSaved), the floor is not known either: the head is put at a standing
// height when first worn, then the floor the room view's depth shows is used (docs/boundary.md "The floor found by the
// cameras"). Only heights move. A saved playspace is measured against the offset there was, which is kept from then on.
#pragma once

#include <openvr_driver.h>
#include <openxr/openxr.h>

class StereoDense;

//! Eye height above the floor in the raw space (1.65 m, QUEST1_EYE_HEIGHT).
void Quest1FrameInit(float eyeHeight);
//! Head pose in the OpenXR local space, called for each head pose; positionTracked = 6DoF.
void Quest1FrameUpdate(const XrPosef &head, bool positionTracked);
//! Sets qWorldFromDriverRotation and vecWorldFromDriverTranslation of a pose in the local space.
void Quest1FrameApply(vr::DriverPose_t &pose);
//! Each depth update of the room view (camera.cpp): the grid just computed and the head's raw pose at its capture
//! (row-major 3x4). Returns at once when the floor is not being looked for.
bool Quest1FrameFloorWanted();
//! Gives the finder a depth update. Quest1FrameFloorWanted: the floor is still being looked for, so the camera computes the
//! depth for it even while the room view is not shown.
//! offset: Quest1FrameOffset as rawPose was read. The depth takes tens of ms, and the floor may move meanwhile.
void Quest1FrameFloorDepth(const float rawPose[12], double offset, const StereoDense &grid);
//! The height that Quest1FrameApply adds to a pose at the moment.
double Quest1FrameOffset();
//! SteamVR's events: the dashboard is up (a move of the floor waits for it a little), a room setup starts (the floor
//! stays as it is from then on), a playspace was committed (the file is read at once).
void Quest1FrameDashboard(bool up);
void Quest1FrameRoomSetup(bool committed);
