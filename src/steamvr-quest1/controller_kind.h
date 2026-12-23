// controller_kind.h: which Touch controller a hand holds, the Quest 1's or the Quest 2's, and what SteamVR is told
// of it (issue #77, docs/controllers-native.md section 9). Both are SteamVR's "oculus_touch" type with the same
// inputs; the name, the render model and the pointer's place on it differ.
#pragma once
#include <cstdio>
#include <cstring>
#include <string>

namespace q1kind {

enum { UNKNOWN = 0, LCON = 2, JEDI = 4 }; //!< the sensors HAL's device types (libsyncboss)

//! /run/q1track/controllers, "<id> <1 left | 2 right> <connected> <device type>" a line (device/fakelogd.py, which
//! keeps one controller a hand): the type of the hand's, UNKNOWN when there is none or the file has no types
inline int HandType(const std::string &text, int hand)
{
	const char *p = text.c_str();
	while (*p) {
		char id[32];
		int sub = 0, on = 0, type = UNKNOWN;
		const char *nl = strchr(p, '\n');
		const std::string line = nl ? std::string(p, nl) : std::string(p);
		if (sscanf(line.c_str(), "%31s %d %d %d", id, &sub, &on, &type) == 4 && sub == hand + 1 &&
		    (type == LCON || type == JEDI))
			return type;
		if (!nl)
			break;
		p = nl + 1;
	}
	return UNKNOWN;
}

//! The model number; "Left" / "Right" in it is how vrlink's shim tells the hands (quest1_vrlink_role.h). The Quest
//! 2's is the name PC games list it under (not read from a Quest 2 here).
inline const char *ModelNumber(bool quest2, bool left)
{
	if (quest2)
		return left ? "Oculus Quest2 (Left Controller)" : "Oculus Quest2 (Right Controller)";
	return left ? "Oculus Quest (Left Controller)" : "Oculus Quest (Right Controller)";
}

//! SteamVR's own render model
inline const char *RenderModel(bool quest2, bool left)
{
	if (quest2)
		return left ? "oculus_quest2_controller_left" : "oculus_quest2_controller_right";
	return left ? "oculus_quest_controller_left" : "oculus_quest_controller_right";
}

//! The tip (the dashboard's laser) of the render model, left controller, relative to /pose/raw: degrees about x,
//! metres (the right one mirrors x). SteamVR's oculus_quest_controller_left.json and
//! oculus_quest2_controller_left.json; their openxr_aim, openxr_grip and handgrip are the same.
struct Tip
{
	double rotX, x, y, z;
};
inline Tip LeftTip(bool quest2)
{
	return quest2 ? Tip{-37.4, 0.016694, -0.02522, 0.024687} : Tip{-39.4, 0.00629, -0.02522, 0.03469};
}

} // namespace q1kind
