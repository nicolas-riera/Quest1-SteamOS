// controller_kind.h: which Touch controller a hand holds, the Quest 1's, the Quest 2's or the Quest 3's, and what SteamVR
// is told of it (issues #77 and #78, docs/controllers-native.md sections 9 and 10). All are SteamVR's "oculus_touch" type
// with the same inputs; the name, the render model and the pointer's place on it differ.
#pragma once
#include <cstdio>
#include <cstring>
#include <string>

namespace q1kind {

enum { UNKNOWN = 0, LCON = 2, JEDI = 4, TOUCHPLUS = 11 }; //!< device types (libsyncboss'; 11 that of later builds)

//! The controller's kind, from its device type
enum Kind { QUEST1, QUEST2, QUEST3 };
inline Kind KindOf(int type) { return type == JEDI ? QUEST2 : type == TOUCHPLUS ? QUEST3 : QUEST1; }

//! /run/q1track/controllers, "<id> <1 left | 2 right> <connected> <device type>" a line (device/fakelogd.py, which
//! may list several of a hand): the type of the hand's connected one. Without one connected the last named, when all of the
//! hand's are of one type; UNKNOWN when they are not, when there is none or the file has no types. The first line was taken
//! until 2026-12-23: with a Quest 2 controller off and the Quest 1 one in the hand, a Quest 2 one was shown.
inline int HandType(const std::string &text, int hand)
{
	const char *p = text.c_str();
	int off = UNKNOWN;
	bool mixed = false;
	while (*p) {
		char id[32];
		int sub = 0, on = 0, type = UNKNOWN;
		const char *nl = strchr(p, '\n');
		const std::string line = nl ? std::string(p, nl) : std::string(p);
		if (sscanf(line.c_str(), "%31s %d %d %d", id, &sub, &on, &type) == 4 && sub == hand + 1 &&
		    (type == LCON || type == JEDI || type == TOUCHPLUS)) {
			if (on)
				return type;
			mixed = mixed || (off != UNKNOWN && off != type);
			off = type;
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	return mixed ? UNKNOWN : off;
}

//! The model number; "Left" / "Right" in it is how vrlink's shim tells the hands (quest1_vrlink_role.h). The Quest
//! 2's is the name SteamVR's own Oculus driver gives it (drivers/oculus/resources/input/touch_profile.json); the Quest
//! 3's is a guess (no SteamVR file names one), as quest1_vrlink_role.h tells the PC.
inline const char *ModelNumber(Kind kind, bool left)
{
	if (kind == QUEST3)
		return left ? "Meta Quest 3 (Left Controller)" : "Meta Quest 3 (Right Controller)";
	if (kind == QUEST2)
		return left ? "Oculus Quest2 (Left Controller)" : "Oculus Quest2 (Right Controller)";
	return left ? "Oculus Quest (Left Controller)" : "Oculus Quest (Right Controller)";
}

//! SteamVR's own render model
inline const char *RenderModel(Kind kind, bool left)
{
	if (kind == QUEST3)
		return left ? "oculus_quest_plus_controller_left" : "oculus_quest_plus_controller_right";
	if (kind == QUEST2)
		return left ? "oculus_quest2_controller_left" : "oculus_quest2_controller_right";
	return left ? "oculus_quest_controller_left" : "oculus_quest_controller_right";
}

//! The tip (the dashboard's laser) of the render model, left controller, relative to /pose/raw: degrees about x,
//! metres (the right one mirrors x). SteamVR's oculus_quest_controller_left.json, oculus_quest2_controller_left.json and
//! oculus_quest_plus_controller_left.json; their openxr_aim, openxr_grip and handgrip are the same, and the Quest 3's tip
//! is the Quest 2's (read in an arm64 SteamVR's files, 2026-12-23).
struct Tip
{
	double rotX, x, y, z;
};
inline Tip LeftTip(Kind kind)
{
	return kind != QUEST1 ? Tip{-37.4, 0.016694, -0.02522, 0.024687} : Tip{-39.4, 0.00629, -0.02522, 0.03469};
}

//! The Quest 1 / Quest 2 forms of before (controllers.cpp)
inline const char *ModelNumber(bool quest2, bool left) { return ModelNumber(quest2 ? QUEST2 : QUEST1, left); }
inline const char *RenderModel(bool quest2, bool left) { return RenderModel(quest2 ? QUEST2 : QUEST1, left); }
inline Tip LeftTip(bool quest2) { return LeftTip(quest2 ? QUEST2 : QUEST1); }

} // namespace q1kind
