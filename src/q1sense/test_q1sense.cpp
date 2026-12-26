// test_q1sense.cpp: q1sense_proto.h on made-up reports, laid out as Monado's structs say (no controller's own report has
// been seen).  g++ -std=c++17 test_q1sense.cpp -o t && ./t
#include <initializer_list>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "q1sense_leds.h"
#include "q1sense_motion.h"
#include "q1sense_proto.h"

using namespace q1sense;

#define CHECK(x)                                                                                                        \
	do {                                                                                                            \
		if (!(x)) {                                                                                             \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x);                                         \
			exit(1);                                                                                        \
		}                                                                                                       \
	} while (0)

static bool Near(float a, float b) { return fabsf(a - b) < 1e-3f; }

static void Seal(uint8_t *r, size_t len, uint8_t seed) { Put32(r + len - 4, ReportCrc(seed, r, len)); }

static void TestCrc()
{
	CHECK(Crc32(0, (const uint8_t *)"123456789", 9) == 0xcbf43926u); // CRC-32's published check value
	CHECK(Crc32(Crc32(0, (const uint8_t *)"1234", 4), (const uint8_t *)"56789", 5) == 0xcbf43926u);
}

static void TestInput()
{
	uint8_t r[kInputLen] = {0x31};
	uint8_t *c = r + 2;
	c[0] = 255, c[1] = 0, c[2] = 255, c[3] = 51, c[4] = 102;
	c[7] = 0x02 | 0x20, c[8] = 0x10 | 0x02, c[9] = 0x01 | 0x04;
	Put32(c + 11, 0x01020304);
	Put16(c + 15, (uint16_t)-5), Put16(c + 25, 700);
	Put32(c + 27, 3000000), c[41] = 0x15, Put32(c + 43, 42), Put32(c + 47, 3000300);
	Seal(r, sizeof(r), kSeedInput);
	Input in;
	CHECK(ParseInput(r, sizeof(r), true, in));
	CHECK(in.buttons == (kPs | kMenu | kLowFace | kSqueeze));
	CHECK(in.touches == (kTouchHighFace | kTouchStick));
	CHECK(Near(in.stick[0], 127 / 128.0f) && Near(in.stick[1], 1.0f));
	CHECK(Near(in.trigger, 1) && Near(in.trigger_proximity, 0.2f) && Near(in.squeeze_proximity, 0.4f));
	CHECK(in.seq == 0x01020304 && in.gyro[0] == -5 && in.accel[2] == 700);
	CHECK(in.imu_ticks == 3000000 && in.host_us == 42 && in.device_ticks == 3000300);
	CHECK(TicksToNs(in.imu_ticks) == 1000000000 && NsToTicks(1000000000) == 3000000);
	CHECK(in.charging && Near(in.battery, 0.55f));
	// the same bits on the left controller: none of the right's buttons
	CHECK(ParseInput(r, sizeof(r), false, in) && in.buttons == kPs);
	// full, and a fault
	c[41] = 0x20, Seal(r, sizeof(r), kSeedInput);
	CHECK(ParseInput(r, sizeof(r), true, in) && Near(in.battery, 1));
	c[41] = 0xb3, Seal(r, sizeof(r), kSeedInput);
	CHECK(ParseInput(r, sizeof(r), true, in) && in.battery == -1 && !in.charging);
	// refused: one bit wrong, another id, another length
	r[20] ^= 1;
	CHECK(!ParseInput(r, sizeof(r), true, in));
	r[20] ^= 1, r[0] = 0x01, Seal(r, sizeof(r), kSeedInput);
	CHECK(!ParseInput(r, sizeof(r), true, in));
	CHECK(!ParseInput(r, 10, true, in));
}

static void TestCalibration()
{
	uint8_t d[kCalibrationLen] = {0};
	for (int i = 0; i < 3; i++) {
		Put16(d + 0x24 + 2 * i, 10);
	}
	for (int off : {0x00, 0x0e, 0x1c})
		Put16(d + off, 8292); // +1 g: 8192 above a middle of 100
	for (int off : {0x06, 0x14, 0x22})
		Put16(d + off, (uint16_t)-8092);
	for (int off : {0x2a, 0x38, 0x46})
		Put16(d + off, 8857);
	for (int off : {0x30, 0x3e, 0x4c})
		Put16(d + off, (uint16_t)-8837);
	Put16(d + 0x4e, 540), Put16(d + 0x50, 540);
	uint8_t got[kCalibrationLen] = {0};
	for (int half = 0; half < 2; half++) {
		uint8_t r[kFeatureLen] = {kCalibrationFeature, (uint8_t)(half ? 0x81 : 0)};
		memcpy(r + 2, d + half * 58, 58);
		Seal(r, sizeof(r), kSeedFeature);
		CHECK(AddCalibrationPart(r, sizeof(r), got) == half + 1);
		r[5] ^= 0x80;
		CHECK(AddCalibrationPart(r, sizeof(r), got) == 0);
	}
	CHECK(!memcmp(d, got, sizeof(d)));
	Calibration c;
	CHECK(ParseCalibration(got, c));
	for (int i = 0; i < 3; i++) {
		CHECK(Near(c.accel_bias[i], 100) && Near(c.accel_scale[i] * 8192, 9.80665f));
		CHECK(Near(c.gyro_bias[i], 10) && Near(c.gyro_scale[i] * 8847, 540 * 0.017453292f));
	}
	uint8_t zero[kCalibrationLen] = {0};
	CHECK(!ParseCalibration(zero, c));
}

static void TestOutput()
{
	uint8_t r[kOutputLen];
	Output o;
	o.sequence = 5, o.counter = 9, o.host_us = 0x11223344;
	o.leds.phase = kLedPrescan, o.leds.sequence = 3, o.leds.period = 20;
	o.leds.position = 0xaabbccdd, o.leds.cycle = 100000000; // 33.3 ms: the Quest's CONTROLLER frames
	OutputReport(r, o);
	CHECK(r[0] == 0x31 && r[1] == 0x50 && r[2] == 0x10);
	CHECK(r[3] == 0 && r[5] == 0); // nothing asked of the motors
	CHECK(U32(r + 18) == 0x11223344);
	CHECK(r[22] == 1 && r[23] == 3 && r[24] == 20 && U32(r + 25) == 0xaabbccdd && U32(r + 29) == 100000000);
	CHECK(r[33] == 0xff && r[36] == 0xff && r[37] == 0 && r[41] == 9 && r[42] == 0);
	CHECK(U32(r + 74) == ReportCrc(kSeedOutput, r, kOutputLen));
	int8_t pcm[kHapticLen] = {-128};
	pcm[31] = 127;
	o.rumble = true, o.amplitude = 200, o.trigger_off = true, o.haptics = pcm;
	OutputReport(r, o);
	CHECK(r[3] == (0x03 | 0x40 | 0x04) && r[5] == 200 && r[7] == 0x05 && r[42] == 0x80 && r[73] == 127);
	uint8_t p[kPollingLen];
	PollingRateReport(p);
	CHECK(p[0] == 0x08 && p[1] == 0x0e && p[2] == 0x0c && p[3] == 0 && p[4] == 0x02);
	CHECK(U32(p + 44) == ReportCrc(kSeedSetFeature, p, kPollingLen));
}

static void TestMotion()
{
	Motion m;
	for (int i = 0; i < 3; i++)
		m.cal.gyro_bias[i] = 0, m.cal.gyro_scale[i] = 0.001f, m.cal.accel_bias[i] = 0, m.cal.accel_scale[i] = 0.001f;
	Input in = {};
	in.accel[1] = in.accel[2] = 6934; // held level: 1 g between the IMU's y and z
	CHECK(m.Update(in));
	CHECK(Near((float)m.acc[0], 0) && fabs(m.acc[1] - 9.806) < 0.01 && fabs(m.acc[2]) < 1e-6);
	CHECK(fabs(m.fusion.q[0] - 1) < 1e-6);
	CHECK(!m.Update(in)); // the same sample again
	// a quarter turn to the left (about up) in 1 s, the ticks wrapping on the way
	Motion t = m;
	in.gyro[1] = in.gyro[2] = 1111;
	for (int i = 1; i <= 100; i++) {
		in.imu_ticks += 30000;
		CHECK(t.Update(in));
	}
	const double ahead[3] = {0, 0, -1};
	double w[3];
	t.fusion.ToWorld(ahead, w);
	CHECK(fabs(w[0] + 1) < 0.01 && fabs(w[1]) < 0.01 && fabs(w[2]) < 0.02);
}

static void TestClock()
{
	Clock c;
	const int64_t boot = 5000000000000; // the host's time at the controller's 0
	uint32_t ticks = 0xfffff000u;       // about to wrap
	const uint32_t first = ticks;
	int64_t host = 0;
	for (int i = 0; i < 4000; i++, ticks += 24000) { // 8 ms apart, 32 s; a little late at least, up to 10 ms more
		host = boot + (int64_t)i * 8000000;
		c.Report(ticks, host + Clock::kLeastNs + (i * 7919 % 100) * 100000);
	}
	ticks -= 24000;
	CHECK(llabs(c.ToHost(ticks) - host) < 200000);
	CHECK(llabs(c.ToHost(ticks - 15000) - (host - 5000000)) < 200000);
	CHECK((int32_t)(c.ToTicks(host + 20000000) - ticks - 60000) < 600 && ticks < first);
	// the flash's middle is on the exposure at the home phase, and moves with the phase
	const Leds l = FlashOn(c, host + 50000000, kHomeUs, 33333333, 7), n = FlashOn(c, host + 50000000, kHomeUs + 700, 33333333, 8);
	CHECK(llabs(c.ToHost(l.position) + 1050000 - (host + 50000000)) < 2000);
	CHECK(abs((int)(n.position - l.position) - 2100) <= 1 && l.cycle == 99999999 && l.sequence == 7 && l.phase == kLedPrescan);
	c.Report(1000, host + 100000000); // the controller started again
	CHECK(llabs(c.ToHost(1000) - (host + 100000000 - Clock::kLeastNs)) < 1000);
}

static void TestVibration()
{
	Vibration v(5);
	CHECK(v.Step(5, 1, 1, 0) == -1);
	CHECK(v.Step(6, 0.5f, 0.1f, 0) == 128 && v.On());
	CHECK(v.Step(6, 0.5f, 0.1f, 99000000) == -1);
	CHECK(v.Step(6, 0.5f, 0.1f, 101000000) == 0 && !v.On());
	CHECK(v.Step(6, 0.5f, 0.1f, 200000000) == -1);
	CHECK(v.Step(7, 2, 60, 0) == 255 && v.Step(7, 2, 60, 5000000000) == 0); // 5 s at most
	CHECK(v.Step(8, 1, 0, 0) == 0 && !v.On());                               // asked to stop
}

static void TestSlot()
{
	Input in = {};
	in.buttons = kPs | kHighFace, in.touches = kTouchTrigger;
	CHECK(SlotButtons(in) == (Q1WMR_BTN_HOME | Q1WMR_BTN_SECONDARY | Q1WMR_BTN_TRIGGER_TOUCH));
	float s[2];
	const float rest[2] = {0.05f, -0.05f}, full[2] = {0, 1}, corner[2] = {1, 1};
	Stick(rest, s);
	CHECK(s[0] == 0 && s[1] == 0);
	Stick(full, s);
	CHECK(Near(s[1], 1));
	Stick(corner, s);
	CHECK(Near(s[0], 0.7071f) && Near(s[1], 0.7071f));
}

static void TestLeds()
{
	double middle[3] = {};
	for (int i = 0; i < kLeds; i++) {
		const Led r = LedOf(true, i), l = LedOf(false, i);
		double n = 0, out = 0;
		for (int k = 0; k < 3; k++) {
			const double x = r.pos[k] - kMiddle[1][k], sign = k ? 1 : -1;
			middle[k] += x / kLeds, n += r.normal[k] * r.normal[k], out += x * r.normal[k];
			CHECK(fabs(l.pos[k] - kMiddle[0][k] - sign * x) < 1e-9 && l.normal[k] == sign * r.normal[k]);
		}
		CHECK(fabs(n - 1) < 0.03 && out > 0.02); // each shines away from the middle
		for (int j = 0; j < i; j++) {
			const Led o = LedOf(true, j);
			CHECK(hypot(hypot(r.pos[0] - o.pos[0], r.pos[1] - o.pos[1]), r.pos[2] - o.pos[2]) > 0.015);
		}
	}
	for (int k = 0; k < 3; k++)
		CHECK(fabs(middle[k]) < 1e-4);
}

int main()
{
	TestCrc();
	TestInput();
	TestCalibration();
	TestOutput();
	TestMotion();
	TestClock();
	TestVibration();
	TestSlot();
	TestLeds();
	printf("q1sense: ok\n");
	return 0;
}
