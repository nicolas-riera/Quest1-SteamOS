// controller_kind.h: which Touch controller a hand holds, the Quest 1's, the Quest 2's or the Quest 3's, and what SteamVR
// is told of it (issues #77 and #78, docs/controllers-native.md sections 9 and 10). All are SteamVR's "oculus_touch" type
// with the same inputs; the name, the render model and the pointer's place on it differ.
#pragma once
#include "../q1wmr/q1vtouch_model.h"

#include <cstdio>
#include <cstdlib>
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
//! until 2026-12-23: with a Quest 2 controller off and the Quest 1 one in the hand, a Quest 2 one was shown. The one we make up for
//! Meta's tracking (q1vtouch_model.h) is no controller of the user's.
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
		    (type == LCON || type == JEDI || type == TOUCHPLUS) && !q1vtouch_is_id(strtoull(id, nullptr, 16))) {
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

//! The type by the LED model Meta's tracking service tracks a controller with (q1track_shm.h, q1jedi.h); UNKNOWN for none
inline int TypeOfTracked(unsigned ledModel)
{
	return ledModel == 7001 || ledModel == 6000 ? JEDI : ledModel == 4000 ? LCON : UNKNOWN;
}

//! Which one a hand shows. Worn, 2026-12-23, a button pressed on the hand's other controller: "the Quest 1 one disappears, the
//! Quest 2 one shows as a Quest 1 one for a second", or the Quest 1 one turned into a Quest 2 one before it went: the kind came from
//! fakelogd's list, read every 3 s, the place from Meta's service, which changes controllers in its own time. So the kind
//! goes with the place: it is the tracked controller's; with none tracked (between the two) the listed one's, the one to come.
//! And nothing is drawn for kModelS after a change, the time SteamVR takes to change the model.
constexpr double kModelS = 0.25;
struct Shown
{
	int type = LCON;
	double changedAt = -10;
	//! true when it changed
	bool Step(double now, int tracked, int listed)
	{
		const int t = tracked != UNKNOWN ? tracked : listed;
		if (t == UNKNOWN || t == type)
			return false;
		type = t, changedAt = now;
		return true;
	}
	bool Drawn(double now) const { return now - changedAt >= kModelS; }
};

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

//! The copies of them that mkrendermodel.py makes
inline const char *OwnRenderModel(Kind kind, bool left)
{
	if (kind == QUEST3)
		return left ? "quest1_controller3_left" : "quest1_controller3_right";
	if (kind == QUEST2)
		return left ? "quest1_controller2_left" : "quest1_controller2_right";
	return left ? "quest1_controller_left" : "quest1_controller_right";
}

//! The PS VR2 Sense's own model: two folders the user puts into /home/steamos/rendermodels (our resources have links to them), the PS VR2
//! app's through sensemodel.py. Sony's, so not in our files; its frame, aim and grip are the Touch's.
inline const char *SenseRenderModel(bool left) { return left ? "playstation_vr2_sense_left" : "playstation_vr2_sense_right"; }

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
inline const char *OwnRenderModel(bool quest2, bool left) { return OwnRenderModel(quest2 ? QUEST2 : QUEST1, left); }
inline Tip LeftTip(bool quest2) { return LeftTip(quest2 ? QUEST2 : QUEST1); }

} // namespace q1kind
