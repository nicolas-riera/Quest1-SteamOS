// Where the head is put while Meta's tracking has not recognized the saved room: the geometry alone, without SteamVR
// (tested by test_chaperone_anchor.cpp).
//
// The room setup is saved against the saved map's frame, whose origin is anywhere (wherever the headset was when that map
// started): SteamVR keeps the transform from the raw space to the room in chaperone_info.vrchap ("standing"). A session
// whose map is not recognized has another frame, whose height says nothing about the floor: used as it is, or with the
// head 1.65 m above its origin, the user was half a metre to a metre too high ("I am very high in the sky", issue #131).
// So the head is put in the room itself: at its centre, at the user's eye height above its floor, looking at its front.
//
// The eye height is learnt in the saved frame only, where the floor is known (EyeHeight). The first version learnt it in
// this made-up frame too: the head was put at 1.13 m while the user was still bent over the headset, read 1.20 m once
// up, was put at 1.20 m the next time, and so on: 1.80 m after five put-ons in an evening, the user seated (2026-12-19).
#pragma once

#include <math.h>
#ifndef M_PI /* not in strict C++ (MinGW with -std=c++17): the Windows CI */
#define M_PI 3.14159265358979323846
#endif

namespace chaperone
{
//! "standing" of the universe: standing = Ry(-yaw) * (raw + t) (checked against GetRawZeroPoseToStandingAbsoluteTrackingPose)
struct Standing
{
	double t[3] = {0, 0, 0};
	double yaw = 0;
	bool known = false; //!< a room setup was read
};

//! raw = Ry(yaw) * local + t
struct Anchor
{
	double yaw = 0;
	double t[3] = {0, 0, 0};
};

//! pos: the head in the tracking's space; fx, fz: where it looks on the floor plane, any length but 0
inline Anchor PutInRoom(const double pos[3], double fx, double fz, double eyeHeight, const Standing &s)
{
	Anchor a;
	// Ry(b) maps (0,0,-1) to (-sin b, 0, -cos b): the look direction to raw -z, then to the room's front
	a.yaw = remainder(-atan2(-fx, -fz) + s.yaw, 2 * M_PI);
	const double c = cos(a.yaw), n = sin(a.yaw);
	// the room's (0, eyeHeight, 0) in the raw space is (0, eyeHeight, 0) - s.t
	a.t[0] = -s.t[0] - (c * pos[0] + n * pos[2]);
	a.t[1] = eyeHeight - s.t[1] - pos[1];
	a.t[2] = -s.t[2] - (-n * pos[0] + c * pos[2]);
	return a;
}

//! The head's turn about the vertical, from its orientation: the twist part, which goes on smoothly however the head is
//! tilted and adds up with a turn of the frame. The look direction on the floor does not do for a comparison from one pose
//! to the next: with the head tilted sideways it jumps by twice the tilt as the look crosses the horizon (worn,
//! 2026-12-19: three "other frames" of 18 to 27 degrees in 8 s).
inline double Heading(double qw, double qy) { return remainder(2 * atan2(qy, qw), 2 * M_PI); }

//! Whether the tracking changed its frame. After a loss the engine throws its temporary map away and starts another one,
//! with another origin (five times in half a minute, 2026-12-19): the head's pose jumps although the head did not, and the
//! room with it ("I am not at the right place; I make it lose the tracking, and I am").
class FrameWatch
{
public:
	//! Every head pose, its heading from Heading(). True at the first pose tracked in another frame.
	bool NewFrame(const double pos[3], double heading, bool tracked, double now)
	{
		bool jump = false;
		if (have && tracked) {
			// what a head can do since the last tracked pose, and since the last one for the heading, which the IMU
			// alone carries through a loss
			const double lost = now - trackedAt, dt = now - at;
			const double far = fmin(0.05 + (lost < 0.1 ? 4 : 1) * lost, 1.0);
			const double turn = 0.14 + 12 * fmin(dt, 0.2);
			const double d[3] = {pos[0] - last[0], pos[1] - last[1], pos[2] - last[2]};
			jump = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) > far || fabs(remainder(heading - lastHeading, 2 * M_PI)) > turn;
		}
		at = now;
		lastHeading = heading;
		if (tracked) {
			for (int i = 0; i < 3; i++)
				last[i] = pos[i];
			trackedAt = now;
			have = true;
		}
		return jump;
	}

private:
	double last[3] = {0, 0, 0}, lastHeading = 0, at = 0, trackedAt = 0;
	bool have = false;
};

//! The anchor of the new frame that leaves the head where it was in the raw space, looking the same way
inline Anchor CarryOver(const double rawPos[3], double rawHeading, const double pos[3], double heading)
{
	Anchor a;
	a.yaw = remainder(rawHeading - heading, 2 * M_PI);
	const double c = cos(a.yaw), n = sin(a.yaw);
	a.t[0] = rawPos[0] - (c * pos[0] + n * pos[2]);
	a.t[1] = rawPos[1] - pos[1];
	a.t[2] = rawPos[2] - (-n * pos[0] + c * pos[2]);
	return a;
}

//! Whether a carry-over ends: the engine is in the saved frame again, so Meta's frame is the room as is.
//! mapTracking: q1anchord's map state says "tracking"; roomConfirmed: q1trackd's anchors confirm the room
//! (chaperone_show.h RoomConfirmed: located, and the correction it applies within 5 cm and 2 degrees of them).
//! FrameWatch can't tell a temporary context from the engine landing back in the saved map: both jump. Worn on
//! 2026-12-21, the user lost the tracking, walked, and the engine relocalized in the saved map within a second; the jump
//! (0.46 m, 25 degrees) was carried over, and the room stayed where it had been before the walk. The anchors confirmed
//! the room 3 s later, but the carry waited for map state "tracking", which the engine's 30 s validation after a
//! relocalization ("bad map tracking") held back 25 s. The anchors are the room itself: they end it.
inline bool CarryEnds(bool mapTracking, bool roomConfirmed) { return mapTracking || roomConfirmed; }

//! The headset is worn a moment before the user holds the head up (bent over it, the strap still to fit): for kSettleS
//! after it was put in the room the frame's height follows the head, then it stays. Each put-on is off by what the user
//! still moves after that, and by nothing from the put-on before.
class Settle
{
public:
	void Start() { left = kSettleS; }
	void Stop() { left = 0; }
	//! What to add to the frame's height; rawY: the head in the raw space
	double Update(double rawY, double eyeHeight, const Standing &s, double dt)
	{
		if (left <= 0 || !(dt > 0))
			return 0;
		left -= dt;
		return (eyeHeight - s.t[1] - rawY) * (1 - exp(-dt / kFollowS));
	}

private:
	static constexpr double kSettleS = 6, kFollowS = 0.7;
	double left = 0;
};

//! The user's eye height in the raw space while the headset is worn in the saved frame: a mean over the last half minute.
class EyeHeight
{
public:
	void Reset() { mean = worn = 0; }
	//! onHead: the proximity sensor's word, not the panels': after a start they stay on for a minute, and the headset on the
	//! table taught its height (0.77 m in place of 1.37, 2026-12-23)
	void Update(double rawY, double dt, bool onHead)
	{
		if (!(dt > 0) || !onHead)
			return;
		if (dt > 0.5)
			dt = 0.5; // a gap in the poses counts for little
		worn += dt;
		mean += (rawY - mean) * (dt / (worn < kMeanS ? worn : kMeanS));
	}
	//! Above the room's floor; 0: not worn long enough, or no height a person has (a wrong frame must not be learnt)
	double AboveFloor(const Standing &s) const
	{
		const double h = mean + s.t[1];
		return worn >= kMinS && Plausible(h) ? h : 0;
	}
	static bool Plausible(double h) { return h > 0.7 && h < 2.1; }

private:
	static constexpr double kMeanS = 30, kMinS = 10;
	double mean = 0, worn = 0;
};
} // namespace chaperone
