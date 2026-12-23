// Unit test of wmr_touchleds.h: a Touch controller's LED model read from its calibration, its poses at a capture, and
// the blobs on its LEDs kept out.
// g++ -std=c++17 test_wmr_touchleds.cpp && ./a.out
#include <algorithm>
#include <cstdio>

#include "wmr_touchleds.h"

using namespace q1touch;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

static bool Near(double a, double b, double e = 1e-6) { return fabs(a - b) < e; }

int main()
{
	// the HAL's cache: a few bytes before the JSON, points of 9 numbers, the IMU's position
	{
		const std::string cal = std::string("\x01\x00\x02", 3) +
		                        "{\"TrackedObject\":{\"JsonVersion\":3,\"ImuPosition\":[0.0056,-0.0071,0.0198],"
		                        "\"ModelPoints\":{\"Point0\":[-0.0329,0.0037,0.0003,-0.7051,-0.6951,0.1403,70.0,50.0,0.0],"
		                        "\"Point1\":[0.01,0.02,0.03,0,0,2,70,50,0],\"Point2\":[0.02,0.02,0.03,0,1,0,70,50,0],"
		                        "\"Point3\":[1e-2,-2.5e-2,0,1,0,0,70,50,0]},\"gyro_m\":[1,0,0]}}";
		Model m;
		CHECK(Parse(cal, m));
		CHECK(m.pos.size() == 4);
		CHECK(Near(m.pos[0].x, -0.0329) && Near(m.pos[0].z, 0.0003) && Near(m.pos[3].y, -0.025));
		CHECK(Near(m.normal[1].z, 1)); // made unit
		CHECK(Near(m.imu.x, 0.0056) && Near(m.imu.z, 0.0198));
		// the frames tried
		const std::vector<Led> a = Leds(m, kAsIs), i = Leds(m, kAsIsFromImu), y = Leds(m, kYZ), yi = Leds(m, kYZFromImu);
		CHECK(Near(a[1].pos.y, 0.02) && Near(i[1].pos.y, 0.02 + 0.0071) && Near(y[1].pos.y, -0.02));
		CHECK(Near(y[1].normal.z, -1) && Near(yi[1].pos.z, -(0.03 - 0.0198)));
		// too few points, no points, cut short
		Model n;
		CHECK(!Parse("{\"ModelPoints\":{\"Point0\":[0,0,0,0,0,1,1,1,0]}}", n));
		CHECK(!Parse("{\"TrackedObject\":{}}", n));
		CHECK(!Parse("{\"ModelPoints\":{\"Point0\":[0,0,0,0]", n));
	}
	// q1trackd's list: the hand's id
	{
		const std::string list = "2222222222222222 2 1\n1111111111111111 1 1\n";
		CHECK(HandId(list, 0) == 0x1111111111111111ull);
		CHECK(HandId(list, 1) == 0x2222222222222222ull);
		CHECK(HandId("1111111111111111 1 1\n", 1) == 0);
		CHECK(HandId("", 0) == 0 && HandId("garbage\n", 0) == 0);
		CHECK(HandId("aa 1 0 4\nbb 1 1 2\n", 0) == 0xbb); // the connected one is the one in the room
		CHECK(HandId("aa 1 1 4\nbb 1 0 2\n", 0) == 0xaa);
		// the one made up for Meta's tracking (q1vtouch_model.h) is in no room, connected or not
		CHECK(HandId("51574d5200000001 1 1 2\naa 1 0 4\n", 0) == 0xaa);
		CHECK(HandId("aa 2 0 2\n51574d5200000002 2 1 2\n", 1) == 0xaa);
		CHECK(HandId("51574d5200000001 1 1 2\n51574d5200000002 2 1 2\n", 0) == 0);
	}
	// what Meta's tracker is told of the made-up one (its calibration) is what is drawn for it
	for (int h = 0; h < 2; h++) {
		std::string cal(8192, 0);
		cal.resize(q1vtouch_calibration(h, &cal[0], cal.size()));
		Model m;
		CHECK(Parse(std::string("\x01\x02\x00", 3) + cal, m));
		const std::vector<Led> told = Leds(m, kAsIs), imu = Leds(m, kAsIsFromImu), drawn = VtouchLeds(h);
		CHECK(told.size() == Q1VTOUCH_LEDS && drawn.size() == Q1VTOUCH_LEDS);
		for (size_t i = 0; i < told.size() && i < drawn.size(); i++) {
			CHECK((told[i].pos - drawn[i].pos).Norm() < 2e-6 && told[i].normal.Dot(drawn[i].normal) > 1 - 1e-8);
			CHECK((imu[i].pos - drawn[i].pos).Norm() < 2e-6); // from its IMU: the WMR controller's body, the same place
		}
		// the text is whole: as many braces closed as opened, its two IMU matrices the identity
		CHECK(std::count(cal.begin(), cal.end(), '{') == std::count(cal.begin(), cal.end(), '}') && cal.back() == '}');
		for (const char *k : {"\"AccCalibration\"", "\"GyroCalibration\""}) {
			double v[12];
			const size_t at = cal.find(k);
			CHECK(at != std::string::npos && Numbers(cal.c_str() + cal.find('[', at), v, 12) == 12);
			for (int i = 0; i < 12; i++)
				CHECK(v[i] == (i < 9 && i % 4 == 0 ? 1 : 0));
		}
	}
	// the pose at a capture: between two samples, the newest a little after it, none too late or in a long gap
	{
		History h;
		q1opt::Pose p;
		CHECK(!h.At(0, p));
		History::Sample s;
		s.t = 1000000000, s.p = V3(0, 0, 0);
		h.Add(s);
		s.t = 1011000000, s.p = V3(0.011, 0, 0);
		const double a = 0.2;
		s.q[0] = cos(a / 2), s.q[2] = sin(a / 2); // turned 0.2 rad about y
		h.Add(s);
		CHECK(h.At(1005500000, p) && Near(p.p.x, 0.0055, 1e-9));
		const V3 x = p.R * V3(1, 0, 0);
		CHECK(Near(atan2(-x.z, x.x), 0.1, 1e-3)); // half the turn
		CHECK(h.At(1025000000, p) && Near(p.p.x, 0.011)); // 14 ms after the newest: the newest
		CHECK(!h.At(1040000000, p));                      // 29 ms after: none
		CHECK(!h.At(900000000, p));                       // before the oldest
		s.t = 1011000000;
		h.Add(s); // not newer: dropped
		s.t = 1300000000;
		h.Add(s);
		CHECK(!h.At(1200000000, p)); // between samples 289 ms apart: none
	}
	// the blobs on its LEDs are marked, the others not; the counts say how well the model fits
	{
		q1opt::Camera cam;
		q1opt::View v;
		v.cam = &cam, v.centre = V3(0, 0, 0), v.f = cam.f;
		v.worldFromCam = q1opt::RotY(M_PI); // the camera looks down -z (the world's forward)
		std::vector<Led> leds;
		for (int i = 0; i < 6; i++) {
			Led l;
			l.pos = V3(0.03 * cos(i), 0.03 * sin(i), 0), l.normal = V3(0, 0, 1);
			leds.push_back(l);
		}
		q1opt::Pose P;
		P.p = V3(0, 0, -0.5);
		for (size_t i = 0; i < 4; i++) // blobs on 4 of the 6 LEDs, and one elsewhere
			v.rays.push_back((P.p + leds[i].pos).Unit());
		v.rays.push_back(V3(0.2, 0, -1).Unit());
		std::vector<q1opt::View> views{v};
		int seen, hit;
		Mark(P, leds, views, 4, 0.26, false, seen, hit);
		CHECK(seen == 6 && hit == 4 && views[0].foreign.empty());
		Mark(P, leds, views, 4, 0.26, true, seen, hit);
		CHECK(views[0].foreign.size() == 5);
		CHECK(views[0].foreign[0] && views[0].foreign[3] && !views[0].foreign[4]);
		// turned away from the camera: none seen
		q1opt::Pose Q = P;
		Q.R = q1opt::RotY(M_PI);
		std::vector<q1opt::View> w{v};
		Mark(Q, leds, w, 4, 0.26, true, seen, hit);
		CHECK(seen == 0 && hit == 0);
	}
	printf(fails ? "test_wmr_touchleds: %d failure(s)\n" : "test_wmr_touchleds: ok\n", fails);
	return fails ? 1 : 0;
}
