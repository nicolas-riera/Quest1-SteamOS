// Unit test of q1wmr_proto.h, q1wmr_start.h, q1wmr_config.h and q1wmr_shm_map.h (the WMR controllers' protocol, calibration, IMU
// fusion, the reader's mapping of q1wmrd's shared memory).
// g++ -std=c++17 test_q1wmr.cpp && ./a.out
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "q1wmr_config.h"
#include "q1wmr_ledsync.h"
#include "q1wmr_proto.h"
#include "q1wmr_shm_map.h"
#include "q1wmr_start.h"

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

//! A controller that answers after `late` ns, or never the commands in `deaf`; its usual reports come every 14 ms meanwhile
struct FakeController
{
	int64_t now = 0, late = 10000000, answerAt = 0;
	std::set<int> deaf;
	std::vector<int> asked;
	int writeError = 0, goneAt = -1, reads = 0;
	uint8_t buf[256];

	bool Write(const uint8_t *d, size_t n)
	{
		if (writeError) {
			errno = writeError;
			return false;
		}
		CHECK(n == (size_t)kCmdSize && d[0] == 0x06);
		asked.push_back(d[1]);
		answerAt = deaf.count(d[1]) ? 0 : now + late;
		return true;
	}
	int Read(int)
	{
		if (reads++ == goneAt) {
			errno = EIO;
			return -1;
		}
		now += 14000000;
		memset(buf, 0, sizeof(buf));
		if (answerAt && now >= answerAt) {
			answerAt = 0;
			buf[0] = asked.back() == kCmdRead ? 0x02 : 0x06, buf[2] = (uint8_t)asked.back();
			return kAnswerSize;
		}
		buf[0] = 0x01;
		return 45;
	}
	int64_t Now() const { return now; }
	bool Stop() const { return false; }
};

static void TestStart()
{
	std::vector<std::string> said;
	auto log = [&](const char *what, const Exchange &x) { said.push_back(std::string(what) + ": " + x.Text()); };
	// slow to answer (0.5 s was not enough): waited for, and asked once
	FakeController slow;
	slow.late = 2000000000;
	CHECK(ResetController(slow, log) && said.empty());
	CHECK((slow.asked == std::vector<int>{kCmdReset, kCmdQuiesce}));
	// no answer to the reset: said, with what came instead, and it goes on
	FakeController deaf;
	deaf.deaf = {kCmdReset};
	CHECK(ResetController(deaf, log) && said.size() == 1 && deaf.asked.size() == 2);
	CHECK(said.size() == 1 && said[0].find("reset: no answer (2") == 0);
	CHECK(deaf.now > 3000000000 && deaf.now < 4000000000);
	// not writable, or gone meanwhile: nothing more is asked
	said.clear();
	FakeController shut;
	shut.writeError = EIO;
	CHECK(!ResetController(shut, log) && said.size() == 1 && said[0].find("not sent") != std::string::npos);
	FakeController gone;
	gone.goneAt = 0;
	CHECK(!ResetController(gone, log) && gone.asked.size() == 1 && said.size() == 2 && said[1].find("went away") != std::string::npos);
}

static void TestRetries()
{
	Retries r;
	const std::string one = "0005:045E:065B.0001", again = "0005:045E:065B.0002";
	int64_t now = 0;
	int tries = 0;
	for (; now < 155000000000; now += 1000000000) // the 155 s of the log: 139 tries
		if (r.Due(one, now))
			tries++, r.Failed(one, now);
	CHECK(tries >= 10 && tries <= 15);
	CHECK(r.Failed(one, now) == 16 && !r.Due(one, now + 15000000000) && r.Due(one, now + 16000000000));
	CHECK(r.Due(again, now)); // switched off and on: at once
	r.Started(one);
	CHECK(r.Due(one, now) && r.Failed(one, now) == 1);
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
	CHECK(Near(c.imu.acc.t[1], 0.1) && Near(c.imu.gyro.t[1], 0));
	// the sensor sits where Rt sends the LEDs' frame to its origin, R p + t = 0: here not t itself
	double at[3];
	SensorPosition(c.imu.acc, at);
	CHECK(Near(at[0], -0.1) && Near(at[1], 0) && Near(at[2], 0));
	SensorCal tilted; // 90 degrees about x, which is not its own transpose
	const double rx[9] = {1, 0, 0, 0, 0, -1, 0, 1, 0};
	for (int i = 0; i < 9; i++)
		tilted.rot[i] = rx[i];
	tilted.t[2] = 0.1;
	SensorPosition(tilted, at);
	CHECK(Near(at[0], 0) && Near(at[1], -0.1) && Near(at[2], 0));
	for (int i = 0; i < 3; i++)
		CHECK(Near(rx[3 * i] * at[0] + rx[3 * i + 1] * at[1] + rx[3 * i + 2] * at[2] + tilted.t[i], 0));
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

//! A controller on a Bluetooth link that fetches its reports late (as measured 2026-12-19: 0 to 25 ms), the host's
//! packets delivered after 1.5 to 9 ms, its clock drifting 6 us a second, for two minutes: the offset must stay within
//! 0.7 ms of the truth, and never further than it says, also once the reports are 5 ms slower for good (80 s). From the
//! reports' smallest delay alone, as until then, it is off by that delay.
static void TestTimeSync()
{
	q1wmr::TimeSync clock;
	const int64_t boot = 1000000000;
	uint32_t seed = 7;
	auto rnd = [&](int64_t n) { return (int64_t)((seed = seed * 1103515245u + 12345u) >> 8 & 0xffff) * n / 65536; };
	auto dev = [&](int64_t mono) { return (int64_t)((mono - boot) * (1 + 6e-6)); }; // the controller's time, ns
	double worst = 0, worstUpper = 0;
	int64_t error = 0, smallest = INT64_MAX, rx = 0;
	uint8_t counter = 0, got = 0;
	uint64_t us;
	CHECK(!clock.ToDeviceUs(boot, boot, us));
	for (int i = 0; i < 12000; i++) {
		const int64_t t = boot + 400000000000ll + i * 10000000ll; // past 2^32 ticks of 100 ns on the way
		const int64_t slow = i >= 8000 ? 5000000 : 0;
		clock.Sent(counter, t);
		const int64_t in = t + 1500000 + rnd(7500000), sample = t + 9500000; // received before this report's sample
		rx = in, got = counter++;
		const int64_t arrival = sample + 6000000 + 2300000 + slow + rnd(rnd(3) ? 25000000 : 500000);
		uint8_t b[45] = {0x01};
		auto put = [&](int at, int64_t ns) {
			const uint32_t v = (uint32_t)(ns / 100);
			for (int k = 0; k < 4; k++)
				b[at + k] = (uint8_t)(v >> (8 * k));
		};
		put(29, dev(sample));
		put(41, (dev(sample) + 6000000 + dev(rx)) / 2); // the report's own time is 6 ms after the sample
		b[39] = 0x53, b[40] = got;
		clock.Report(b, arrival);
		smallest = std::min(smallest, arrival - dev(sample));
		int64_t off;
		if (i < 2500 || !clock.Offset(arrival, off, &error)) // the window filled
			continue;
		const int64_t truth = arrival - dev(arrival);
		CHECK(llabs(off - truth) <= error + 150000 && error < 11000000); // the drift over the window besides
		if (slow)
			continue;
		worst = std::max(worst, fabs((double)(off - truth)) / 1e6);
		worstUpper = std::max(worstUpper, fabs((double)(smallest - 6000000 - truth)) / 1e6);
	}
	printf("test_q1wmr: clock: %.2f ms off at worst (from the reports' smallest delay alone: %.2f)\n", worst, worstUpper);
	CHECK(worst < 0.7 && worstUpper > 1.5);
	int64_t at = 0;
	const int64_t end = boot + 400000000000ll + 11999 * 10000000ll + 9500000;
	CHECK(clock.LastSampleNs(end + 11000000, at) && llabs(at - end) < 3500000);
	CHECK(!clock.ToDeviceUs(end, end + 2000000000ll, us)); // nothing in the last second
}

//! What lost the controllers on 2026-12-20: polled slowly for its first seconds, then every 5 ms, the reports wait 9.2 ms
//! more and the packets 2.6 for as long as it is tracked (here half an hour, the link stalled for 4 s on the way). The
//! flash is 3 ms wide: the offset must stay within a millisecond. With the bounds of the last 20 s it moved by 3.3 ms.
static void TestTimeSyncPolledFast(double ppm)
{
	q1wmr::TimeSync clock;
	const int64_t boot = 1000000000, start = boot + 100000000000ll;
	uint32_t seed = 11;
	auto rnd = [&](int64_t n) { return (int64_t)((seed = seed * 1103515245u + 12345u) >> 8 & 0xffff) * n / 65536; };
	auto dev = [&](int64_t mono) { return (int64_t)((double)(mono - boot) * (1 + ppm * 1e-6)); };
	uint8_t counter = 0;
	double worst = 0, first = 0;
	int64_t lastIn = 0;
	for (int64_t t = start; t < start + 1800000000000ll; t += t < start + 3000000000ll ? 25000000 : 10000000) {
		const bool fast = t >= start + 3000000000ll;
		const int64_t stall = t > start + 600000000000ll && t < start + 604000000000ll ? start + 604000000000ll - t : 0;
		const uint8_t c = counter;
		counter = (uint8_t)(counter + (fast ? 2 : 1)); // the other packets
		clock.Sent(c, t);
		const int64_t in = std::max(lastIn + 1000, t + 1500000 + rnd(1200000) + (fast ? 2600000 : 0)), sample = in + 3000000;
		lastIn = in;
		uint8_t b[45] = {0x01};
		auto put = [&](int at, int64_t ns) {
			const uint32_t v = (uint32_t)(ns / 100);
			for (int k = 0; k < 4; k++)
				b[at + k] = (uint8_t)(v >> (8 * k));
		};
		put(29, dev(sample));
		put(41, (dev(sample) + dev(in)) / 2);
		b[39] = 0x53, b[40] = c;
		const int64_t arrival = sample + 1500000 + rnd(1200000) + (fast ? 9200000 : 0) + stall;
		if (stall && rnd(100) < 50)
			clock.Sent(c, arrival - 2000000); // its counter used again meanwhile
		clock.Report(b, arrival);
		int64_t off;
		if (t < start + 2000000000ll || !clock.Offset(arrival, off))
			continue;
		const double e = (double)(off - (arrival - dev(arrival))) / 1e6;
		if (!fast)
			first = e;
		worst = std::max(worst, fabs(e));
	}
	printf("test_q1wmr: clock, polled fast for 30 min at %.0f ppm: %.2f ms off at worst (%.2f when slow), drift read %.1f\n", ppm,
	       worst, first, clock.Drift());
	CHECK(worst < 1.0);
}

//! A controller put down for a while can start its clock again (worn, 2026-12-27): a sample is never dated after its report came. The
//! clock then seemed to go on by up to 429 s, and half of that went into the dates for half a second: the driver's filter, given
//! those, took no other sample for minutes. In SteamVR the controller stood still, its turn too, and only its buttons worked.
static void TestTimeSyncClockStartsAgain()
{
	for (const int64_t was : {30000000000ll, 200000000000ll, 420000000000ll}) { // how long it had run
		q1wmr::TimeSync clock;
		const int64_t boot = 1000000000, again = boot + was;
		int wrong = 0, dated = 0;
		uint8_t counter = 0;
		for (int64_t t = again - 20000000000ll; t < again + 20000000000ll; t += 5000000) {
			const int64_t sample = t + 4000000, arrival = sample + 3000000, from = sample < again ? boot : again;
			clock.Sent(counter, t);
			uint8_t b[45] = {0x01};
			auto put = [&](int at, int64_t ns) {
				const uint32_t v = (uint32_t)(ns / 100);
				for (int k = 0; k < 4; k++)
					b[at + k] = (uint8_t)(v >> (8 * k));
			};
			put(29, sample - from);
			put(41, sample - from - 1000000);
			b[39] = 0x53, b[40] = counter++;
			clock.Report(b, arrival);
			int64_t at;
			if (!clock.LastSampleNs(arrival, at))
				continue;
			dated++;
			wrong += at > arrival + 1000000 || at < arrival - 50000000;
		}
		CHECK(wrong == 0);
		CHECK(dated > 7900);
	}
}

//! Each exposure gets one packet, 24 to 36 ms before its flash and never more than two waiting, whatever the phase the cameras settled on, however late the
//! frame sets come (12 to 27 ms, measured), one lost now and then, and with the driver's dither and search of the phase (kLedLeadNs has what was measured)
static void TestEachExposureLit()
{
	uint32_t seed = 3;
	auto rnd = [&](int64_t n) { return (int64_t)((seed = seed * 1103515245u + 12345u) >> 8 & 0xffff) * n / 65536; };
	for (const int64_t period : {40000000ll, 33333333ll})
		for (int phase = -28000; phase <= -5000; phase += 500) {
			const int64_t start = 5000000000ll;
			q1wmr::Exposures e;
			std::vector<int> packets(1100);
			int bad = 0, k = 0;
			int64_t came = start + 12000000, now = start;
			std::vector<int64_t> flashes;
			for (; now < start + 1000 * period; now += 1000000 + rnd(5000000)) { // (the loop: a report every 5 ms)
				if (now >= came) {
					if (k % 97 != 96)
						e.Add(start + k * period + rnd(20000) - 10000);
					k++, came = start + k * period + 11900000 + rnd(15400000);
				}
				const int64_t off = (phase + (k % 2 ? 700 : -700)) * 1000ll, at = e.Due(now, off);
				if (!at || k < 20) // (the period is not known at first)
					continue;
				packets[(at - start + period / 2) / period]++;
				bad += at + off - now < q1wmr::kLedLeastLeadNs || at + off - now > q1wmr::kLedLeadNs;
				flashes.push_back(at + off);
				int waiting = 0;
				for (size_t i = flashes.size() - std::min<size_t>(flashes.size(), 5); i < flashes.size(); i++)
					waiting += flashes[i] > now;
				bad += waiting > 2;
			}
			int none = 0, twice = 0;
			for (int n = 30; n < 990; n++)
				none += packets[n] == 0, twice += packets[n] > 1;
			CHECK(none == 0 && twice == 0 && bad == 0);
		}
}

//! SAFETY (LedLevel): whatever the driver asks for, the LEDs pulse once a second at most. A pulse: down by a tenth or more
//! and up again by as much. The worst asked for here: every brightness in turn (2026-12-20), on and off at each exposure,
//! anything at random, and dark at random.
static void TestLedLevelNeverPulses()
{
	uint32_t seed = 3;
	auto rnd = [&](int n) { return (int)(((seed = seed * 1103515245u + 12345u) >> 8 & 0xffff) * (uint32_t)n >> 16); };
	for (int kind = 0; kind < 4; kind++) {
		q1wmr::LedLevel l;
		std::vector<std::pair<int64_t, int>> sent;
		int sweep = 10;
		for (int i = 0; i < 3000; i++) {
			const int64_t t = 5000000000ll + i * 33333333ll;
			sweep = sweep >= 399 ? 10 : std::min(399, sweep * 3 / 2 + 1);
			const int asked = kind == 0 ? sweep : kind == 1 ? (i & 1 ? 399 : 1) : 1 + rnd(399);
			if (kind == 3 && rnd(10) < 3) {
				l.Dark(t), sent.push_back({t, 0});
				continue;
			}
			l.Lit();
			sent.push_back({t, l.Next(asked, t)});
			CHECK(sent.back().second >= 1 && sent.back().second <= std::max(asked, 1));
		}
		if (kind == 3)
			continue; // dark: checked by the level it comes back with, below
		std::vector<int64_t> pulses; // when it turned up after a fall
		int top = sent[0].second, low = top;
		for (const auto &s : sent) {
			if (s.second <= low)
				low = s.second;
			else if (low * 10 <= top * 9 && s.second * 9 >= low * 10)
				pulses.push_back(s.first), top = low = s.second;
			if (s.second > top)
				top = low = s.second;
		}
		for (size_t i = 1; i < pulses.size(); i++)
			CHECK(pulses[i] - pulses[i - 1] >= 1000000000);
	}
	q1wmr::LedLevel l; // a strong light, then dark, then strong again: back from a low level, a second later
	int64_t t = 10000000000ll;
	int v = 0;
	for (int i = 0; i < 100; i++, t += 33333333)
		v = l.Next(399, t);
	CHECK(v == 399); // it does get there, in about 2 s
	l.Dark(t);
	l.Lit();
	for (const int64_t end = t + 990000000; t < end; t += 33333333)
		CHECK(l.Next(399, t) <= 20);
}

//! The LED control packet, field by field, and the exposure schedule
static void TestLedSync()
{
	uint8_t b[12];
	const uint64_t us = 0x123456789abcdull; // 49 bits
	q1wmr::LedControlPacket(b, 0x42, 2, 300, us, 2600, 1);
	// decoded back field by field
	CHECK(b[0] == 0x03 && b[1] == 0x42 && (b[2] & 3) == 2);
	CHECK(((b[2] >> 2) | (b[3] & 7) << 6) == 300);
	uint64_t t = (uint64_t)(b[3] >> 3);
	for (int i = 4; i <= 9; i++)
		t |= (uint64_t)b[i] << (5 + 8 * (i - 4));
	t |= (uint64_t)(b[10] & 3) << 53;
	CHECK(t == us);
	CHECK(((b[10] >> 2) | (b[11] & 0x1f) << 6) == 800 && ((b[11] >> 5) & 3) == 1);
	q1wmr::LedControlPacket(b, 0, 1, 1000, 0, 9000, 1); // clamped: brightness 399, 5000 us
	CHECK(((b[2] >> 2) | (b[3] & 7) << 6) == 399 && ((b[10] >> 2) | (b[11] & 0x1f) << 6) == 2000);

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

static void TestRest()
{
	q1wmr::RestDetector r;
	bool rest = false;
	// used, the chip polling it every 5 or 25 ms, with a few reports lost in a row
	for (int i = 0; i < 1000; i++)
		rest = rest || r.Update(i % 100 < 3 ? 0.070 : i % 2 ? 0.025 : 0.005, false);
	CHECK(!rest);
	// put down: 50 ms a sample, at rest after a second
	for (int i = 0; i < 19; i++)
		CHECK(!r.Update(0.050, false));
	CHECK(r.Update(0.050, false));
	CHECK(r.Update(0.050, false));
	// the clock's wrap or a pause says nothing
	CHECK(r.Update(400.0, false));
	// picked up
	CHECK(!r.Update(0.005, false));
	CHECK(!r.Update(0.050, false));
	// its sensors off: at rest at once, and still so while they are, however fast the reports
	CHECK(r.Update(0.005, true) && r.Update(0.050, true));
	CHECK(r.Update(0.050, false)); // on again, not used yet
	CHECK(!r.Update(0.005, false));
	// the report of a controller at rest: the six 24-bit values at 0, the rest as ever
	uint8_t rep[45] = {0x01, 0x00, 0x04, 0xb8, 0x84, 0x00, 0xff, 0xff, 0x77};
	q1wmr::Input in;
	CHECK(q1wmr::ParseInput(Q1WMR_KIND_REFERENCE, rep, 45, &in) && q1wmr::SensorsOff(in));
	for (int at : {9, 14, 17, 20, 28}) { // any of them, any of its bytes
		rep[at] = 1;
		CHECK(q1wmr::ParseInput(Q1WMR_KIND_REFERENCE, rep, 45, &in) && !q1wmr::SensorsOff(in));
		rep[at] = 0;
	}
	rep[18] = 0x11; // the temperature is no motion
	CHECK(q1wmr::ParseInput(Q1WMR_KIND_REFERENCE, rep, 45, &in) && q1wmr::SensorsOff(in));
}

//! A link that carries 40 packets a second for 5 s (the headset looks for devices) while 290 are wanted: without a limit
//! over a thousand wait at the end (the socket holds a few hundred); then the link is back and everything goes out again.
static void TestSendWindow()
{
	for (const bool limited : {false, true}) {
		q1wmr::SendWindow window;
		uint8_t counter = 200, reached = 77; // the controller's count from an earlier connection: wrong at first
		std::vector<uint8_t> queue;
		size_t most = 0;
		int sentAfter = 0;
		double carried = 0;
		for (int ms = 0; ms < 12000; ms++) {
			const int64_t t = 1000000000ll + ms * 1000000ll;
			const bool searching = ms >= 5000 && ms < 10000;
			if (ms * 29 % 100 < 29 && (!limited || window.Ready(counter, t))) {
				window.Sent(t);
				queue.push_back(counter++);
				sentAfter += ms >= 11000;
			}
			for (carried = std::min(carried + (searching ? 0.04 : 1.0), 2.0); carried >= 1 && !queue.empty(); carried--)
				reached = queue.front(), queue.erase(queue.begin());
			if (ms % 5 == 0) {
				uint8_t b[45] = {0x01};
				b[39] = 0x53, b[40] = reached;
				window.Report(b);
			}
			most = std::max(most, queue.size());
		}
		CHECK(limited ? most <= 40 : most > 1000);
		CHECK(!limited || sentAfter > 280);
	}
	// a controller that never says what reached it is not held back
	q1wmr::SendWindow window;
	uint8_t b[45] = {0x01};
	for (int i = 0; i < 300; i++) {
		CHECK(window.Ready((uint8_t)i, i));
		window.Sent(i);
		window.Report(b);
	}
}

int main()
{
	TestSendWindow();
	TestRest();
	TestKinds();
	TestFirmware();
	TestStart();
	TestRetries();
	TestInput();
	TestHaptics();
	TestCalibration();
	TestFusion();
	TestConfig();
	TestShmMap();
	TestLedSync();
	TestLedLevelNeverPulses();
	TestTimeSync();
	TestTimeSyncClockStartsAgain();
	TestEachExposureLit();
	for (const double ppm : {0.0, 6.0, -6.0, 15.0})
		TestTimeSyncPolledFast(ppm);
	printf(fails ? "test_q1wmr: %d failure(s)\n" : "test_q1wmr: ok\n", fails);
	return fails ? 1 : 0;
}
