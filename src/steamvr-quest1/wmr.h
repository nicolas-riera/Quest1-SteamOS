// Windows Mixed Reality motion controllers for driver_quest1 (docs/wmr-controllers.md): the buttons read from q1wmrd's
// shared memory (src/q1wmr/q1wmr_shm.h), the pose from their LEDs in the tracking cameras and their IMU (wmr_track.h), given
// to SteamVR as holographic_controller (reference design, Samsung Odyssey) or hpmotioncontroller (HP G2) devices with their
// own render models (mkwmrmodel.py).
#pragma once

#include <openvr_driver.h>

#include <cstdint>
#include <functional>

class Quest1Wmr
{
public:
	//! Starts the update thread; each controller is added to SteamVR the first time it connects.
	void Init();
	void Shutdown();
	//! vrserver events from RunFrame: the haptic requests for the WMR controllers
	void OnEvent(const vr::VREvent_t &e);
};

//! True while a WMR controller is connected (any hand): the Touch controllers' switch to the tracked hands waits.
bool Quest1WmrConnected();
bool Quest1WmrConnected(int hand);

//! From the Touch controllers' update: this hand's WMR controller is SteamVR's other hand (wmr_mode.h, WmrTakesOtherHand)
void Quest1WmrSetOtherHand(int hand, bool other);
//! and it has the place of its hand's Touch controller, which is put to sleep (q1wmr_shm.h, touch_off)
void Quest1WmrSetReplaces(int hand, bool replaces);

//! From the HMD's Activate (nullptr from its Deactivate): the head pose in the raw tracking space at a CLOCK_MONOTONIC
//! time, for placing the cameras' rays at a frame's capture.
void Quest1WmrSetHeadPoseAt(std::function<bool(int64_t monoNs, vr::HmdMatrix34_t &raw)> headAt);

//! From the Touch controllers' update: where Meta's tracking sees a Touch controller's grip now (OpenXR local space). Its
//! LEDs flash in the same CONTROLLER frames as the WMR controllers': the tracking keeps them out (user, 2026-12-18: a WMR
//! controller was sometimes taken for a Touch controller).
void Quest1WmrTouchSeen(int hand, const double pos[3]);
