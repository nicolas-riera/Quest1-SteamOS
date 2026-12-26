// quest1_vrlink_role.h: the hand of each controller vrlink shows the PC, the WMR controllers' included.
#include "quest1_vrlink_role.h"

#include <math.h>
#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

int main(void)
{
	CHECK(quest1_vrlink_role("Oculus Quest (Left Controller)", "x") == LEFT);
	CHECK(quest1_vrlink_role("Knuckles Right", NULL) == RIGHT);
	// a Quest 2 controller (driver_quest1's model): its own name and render model to the PC, left and right
	const char *q2l = "Oculus Quest2 (Left Controller)", *q2r = "Oculus Quest2 (Right Controller)";
	CHECK(quest1_vrlink_role(q2l, "x") == LEFT && quest1_vrlink_role(q2r, "x") == RIGHT);
	CHECK(!strcmp(quest1_vrlink_kind(1001, LEFT, q2l), q2l) && !strcmp(quest1_vrlink_kind(1001, RIGHT, q2r), q2r));
	CHECK(!strcmp(quest1_vrlink_kind(1003, LEFT, q2l), "oculus_quest2_controller_left"));
	CHECK(!strcmp(quest1_vrlink_kind(1003, RIGHT, q2r), "oculus_quest2_controller_right"));
	// a Quest 1 one, another property, the headset, a model not read: the table's
	CHECK(!quest1_vrlink_kind(1003, LEFT, "Oculus Quest (Left Controller)") && !quest1_vrlink_kind(1002, LEFT, q2l));
	CHECK(!quest1_vrlink_kind(1001, HMD, q2l) && !quest1_vrlink_kind(1001, LEFT, NULL));
	// a Quest 3 one: its own name and the Quest 3's render model, left and right
	const char *q3l = "Meta Quest 3 (Left Controller)", *q3r = "Meta Quest 3 (Right Controller)";
	CHECK(quest1_vrlink_role(q3l, "x") == LEFT && quest1_vrlink_role(q3r, "x") == RIGHT);
	CHECK(!strcmp(quest1_vrlink_kind(1001, LEFT, q3l), q3l) && !strcmp(quest1_vrlink_kind(1001, RIGHT, q3r), q3r));
	CHECK(!strcmp(quest1_vrlink_kind(1003, LEFT, q3l), "oculus_quest_plus_controller_left"));
	CHECK(!strcmp(quest1_vrlink_kind(1003, RIGHT, q3r), "oculus_quest_plus_controller_right"));
	CHECK(!quest1_vrlink_kind(1002, RIGHT, q3r) && !quest1_vrlink_kind(1003, OTHER, q3r));
	// 2026-12-20: the WMR controllers were OTHER, so vrlink gave the PC no identity for them
	CHECK(quest1_vrlink_role("WindowsMR: 0x045E/0x065B", "QUEST1-WMR-Left") == LEFT);
	CHECK(quest1_vrlink_role("WindowsMR: 0x045E/0x066A", "QUEST1-WMR-Right") == RIGHT);
	CHECK(quest1_vrlink_role("WindowsMR: 0x045E/0x065D", NULL) == OTHER);
	CHECK(quest1_vrlink_role("Some tracker", "LHR-Left") == OTHER); // only our own serials
	CHECK(quest1_vrlink_role(NULL, NULL) == OTHER);
	// a PS VR2 Sense: its hand from its model, its pose left as it is (the Touch's frame already)
	CHECK(quest1_vrlink_role("PlayStation VR2 Sense (Left)", "QUEST1-Sense-Left") == LEFT);
	CHECK(quest1_vrlink_role("PlayStation VR2 Sense (Right)", "QUEST1-Sense-Right") == RIGHT);
	CHECK(!quest1_vrlink_is_wmr("QUEST1-Sense-Left"));
	CHECK(quest1_vrlink_is_wmr("QUEST1-WMR-Left") && !quest1_vrlink_is_wmr("VRLINKQ1_Controller_Left") &&
	      !quest1_vrlink_is_wmr(NULL));
	// A WMR grip, as driver_quest1 gives it, turned into the Touch's raw frame: that raw frame's openxr_grip
	// (controllers_xr.cpp GripInRaw) is the WMR grip again, for both hands and any grip
	for (int left = 0; left < 2; left++) {
		const double n = sqrt(0.9 * 0.9 + 0.2 * 0.2 + 0.3 * 0.3 + 0.1 * 0.1);
		const double g_q[4] = {0.9 / n, 0.2 / n, -0.3 / n, 0.1 / n}, g_t[3] = {0.01, -0.05, 0.12};
		double q[4] = {g_q[0], g_q[1], g_q[2], g_q[3]}, t[3] = {g_t[0], g_t[1], g_t[2]};
		quest1_vrlink_grip_to_touch(left, q, t);
		// raw * GripInRaw: GripInRaw = rotX(20.6 deg), (left ? 0.007 : -0.007, -0.00182941, 0.1019482)
		const double a = 20.6 * M_PI / 360, c = cos(a), s = sin(a);
		const double r[3] = {left ? 0.007 : -0.007, -0.00182941, 0.1019482};
		const double w = q[0], x = q[1], y = q[2], z = q[3];
		const double tx = 2 * (y * r[2] - z * r[1]), ty = 2 * (z * r[0] - x * r[2]), tz = 2 * (x * r[1] - y * r[0]);
		const double back_t[3] = {t[0] + r[0] + w * tx + (y * tz - z * ty), t[1] + r[1] + w * ty + (z * tx - x * tz),
		                          t[2] + r[2] + w * tz + (x * ty - y * tx)};
		const double back_q[4] = {w * c - x * s, w * s + x * c, y * c + z * s, z * c - y * s};
		for (int i = 0; i < 3; i++)
			CHECK(fabs(back_t[i] - g_t[i]) < 1e-9);
		for (int i = 0; i < 4; i++)
			CHECK(fabs(back_q[i] - g_q[i]) < 1e-9);
		// the Touch's origin is ahead of the grip (-z of the grip's own frame is forward): ~10 cm away
		const double d = sqrt((t[0] - g_t[0]) * (t[0] - g_t[0]) + (t[1] - g_t[1]) * (t[1] - g_t[1]) +
		                      (t[2] - g_t[2]) * (t[2] - g_t[2]));
		CHECK(d > 0.09 && d < 0.11);
	}
	printf(fails ? "test_vrlink_role: %d failure(s)\n" : "test_vrlink_role: ok\n", fails);
	return fails ? 1 : 0;
}
