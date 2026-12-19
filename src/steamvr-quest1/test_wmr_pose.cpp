// wmr_pose.h: a WMR controller's grip on the pose Meta's tracking gives, without a headset.
#include "wmr_pose.h"

#include <cstdio>
#include <initializer_list>

using namespace q1wmrpose;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)
static bool Near(double a, double b, double e) { return fabs(a - b) < e; }

int main()
{
	for (uint32_t kind = 1; kind < 4; kind++) {
		const Pose l = GripInMeta(kind, 0, {}), r = GripInMeta(kind, 1, {});
		for (const Pose &p : {l, r}) {
			CHECK(Near(p.r.w * p.r.w + p.r.x * p.r.x + p.r.y * p.r.y + p.r.z * p.r.z, 1, 1e-4));
			// on the controller, not somewhere else
			CHECK(sqrt(p.t.x * p.t.x + p.t.y * p.t.y + p.t.z * p.t.z) < 0.15);
		}
		// the two hands are mirror images through the plane x = 0
		CHECK(Near(l.t.x, -r.t.x, 1e-5) && Near(l.t.y, r.t.y, 1e-5) && Near(l.t.z, r.t.z, 1e-5));
		CHECK(Near(l.r.w, r.r.w, 1e-5) && Near(l.r.x, r.r.x, 1e-5) && Near(l.r.y, -r.r.y, 1e-5) && Near(l.r.z, -r.r.z, 1e-5));
	}
	// the G2 has no aim offset: the two steps' pitches add up (11.1 and 35 degrees)
	const Pose g = GripInMeta(3, 0, {});
	CHECK(Near(2 * atan2(g.r.x, g.r.w) * 180 / M_PI, 46.1, 0.01));
	// the LEDs given around the IMU: the grip moves with the ring's centre, turned by the step into Meta's pose
	const Pose a = GripInMeta(1, 0, {}), b = GripInMeta(1, 0, {0, 0, -0.11});
	const V dz = Rot(BodyInMeta(0).r, {0, 0, -0.11});
	CHECK(Near(b.t.x - a.t.x, dz.x, 1e-6) && Near(b.t.y - a.t.y, dz.y, 1e-6) && Near(b.t.z - a.t.z, dz.z, 1e-6));
	CHECK(Near(RingInMeta(0, {0, 0, -0.11}).t.z, BodyInMeta(0).t.z + dz.z, 1e-9));
	printf(fails ? "test_wmr_pose: %d failure(s)\n" : "test_wmr_pose: ok\n", fails);
	return fails ? 1 : 0;
}
