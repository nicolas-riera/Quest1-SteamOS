// Whether the play area's bounds can be shown: the decision alone, without SteamVR (tested by test_chaperone_show.cpp).
//
// q1anchord calls the map tracking "bad" from the engine's log lines, and the bounds were hidden after 4 s of it. Worn on
// 2026-12-16 that hid them 12 times in 8 minutes, half of the time, while q1trackd's anchors kept the room within 8 mm of
// its place: bounds that vanish for nothing, next to a real wall (issue #107). So while the map is "bad" the anchors
// decide: they are hidden only once no anchor has confirmed the room's place for kUnconfirmedHideS.
#pragma once

#include <math.h>
#include <string.h>

namespace chaperone
{
constexpr double kUnconfirmedHideS = 4.0; //!< "bad" comes in short bursts, and so do updates without an anchor
constexpr float kRoomErrM = 0.05f;        //!< q1room.h's ROOM_TRUST_M / ROOM_TRUST_DEG: the room is right within these
constexpr float kRoomErrDeg = 2.0f;

//! q1trackd's room_state 1 (following located anchors), with the applied correction close to what the anchors say
inline bool RoomConfirmed(unsigned roomState, unsigned anchors, float errM, float errDeg)
{
	return roomState == 1 && anchors > 0 && fabsf(errM) <= kRoomErrM && fabsf(errDeg) <= kRoomErrDeg;
}

struct Show
{
	double unconfirmedSinceS = 0; //!< "bad" and no anchor confirming the room since then (0 = not)

	//! mapState: q1anchord's word, "" when there is none or it is stale (nothing known: shown)
	bool Update(const char *mapState, bool roomConfirmed, double now)
	{
		if (strncmp(mapState, "bad", 3) == 0 && !roomConfirmed) {
			if (unconfirmedSinceS == 0)
				unconfirmedSinceS = now;
			return now - unconfirmedSinceS < kUnconfirmedHideS;
		}
		unconfirmedSinceS = 0;
		// unknown, relocalizing, lost: the engine's frame is not the room's, whatever the anchors said before
		return !mapState[0] || strncmp(mapState, "tracking", 8) == 0 || strncmp(mapState, "bad", 3) == 0;
	}
};
} // namespace chaperone
