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

// What the PC is told for a Quest 2 or a Quest 3 controller (driver_quest1's model "Oculus Quest2 (...)" or "Meta Quest 3
// (...)", steamvr-quest1/controller_kind.h) where it differs from the Quest 1 Touch of quest1_vrlink.c's table: model
// number (1001) and render model (1003). Null for any other property or controller.
static inline const char *quest1_vrlink_kind(int prop, int role, const char *model)
{
	if ((role != LEFT && role != RIGHT) || !model)
		return NULL;
	const int left = role == LEFT;
	if (strstr(model, "Quest2")) {
		if (prop == 1001)
			return left ? "Oculus Quest2 (Left Controller)" : "Oculus Quest2 (Right Controller)";
		if (prop == 1003)
			return left ? "oculus_quest2_controller_left" : "oculus_quest2_controller_right";
	} else if (strstr(model, "Quest 3")) {
		if (prop == 1001)
			return left ? "Meta Quest 3 (Left Controller)" : "Meta Quest 3 (Right Controller)";
		if (prop == 1003)
			return left ? "oculus_quest_plus_controller_left" : "oculus_quest_plus_controller_right";
	}
	return NULL;
}

// A WMR controller (driver_quest1's serial, QUEST1-WMR-Left / -Right).
static inline int quest1_vrlink_is_wmr(const char *serial)
{
	return serial && !strncmp(serial, "QUEST1-WMR-", 11);
}

// The PC draws what vrlink sends for a controller as a Touch controller, from the Touch's raw frame (the Oculus driver's
// controller origin). A WMR controller's pose is its OpenXR grip (wmr.cpp: qDriverFromHead / vecDriverFromHead put the
// grip on the body the tracker gives), so on the PC the Touch's origin sat in the user's fist, 10 cm behind and 20
// degrees under where a Touch held the same way has it: "the controllers are too low" (user, 2026-12-20). For the same
// grip, a Touch's raw pose is grip * inverse(GripInRaw), GripInRaw the Quest render models' openxr_grip in the raw frame
// (controllers_xr.cpp: rotX(20.6 deg), (+-0.007, -0.0018, 0.102), x mirrored on the right). Appended here to the pose's
// driver-from-head part: dfh_q (w, x, y, z) and dfh_t, in and out.
static inline void quest1_vrlink_grip_to_touch(int left, double dfh_q[4], double dfh_t[3])
{
	// inverse(GripInRaw): rotX(-20.6 deg), and minus its translation turned by that rotation
	const double c = 0.9838850379335417, s = -0.1788022151163496; // cos, sin of -10.3 deg (half the angle)
	const double gx = left ? 0.007 : -0.007, gy = -0.00182941, gz = 0.1019482;
	// rotX(-a) * g: x stays, (y, z) turned by -a
	const double ca = c * c - s * s, sa = 2 * c * s;
	const double ix = -gx, iy = -(ca * gy - sa * gz), iz = -(sa * gy + ca * gz);
	// dfh_t += dfh_q * (ix, iy, iz)
	const double w = dfh_q[0], x = dfh_q[1], y = dfh_q[2], z = dfh_q[3];
	const double tx = 2 * (y * iz - z * iy), ty = 2 * (z * ix - x * iz), tz = 2 * (x * iy - y * ix);
	dfh_t[0] += ix + w * tx + (y * tz - z * ty);
	dfh_t[1] += iy + w * ty + (z * tx - x * tz);
	dfh_t[2] += iz + w * tz + (x * ty - y * tx);
	// dfh_q = dfh_q * (c, s, 0, 0)
	dfh_q[0] = w * c - x * s;
	dfh_q[1] = w * s + x * c;
	dfh_q[2] = y * c + z * s;
	dfh_q[3] = z * c - y * s;
}
