// Touch controllers for driver_quest1: read from Monado through OpenXR actions, exposed to SteamVR
// as two oculus_touch controllers (input profile {quest1}/input/quest1_touch_profile.json).
#pragma once

#include <openvr_driver.h>
#include <openxr/openxr.h>

#include <functional>

struct ControllerXr
{
	PFN_xrGetInstanceProcAddr getProcAddr = nullptr;
	XrInstance instance = XR_NULL_HANDLE;
	XrSession session = XR_NULL_HANDLE;
	XrSpace local = XR_NULL_HANDLE; //!< the space the HMD pose is reported in
	std::function<XrTime()> now;    //!< current time in XrTime
	float headHeight = 1.65f;       //!< vecWorldFromDriverTranslation[1] of the HMD
};

class Quest1Controllers
{
public:
	//! Creates the action set, attaches it to the session, adds both devices to SteamVR and
	//! starts the update thread. False if OpenXR refused the actions (no controllers then).
	bool Init(const ControllerXr &xr);
	void Shutdown();
	//! vrserver events from IServerTrackedDeviceProvider::RunFrame (haptics).
	void OnEvent(const vr::VREvent_t &e);
	//! A short buzz on one hand (0 left, 1 right): Steam's Identify button.
	void Identify(int hand);
	//! Request files from src/q1pairing, checked from RunFrame.
	void PollRequests();
};

//! The page in which the layer in vrcompositor reads the controllers' and the head's poses (quest1_ctrl_pose.h); nullptr when it cannot be made
struct q1_ctrl_poses *Quest1SharedPoses();
//! A controller's pose as given to SteamVR, for that page: taken from the one that has the hand, the Touch controller or the Windows Mixed
//! Reality one (wmr). Until 2026-12-27 only Touch ones were there, and the layer drew the WMR one's laser on the other hand's Touch controller.
//! drawable: q1_ctrl_drawable
void Quest1SharePose(int hand, bool wmr, const vr::DriverPose_t &p, bool drawable);
