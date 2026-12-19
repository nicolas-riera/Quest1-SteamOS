// Windows Mixed Reality motion controllers for driver_quest1 (docs/wmr-controllers.md): the buttons read from q1wmrd's
// shared memory (src/q1wmr/q1wmr_shm.h), the pose from Meta's tracking, given to SteamVR as holographic_controller
// (reference design, Samsung Odyssey) or hpmotioncontroller (HP G2) devices with their own render models (mkwmrmodel.py).
#pragma once

#include <openvr_driver.h>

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
//! The same for one hand (0 left, 1 right): Meta's tracking of that hand's Touch controller is then the WMR one's.
bool Quest1WmrConnected(int hand);

//! From the Touch controllers' update: that hand's pose as it would be given to SteamVR for a Touch controller. Only its
//! qDriverFromHead part is changed (the grip's place on the controller, wmr_pose.h).
void Quest1WmrPose(int hand, vr::DriverPose_t pose);
//! From the same update: where that hand's controller is from the head (OpenXR head frame, m), known = Meta's tracking
//! gives its position. For the brightness of its LEDs (wmr_leds.h).
void Quest1WmrPlace(int hand, bool known, const double inHead[3]);
//! Where that hand's LED ring is in the pose Meta's tracking gives for it (m): the place of Quest1WmrPlace.
void Quest1WmrRing(int hand, double out[3]);
