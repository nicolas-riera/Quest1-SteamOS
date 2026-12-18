// Unit test of q1wmr_proto.h, q1wmr_config.h and q1wmr_shm_map.h (the WMR controllers' protocol, calibration, IMU
// fusion, the reader's mapping of q1wmrd's shared memory).
// g++ -std=c++17 test_q1wmr.cpp && ./a.out
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "q1wmr_config.h"
#include "q1wmr_ledsync.h"
#include "q1wmr_proto.h"
#include "q1wmr_shm_map.h"

using namespace q1wmr;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

static bool Near(double a, double b, double eps = 1e-3) { return fabs(a - b) < eps; }

static void Put24(uint8_t *p, int32_t v)
{
	p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16);
}

//! a report 0x01 (45 bytes with the id), as the reference controller sends it
static void MakeReport(uint8_t b[45], uint8_t buttons, int sx, int sy, uint8_t trig, uint8_t p5, uint8_t p6,
                       const int32_t acc[3], const int32_t gyro[3], uint32_t ticks)
{
	memset(b, 0, 45);
	b[0] = 0x01;
	uint8_t *p = b + 1;
	p[0] = buttons;
	p[1] = (uint8_t)sx;
	p[2] = (uint8_t)((sx >> 8) & 0x0f) | (uint8_t)((sy & 0x0f) << 4);
	p[3] = (uint8_t)(sy >> 4);
	p[4] = trig;
	p[5] = p5;
	p[6] = p6;
	p[7] = 189;
	for (int i = 0; i < 3; i++) {
		Put24(p + 8 + 3 * i, acc[i]);
		Put24(p + 19 + 3 * i, gyro[i]);
	}
	p[28] = (uint8_t)ticks, p[29] = (uint8_t)(ticks >> 8), p[30] = (uint8_t)(ticks >> 16), p[31] = (uint8_t)(ticks >> 24);
}

static void TestKinds()
{
	CHECK(KindOf(0x045e, 0x065b) == Q1WMR_KIND_REFERENCE);
	CHECK(KindOf(0x045e, 0x065d) == Q1WMR_KIND_ODYSSEY);
	CHECK(KindOf(0x045e, 0x066a) == Q1WMR_KIND_G2);
	CHECK(KindOf(0x045e, 0x0b13) == Q1WMR_KIND_NONE); // an Xbox pad
	CHECK(KindOf(0x054c, 0x065b) == Q1WMR_KIND_NONE);
}

static void TestFirmware()
{
	uint8_t c[kCmdSize];
	FwCommand(c, kCmdRead, 2, 0xffffffff);
	CHECK(c[0] == 0x06 && c[1] == 0x02 && c[2] == 2 && c[3] == 0xff && c[6] == 0xff && c[7] == 0 && c[63] == 0);
	uint8_t a[kAnswerSize] = {0x02, 0, 0x02, 0, 2, 0x10, 0x1b, 0, 0, 60};
	a[10] = 'x';
	FwAnswer fa;
	CHECK(ParseFwAnswer(a, kAnswerSize, 0x02, kCmdRead, &fa));
	CHECK(fa.remaining == 0x1b10 && fa.len == 60 && fa.block == 2 && fa.data[0] == 'x');
	CHECK(!ParseFwAnswer(a, kAnswerSize, 0x06, kCmdRead, &fa)); // another answer code
	CHECK(!ParseFwAnswer(a, 45, 0x02, kCmdRead, &fa));          // an input report's size
	a[9] = 200;
	CHECK(ParseFwAnswer(a, kAnswerSize, 0x02, kCmdRead, &fa) && fa.len == 68); // never past the report
	// de-obfuscation is its own inverse
	uint8_t text[3000];
	for (size_t i = 0; i < sizeof(text); i++)
		text[i] = (uint8_t)(i * 7);
	uint8_t copy[3000];
	memcpy(copy, text, sizeof(text));
	Deobfuscate(copy, sizeof(copy));
	CHECK(copy[0] == (text[0] ^ kConfigKey[0]) && copy[1024] == (text[1024] ^ kConfigKey[0]));
	Deobfuscate(copy, sizeof(copy));
	CHECK(memcmp(copy, text, sizeof(text)) == 0);
}

static void TestInput()
{
	uint8_t b[45];
	const int32_t acc[3] = {-490000, 5, 0x7fffff}, gyro[3] = {-1, 100000, -8388608};
	// trigger fully pulled, pad touched at its right edge, stick centred, grip and pad click held
	MakeReport(b, 0x08 | 0x10 | 0x40 | 0x20 /* pairing: ignored */, 0x7ff, 0x7ff, 255, 0x64, 0x32, acc, gyro, 123456);
	Input in;
	CHECK(ParseInput(Q1WMR_KIND_REFERENCE, b, 45, &in));
	CHECK(in.buttons == (Q1WMR_BTN_SQUEEZE | Q1WMR_BTN_PAD_CLICK | Q1WMR_BTN_PAD_TOUCH));
	CHECK(Near(in.trigger, 1) && Near(in.squeeze, 1));
	CHECK(in.stick[0] == 0 && in.stick[1] == 0);
	CHECK(Near(in.pad[0], 1) && Near(in.pad[1], 0));
	CHECK(in.acc[0] == -490000 && in.acc[1] == 5 && in.acc[2] == 0x7fffff);
	CHECK(in.gyro[0] == -1 && in.gyro[1] == 100000 && in.gyro[2] == -8388608);
	CHECK(in.ticks == 123456);
	// stick: full right and down; the measured resting offset (0.04, 0.14) is inside the dead zone
	MakeReport(b, 0x01 | 0x02 | 0x04, 0xffe, 0, 0, 0xff, 0xff, acc, gyro, 0);
	CHECK(ParseInput(Q1WMR_KIND_REFERENCE, b, 45, &in));
	CHECK(in.buttons == (Q1WMR_BTN_STICK | Q1WMR_BTN_HOME | Q1WMR_BTN_MENU));
	CHECK(in.stick[0] > 0.7f && in.stick[1] < -0.7f);
	CHECK(in.pad[0] == 0 && in.pad[1] == 0); // 0xff: not touched
	CHECK(Near(in.squeeze, 0));
	MakeReport(b, 0, 0x7ff + 82, 0x7ff + 287, 0, 0xff, 0xff, acc, gyro, 0);
	CHECK(ParseInput(Q1WMR_KIND_REFERENCE, b, 45, &in) && in.stick[0] == 0 && in.stick[1] == 0);
	// pad: top edge (0x64, measured on the reference controller) is +y
	MakeReport(b, 0x40, 0x7ff, 0x7ff, 0, 0x32, 0x64, acc, gyro, 0);
	CHECK(ParseInput(Q1WMR_KIND_REFERENCE, b, 45, &in) && Near(in.pad[0], 0) && Near(in.pad[1], 1));
	// G2: byte 5 is the analog grip, byte 6 holds A (0x02) and B (0x01); no trackpad
	MakeReport(b, 0x40 /* no pad on a G2 */, 0x7ff, 0x7ff, 0, 128, 0x03, acc, gyro, 0);
	CHECK(ParseInput(Q1WMR_KIND_G2, b, 45, &in));
	CHECK(in.buttons == (Q1WMR_BTN_PRIMARY | Q1WMR_BTN_SECONDARY));
	CHECK(Near(in.squeeze, 128 / 255.0) && in.pad[0] == 0 && in.pad[1] == 0);
	// other reports are not inputs
	b[0] = 0x02;
	CHECK(!ParseInput(Q1WMR_KIND_REFERENCE, b, 45, &in));
	b[0] = 0x01;
	CHECK(!ParseInput(Q1WMR_KIND_REFERENCE, b, 44, &in));
}

static void TestHaptics()
{
	uint8_t r[3];
	HapticReport(r, 0.6f);
	CHECK(r[0] == 0x04 && r[1] == 3 && r[2] == 60); // Buzz Continuous at 60 % (felt on the reference controller)
	HapticReport(r, 1.7f);
	CHECK(r[1] == 3 && r[2] == 100);
	HapticReport(r, 0);
	CHECK(r[0] == 0x04 && r[1] == 2 && r[2] == 0); // Stop
	HapticReport(r, 0.004f); // rounds to 0: a stop, not an ordinal 3 at intensity 0
	CHECK(r[1] == 2);
}

static void TestCalibration()
{
	// the reference controller's accelerometer Rt rotation (2026-12-18): a sample that the sensor reads as
	// R * F * g must come out as g (Calibrate applies F * transpose(R))
	SensorCal c;
	const double R[9] = {0.98, 0.117, -0.161, 0.199, -0.565, 0.801, 0.003, -0.817, -0.577};
	memcpy(c.rot, R, sizeof(R));
	const double want[3] = {0, 9.81, 0};
	const double fw[3] = {want[0], -want[1], -want[2]};
	double s[3];
	for (int i = 0; i < 3; i++)
		s[i] = R[3 * i] * fw[0] + R[3 * i + 1] * fw[1] + R[3 * i + 2] * fw[2];
	int32_t raw[3];
	for (int i = 0; i < 3; i++)
		raw[i] = (int32_t)lround(s[i] / kAccScale);
	double out[3];
	Calibrate(c, raw, kAccScale, out);
	CHECK(Near(out[0], 0, 0.02) && Near(out[1], 9.81, 0.02) && Near(out[2], 0, 0.02));
	// mixing matrix and bias
	SensorCal m;
	m.mix[0] = 2;
	m.bias[0] = 0.5;
	const int32_t one[3] = {49000, 0, 0};
	Calibrate(m, one, kAccScale, out);
	CHECK(Near(out[0], 2.5) && Near(out[1], 0) && Near(out[2], 0));
}

static void TestFusion()
{
	// level: identity
	Fusion f;
	const double up[3] = {0, 9.81, 0}, still[3] = {0, 0, 0};
	f.Update(still, up, 0);
	CHECK(f.started && Near(f.q[0], 1) && Near(f.q[1], 0) && Near(f.q[2], 0) && Near(f.q[3], 0));
	// pointing up (gravity along the controller's +z): its -z (where it points) must come out as the world's up
	Fusion g;
	const double alongZ[3] = {0, 0, 9.81};
	g.Start(alongZ);
	double fwd[3];
	const double minusZ[3] = {0, 0, -1};
	g.ToWorld(minusZ, fwd);
	CHECK(Near(fwd[1], -1, 1e-6)); // +z up means -z (the nose) points down
	const double minusZacc[3] = {0, 0, -9.81};
	Fusion h;
	h.Start(minusZacc);
	h.ToWorld(minusZ, fwd);
	CHECK(Near(fwd[1], 1, 1e-6)); // nose up
	// upside down
	Fusion u;
	const double down[3] = {0, -9.81, 0};
	u.Start(down);
	double y[3];
	const double unitY[3] = {0, 1, 0};
	u.ToWorld(unitY, y);
	CHECK(Near(y[1], -1, 1e-6));
	// a yaw turn: 90 deg/s about the world's up for 1 s, gravity steady
	Fusion t;
	t.Update(still, up, 0);
	const double yawRate[3] = {0, M_PI / 2, 0};
	for (int i = 0; i < 100; i++)
		t.Update(yawRate, up, 0.01);
	double x[3];
	const double unitX[3] = {1, 0, 0};
	t.ToWorld(unitX, x);
	CHECK(Near(x[0], 0, 0.02) && Near(x[2], -1, 0.02)); // +x turned to -z (counter-clockwise seen from above)
	// tilt error is pulled back by gravity: start 30 degrees off, stay still
	Fusion d;
	d.Update(still, up, 0);
	const double roll[3] = {0, 0, M_PI / 6};
	for (int i = 0; i < 100; i++)
		d.Update(roll, up, 0.01); // the gyro says it rolled 30 degrees, gravity says it did not
	for (int i = 0; i < 1000; i++)
		d.Update(still, up, 0.01);
	double yy[3];
	d.ToWorld(unitY, yy);
	CHECK(yy[1] > 0.99);
	// a hard shake (3 g) does not tilt it
	Fusion s;
	s.Update(still, up, 0);
	const double shake[3] = {25, 9.81, 0};
	for (int i = 0; i < 50; i++)
		s.Update(still, shake, 0.01);
	s.ToWorld(unitY, yy);
	CHECK(yy[1] > 0.9999);
}

static void TestConfig()
{
	std::string json = R"({"CalibrationInformation":{"InertialSensors":[
	 {"SensorType":"CALIBRATION_InertialSensorType_Gyro","Rt":{"Rotation":[1,0,0,0,1,0,0,0,1],"Translation":[0,0,0]},
	  "MixingMatrixTemperatureModel":[1,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 1,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 1,0,0,0],
	  "BiasTemperatureModel":[0.1,0,0,0, 0.2,0,0,0, 0.3,0,0,0]},
	 {"SensorType":"CALIBRATION_InertialSensorType_Accelerometer","Rt":{"Rotation":[0,1,0,1,0,0,0,0,-1],"Translation":[0,0.1,0]},
	  "MixingMatrixTemperatureModel":[2,9,9,9, 0,0,0,0, 0,0,0,0, 0,0,0,0, 2,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 2,0,0,0],
	  "BiasTemperatureModel":[1,0,0,0, 2,0,0,0, 3,0,0,0]}],
	 "ControllerLeds":[{"Position":[0.01,0.02,0.03],"Normal":[0,1,0]},{"Position":[1,2,3],"Normal":[1,0,0]}],
	 "Metadata":{"SerialId":"x"}}})";
	json.append(3, '\0'); // the block's padding
	Config c;
	CHECK(ParseConfig(json.data(), json.size(), c));
	CHECK(c.hasAcc && c.hasGyro && c.leds.size() == 2);
	CHECK(Near(c.imu.gyro.bias[0], 0.1) && Near(c.imu.gyro.bias[2], 0.3));
	CHECK(Near(c.imu.acc.mix[0], 2) && Near(c.imu.acc.mix[1], 0) && Near(c.imu.acc.mix[8], 2));
	CHECK(Near(c.imu.acc.rot[1], 1) && Near(c.imu.acc.rot[8], -1));
	CHECK(Near(c.leds[0].pos[2], 0.03) && Near(c.leds[1].normal[0], 1));
	Config bad;
	CHECK(!ParseConfig("{\"CalibrationInformation\":{}}", 30, bad));
	CHECK(!ParseConfig("not json", 8, bad));
}

//! a q1wmrd file as q1wmrd makes it at start: unlinked, then a new one
static void WriteShm(const char *path, uint32_t version)
{
	unlink(path);
	q1wmr_shm s{};
	s.magic = Q1WMR_SHM_MAGIC;
	s.version = version;
	FILE *f = fopen(path, "wb");
	fwrite(&s, sizeof s, 1, f);
	fclose(f);
}

static void TestShmMap()
{
	char path[] = "/tmp/test_q1wmr_shm_XXXXXX";
	close(mkstemp(path));
	ShmMap m;
	WriteShm(path, Q1WMR_SHM_VERSION + 1);
	CHECK(!m.Open(path) && !m.Get()); // another layout: not mapped
	WriteShm(path, Q1WMR_SHM_VERSION);
	CHECK(m.Open(path) && m.Get() && !m.Replaced(path));
	// q1wmrd restarted: the reader must see that its mapping is the old file (2026-12-18: the controllers vanished)
	WriteShm(path, Q1WMR_SHM_VERSION);
	CHECK(m.Replaced(path));
	CHECK(m.Open(path) && !m.Replaced(path));
	unlink(path);
	CHECK(m.Replaced(path)); // q1wmrd stopped and its file removed
	m.Close();
	CHECK(!m.Get() && !m.Replaced(path));
}

//! The LED control packet as Monado's fill_timesync_packet lays it out, the device clock and the exposure schedule
//! The clock over two minutes of a Bluetooth link as measured (2026-12-18): the fastest report of each second 0 to 7 ms
//! over the link's delay, the controller's clock drifting 6 us a second (the most measured), and the link 5 ms slower
//! for good after 80 s.
//! The flash time must stay within half a millisecond of the truth (the 1 s minimum it replaced: up to 7 ms off).
static void TestClockJitter()
{
	q1wmr::DeviceClock clock;
	const int64_t boot = 1000000000, base = 4000000;
	const double drift = 6e-6;
	uint32_t seed = 7;
	auto rnd = [&]() { return (seed = seed * 1103515245u + 12345u) >> 8 & 0xffff; }; // 0..65535
	double worst = 0, worstOld = 0, worstAfterStep = 0;
	int64_t lastFloor = 0, floorSecond = -1;
	std::vector<std::pair<int64_t, int64_t>> recent; // arrival, delay: the old estimator (the last second's minimum)
	for (int i = 0; i < 120000 / 9; i++) {
		const int64_t sampleNs = boot + 2000000000ll + i * 9000000ll;
		const int64_t second = (sampleNs - boot) / 1000000000;
		if (second != floorSecond) // this second's fastest report: 0 to 7 ms over the link's delay
			floorSecond = second, lastFloor = (rnd() % 4 == 0) ? rnd() % 300000 : rnd() % 7000 * 1000;
		const int64_t linkNs = base + (int64_t)(drift * (sampleNs - boot)) + (second >= 80 ? 5000000 : 0);
		const int64_t arrival = sampleNs + linkNs + lastFloor + (rnd() % 3 ? rnd() % 15000 * 1000 : 0);
		const uint32_t ticks = (uint32_t)((sampleNs - boot) / 100);
		clock.Push(arrival, ticks);
		recent.push_back({arrival, arrival - (int64_t)ticks * 100});
		while (arrival - recent.front().first >= 1000000000)
			recent.erase(recent.begin());
		uint64_t us;
		if (second < 25 || !clock.ToDeviceUs(arrival, arrival, us)) // the window filled
			continue;
		// the offset the clock uses against the link's true delay (ticks are exact here: drift in the delay only)
		const double err = fabs((double)(arrival - (int64_t)us * 1000) - (double)(boot + linkNs)) / 1e6;
		int64_t oldOff = recent.front().second;
		for (const auto &r : recent)
			oldOff = std::min(oldOff, r.second);
		const double errOld = fabs((double)(oldOff - (boot + linkNs))) / 1e6;
		if (second < 80)
			worst = std::max(worst, err), worstOld = std::max(worstOld, errOld);
		else if (second >= 105) // the window filled again after the restart (5 s to see the step, then 20 s)
			worstAfterStep = std::max(worstAfterStep, err);
	}
	printf("test_q1wmr: clock: %.2f ms off at worst (the last second's minimum: %.2f), %.2f once the link slowed\n", worst,
	       worstOld, worstAfterStep);
	CHECK(worst < 0.3 && worstOld > 3 && worstAfterStep < 0.3);
}

static void TestLedSync()
{
	uint8_t b[12];
	const uint64_t us = 0x123456789abcdull; // 49 bits
	q1wmr::LedControlPacket(b, 0x42, 2, 300, us, 800, 1);
	// decoded back field by field
	CHECK(b[0] == 0x03 && b[1] == 0x42 && (b[2] & 3) == 2);
	CHECK(((b[2] >> 2) | (b[3] & 7) << 6) == 300);
	uint64_t t = (uint64_t)(b[3] >> 3);
	for (int i = 4; i <= 9; i++)
		t |= (uint64_t)b[i] << (5 + 8 * (i - 4));
	t |= (uint64_t)(b[10] & 3) << 53;
	CHECK(t == us);
	CHECK(((b[10] >> 2) | (b[11] & 0x1f) << 6) == 800 && ((b[11] >> 5) & 3) == 1);
	q1wmr::LedControlPacket(b, 0, 1, 1000, 0, 5000, 1); // clamped: pulse 399, u2 1023
	CHECK(((b[2] >> 2) | (b[3] & 7) << 6) == 399 && ((b[10] >> 2) | (b[11] & 0x1f) << 6) == 1023);

	// the clock: samples every 8.7 ms, Bluetooth delays of 3 to 12 ms, the ticks wrapping on the way
	q1wmr::DeviceClock clock;
	const int64_t boot = 5000000000; // the device's tick 0 in CLOCK_MONOTONIC
	uint64_t dev;
	CHECK(!clock.ToDeviceUs(boot, boot, dev));
	int64_t now = 0;
	for (int i = 0; i < 300; i++) {
		const int64_t sampleNs = boot + 429000000000ll + i * 8700000ll; // past 2^32 ticks of 100 ns
		now = sampleNs + 3000000 + (int64_t)((i * 2654435761u) % 9000000u);
		clock.Push(now, (uint32_t)((sampleNs - boot) / 100));
	}
	CHECK(clock.ToDeviceUs(now + 20000000, now, dev));
	// the fastest delay seen (3 ms) is taken for the link's: device time = mono - 3 ms, within that window's spread
	const double err = (double)dev - (now + 20000000 - boot - 3000000) / 1000.0;
	CHECK(fabs(err) < 300);
	// the last sample's own time: its arrival less the delay, give or take that same spread
	int64_t sampleAt = 0;
	CHECK(clock.LastSampleNs(now, sampleAt));
	CHECK(llabs(sampleAt - (boot + 429000000000ll + 299 * 8700000ll + 3000000)) < 300000);
	CHECK(!clock.ToDeviceUs(now, now + 2000000000ll, dev)); // nothing in the last second

	// the exposures: 30 a second, one frame set missed
	q1wmr::Exposures e;
	CHECK(e.Next(1000) == 0);
	const int64_t p = 33366666;
	for (int i = 0; i < 40; i++)
		if (i != 17)
			e.Add(1000000000ll + i * p);
	CHECK(llabs(e.Period() - p) < 50000);
	// a packet's exposure: its flash (13.6 ms before the exposure) at least 12 ms ahead, never in the past. Just after an
	// exposure (the frame set read 20 ms after its capture): two ahead, the flash 33 ms later
	{
		const int64_t last = 1000000000ll + 39 * p, now = last + 20000000, off = -13600000;
		const int64_t tgt = e.Target(now, off, 12000000);
		CHECK(tgt + off >= now + 12000000 && tgt + off - p < now + 12000000);
		CHECK(e.Next(now + 10000000) + off < now); // what was sent before: a flash already past
	}
	const int64_t last = 1000000000ll + 39 * p;
	CHECK(e.Next(last) == last);
	CHECK(llabs(e.Next(last + 10000000) - (last + p)) < 100000);
	CHECK(llabs(e.Next(last + p + 1) - (last + 2 * p)) < 200000);
}

int main()
{
	TestKinds();
	TestFirmware();
	TestInput();
	TestHaptics();
	TestCalibration();
	TestFusion();
	TestConfig();
	TestShmMap();
	TestLedSync();
	TestClockJitter();
	printf(fails ? "test_q1wmr: %d failure(s)\n" : "test_q1wmr: ok\n", fails);
	return fails ? 1 : 0;
}
