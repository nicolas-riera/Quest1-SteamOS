// Windows Mixed Reality motion controllers for driver_quest1 (docs/wmr-controllers.md): read from q1wmrd's shared
// memory (src/q1wmr/q1wmr_shm.h), given to SteamVR as holographic_controller (reference design, Samsung Odyssey) or
// hpmotioncontroller (HP G2) devices with their own render models (mkwmrmodel.py).
#pragma once

class Quest1Wmr
{
public:
	//! Starts the update thread; each controller is added to SteamVR the first time it connects.
	void Init();
	void Shutdown();
};
