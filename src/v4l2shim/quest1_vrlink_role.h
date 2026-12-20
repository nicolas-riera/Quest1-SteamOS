// quest1_vrlink_role.h: which hand a controller is, for quest1_vrlink.c's identity (test_vrlink_role.c).
#pragma once
#include <string.h>

enum { HMD, LEFT, RIGHT, OTHER };

// From the model SteamVR shows (ours, "Oculus Quest (Left Controller)", or the simulated "Knuckles Left"); a WMR
// controller's model names no hand ("WindowsMR: 0x045E/0x065B"), its serial does (driver_quest1: QUEST1-WMR-Left).
// model or serial null: not readable.
static inline int quest1_vrlink_role(const char *model, const char *serial)
{
	if (model && strstr(model, "Left"))
		return LEFT;
	if (model && strstr(model, "Right"))
		return RIGHT;
	if (serial && !strncmp(serial, "QUEST1-WMR-", 11))
		return strstr(serial, "Left") ? LEFT : strstr(serial, "Right") ? RIGHT : OTHER;
	return OTHER;
}
