// Windows Mixed Reality motion controllers for driver_quest1 (docs/wmr-controllers.md): the buttons read from q1wmrd's
// shared memory (src/q1wmr/q1wmr_shm.h), the pose from their LEDs in the tracking cameras and their IMU (wmr_track.h), given
// to SteamVR as holographic_controller (reference design, Samsung Odyssey) or hpmotioncontroller (HP G2) devices with their
// own render models (mkwmrmodel.py).
#pragma once

#include <openvr_driver.h>

#include "hand_hold.h"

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

//! True while a WMR controller is connected (any hand)
bool Quest1WmrConnected();
bool Quest1WmrConnected(int hand);

//! From the Touch controllers' update: this hand's WMR controller is SteamVR's other hand (wmr_mode.h, WmrTakesOtherHand)
void Quest1WmrSetOtherHand(int hand, bool other);
//! and it has the place of its hand's Touch controller (q1wmr_shm.h, touch_off)
void Quest1WmrSetReplaces(int hand, bool replaces);
bool Quest1WmrReplaces(int hand);

//! One WMR controller as the hands / controllers switch and the hotswap see it (controllers_update.cpp)
struct Quest1WmrIn
{
	bool connected = false;
	bool asleep = false;        //!< at rest: the firmware's own (its reports slow down), put down for sure
	bool button = false;        //!< a button pressed, or the trigger or the grip pulled halfway (the hotswap's press)
	const char *what = nullptr; //!< what is pressed, pushed or touched (it ends the hands mode); null: nothing
	double angSpeed = 0;        //!< rad/s, from its IMU
	q1hand::Stillness still;    //!< what its IMU says of the last two seconds: put down, or in a hand (hand_hold.h)
	bool havePlace = false;     //!< its last sure position is known (OpenXR local space)
	double place[3] = {};
};
//! The update thread's last copy of it; false when it is not connected
bool Quest1WmrRead(int hand, Quest1WmrIn &out);
//! From the Touch controllers' update: this WMR controller is put aside (the hands mode, or its hand's Touch controller in
//! use): no device in SteamVR, its LEDs at their lowest and not looked for in the cameras; still connected, and read.
void Quest1WmrSetIgnored(int hand, bool ignored);

//! From the HMD's Activate (nullptr from its Deactivate): the head pose in the raw tracking space at a CLOCK_MONOTONIC
//! time, for placing the cameras' rays at a frame's capture.
void Quest1WmrSetHeadPoseAt(std::function<bool(int64_t monoNs, vr::HmdMatrix34_t &raw)> headAt);

//! From the Touch controllers' update: where Meta's tracking sees a Touch controller now (its pose, OpenXR local space;
//! q: w, x, y, z). Its LEDs flash in the same CONTROLLER frames as the WMR controllers': the tracking keeps them out
//! (wmr_touchleds.h; user, 2026-12-18: a WMR controller was sometimes taken for a Touch controller).
void Quest1WmrTouchSeen(int hand, const double pos[3], const double q[4]);

//! From the Touch controllers' update, while the WMR controller has the place of that hand's Touch controller: Meta's
//! pose of it (it stands in for that Touch controller in Meta's tracking, wmr_vtouch.h), OpenXR local space, q: w, x, y,
//! z. valid: a position at all; tracked: Meta's cameras follow it.
void Quest1WmrStandInSeen(int hand, const double pos[3], const double q[4], bool valid, bool tracked);
