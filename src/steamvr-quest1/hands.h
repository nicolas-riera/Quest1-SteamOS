// Meta's hand tracking for driver_quest1 (docs/hand-tracking.md): reads q1handsd's shared memory and turns Meta's
// 24-joint hand into SteamVR's 31-bone hand skeleton (IVRDriverInput skeleton components), with the pinch and palm
// gestures. No OpenXR here: controllers.cpp puts the result into the OpenXR local space.
#pragma once

#include <openvr_driver.h>

#include <cstdint>

namespace q1hands {

constexpr int kBones = 31; // OpenVR's hand skeleton, eBone_Count

//! What changes from one update of q1handsd to the next, with or without a new sample
struct FrameNow
{
	bool valid = false;   //!< q1handsd is running and fresh
	bool handsMode = false; //!< the system is in hand tracking mode (the controller constellation is off)
	int64_t headNs = 0;   //!< CLOCK_MONOTONIC time of headRot/headPos (q1handsd's read, newer than the sample)
	bool headValid = false;
	double headRot[4] = {1, 0, 0, 0}; //!< w, x, y, z; the head at headNs, in libossdk's tracking space
	double headPos[3] = {};
	bool controllerInHand = false; //!< libossdk's own detection for this hand's controller
	bool controllerConnected = false;
	//! this hand's controller read from libossdk directly (in hands mode OpenXR reports a sleeping controller as
	//! disconnected with nothing pressed): how many uses started (a press or touch beginning, trigger or grip pulled,
	//! libossdk's "in hand"), and how fast it turns (-1 no pose)
	uint32_t controllerEvents = 0;
	double controllerAngVel = -1;
};

struct Frame : FrameNow
{
	bool tracked = false; //!< this hand has a pose
	int64_t sampleNs = 0; //!< CLOCK_MONOTONIC time of the hand sample
	//! the skeleton's frame (wrist; fingers' model space as in SteamVR's hand skeleton), tracking space
	double rot[4] = {1, 0, 0, 0}; //!< w, x, y, z
	double pos[3] = {};
	vr::VRBoneTransform_t bones[kBones]; //!< parent-space, bone 0 (root) identity
	double pinchPoint[3] = {}; //!< midway between the thumb's and the index finger's tips, tracking space
	//! where the pointer's ray goes through, tracking space: between the index knuckle and the thumb's base, which
	//! stay put while the fingers pinch (the tips' midpoint moved the ray with every pinch: user, 2026-12-01)
	double pointerPoint[3] = {};
	//! OpenXR's grip pose of this hand, tracking space: where a held Touch controller's openxr_grip would be (in the
	//! closed fist, +X into the palm for the right hand and out of it for the left, -Z from the little finger toward
	//! the thumb). Rigid with the wrist, so the fingers moving never move it.
	double gripRot[4] = {1, 0, 0, 0}; //!< w, x, y, z
	double gripPos[3] = {};
	//! Meta's hand mesh skinning: bone j's transform from the bind pose (model space) to the skeleton frame, scale
	//! included, row-major 3x4 (q1handviz draws the mesh with it)
	float skin[24][12] = {};
	double palmNormal[3] = {}; //!< out of the palm, tracking space
	double palmCenter[3] = {};
	double joints[24][3] = {}; //!< Meta's 24 joints in the skeleton frame (wrist at the origin), meters
	double palmDev[3] = {};    //!< out of the palm, in the skeleton frame
	double pinchDist = 1;      //!< thumb tip to index tip, meters
};

//! The newest sample of hand `h` (0 left, 1 right).
bool Read(int h, Frame *f);

//! A hand holding nothing, fingers curled by 0..1 (thumb, index, middle, ring, pinky): for a controller's skeleton.
//! False until the skeleton resources are loaded.
bool CurledBones(int h, const float curl[5], vr::VRBoneTransform_t out[kBones]);
//! The same hand holding a controller: those bones have the wrist at the origin, and SteamVR takes the origin for the controller's raw pose,
//! 16 cm in front of the wrist.
bool HoldingBones(int h, const float curl[5], vr::VRBoneTransform_t out[kBones]);

} // namespace q1hands
