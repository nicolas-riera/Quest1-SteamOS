// hand_device.h: the hand around a held controller is never SteamVR's fully tracked one, and a press is one device's.
#include "hand_device.h"
#include "hand_hold.h"
#include "../v4l2shim/quest1_vrlink_role.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			exit(1); \
		} \
	} while (0)

using namespace q1hand;

//! What SteamVR's OpenXR says of a hand, from the level of its device (docs/hand-tracking.md "2026-12-30")
static bool Unobstructed(bool freeHand) { return LevelOf(freeHand) == SKELETON_FULL; }

int main()
{
	// held, put down and shown where it lies, the hand taken, out of sight, the controller taken up again
	struct Step
	{
		bool handsMode, taken, manual, freeHand;
	} const steps[] = {{false, false, false, false}, {true, false, false, false}, {true, true, false, true}, {true, true, false, true},
	                   {true, false, true, true},    {false, false, false, false}};
	for (const Step &s : steps) {
		const bool freeHand = FreeHandIsDevice(s.handsMode, ShowPutDown(true, s.taken, false, s.manual));
		CHECK(freeHand == s.freeHand);
		CHECK(Unobstructed(freeHand) == s.freeHand);
	}
	CHECK(!FreeHandIsDevice(false, false) && !FreeHandIsDevice(false, true)); // nothing to show put down: still no hand
	CHECK(LevelOf(false) == SKELETON_PARTIAL);                                // (the fingers still curl: it has a skeleton)

	// four devices, and no name that the others look for in the free hand's
	CHECK(!strcmp(SerialOf(false, true), "QUEST1-Touch-Left") && !strcmp(SerialOf(false, false), "QUEST1-Touch-Right"));
	CHECK(strstr(SerialOf(true, true), "Left") && strstr(SerialOf(true, false), "Right"));
	for (bool left : {false, true}) {
		CHECK(strcmp(SerialOf(true, left), SerialOf(false, left)));
		CHECK(!quest1_vrlink_is_wmr(SerialOf(true, left)));
	}

	// the press that brings the controllers back is the controller's alone; a pinch is the free hand's
	CHECK(ControlOf(true, 1, 0) == 0 && ControlOf(false, 1, 0) == 1);
	CHECK(ControlOf(true, 0, 1) == 1 && ControlOf(true, 1, 1) == 1);

	// the model goes once, after SteamVR has had the device for a while, and the hand is seen only after that; again for a device given anew
	ModelTakenAway model;
	for (int turn = 0; turn < 2; turn++) {
		int went = 0;
		double wentAt = 0, seenAt = 0;
		CHECK(!model.Step(9, false) && !model.Seen(9));
		for (int i = 0; i <= 90; i++) {
			const double now = 10 + turn * 5 + i / 90.0;
			if (model.Step(now, true))
				went++, wentAt = now;
			if (!seenAt && model.Seen(now))
				seenAt = now;
		}
		CHECK(went == 1 && wentAt - 10 - turn * 5 > 0.39 && seenAt - wentAt > 0.15 && seenAt - wentAt < 0.25);
	}
	printf("ok\n");
	return 0;
}
