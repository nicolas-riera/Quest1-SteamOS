// q1wmr_proto.h: the Windows Mixed Reality motion controllers' Bluetooth HID protocol, and their IMU.
//
// The protocol is Monado's (src/xrt/drivers/wmr: wmr_controller_base.c, wmr_controller_og.c, wmr_controller_hp.c,
// wmr_config.c, wmr_config_key.h; Copyright 2020-2023 N Madsen, Collabora Ltd, Jan Schmidt; BSL-1.0), rewritten here
// for q1wmrd. Checked on a reference controller (0x065b) on 2026-12-18; the Odyssey (0x065d) shares its report, the
// G2 (0x066a) has its own (Monado's wmr_controller_hp.c; not checked here, no G2 at hand).
//
// - Firmware commands: a 64-byte output report {0x06, cmd, block, addr (le32)}; the answer is a 78-byte input report
//   {code, 0, cmd echo, 0, block echo, remaining (le32), len, data[68]}. Read a block: cmd 0x02 with addr 0xffffffff,
//   then cmd 0x02 with addr = bytes still to read until none is left. Known blocks: 0 (firmware info), 2 (the
//   configuration, XOR-ed with wmr_config_key), 3 (the serial number at 0x84). Asking for a block that does not exist
//   makes the controller restart (it drops its connection, 2026-12-18): never probe others.
// - Haptics (HID descriptor, checked 2026-12-18): report 0x04 is a HID haptic controller. Its feature report lists
//   one waveform, ordinal 3 = 0x1004 (Buzz Continuous), duration 0 (continuous). Output {0x04, ordinal, intensity
//   0..100}: ordinal 3 starts the buzz, ordinal 2 (the HID haptics' Stop) ends it.
// - Input report 0x01, 44 bytes after the id, ~70 a second over Bluetooth: buttons, stick, trigger, trackpad (G2:
//   squeeze and A/B), battery, one accelerometer and one gyroscope sample, a 100 ns timestamp.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

#include "q1wmr_config_key.h"
#include "q1wmr_shm.h"

namespace q1wmr {

constexpr uint16_t kVendor = 0x045e;

inline uint32_t KindOf(uint16_t vendor, uint16_t product)
{
	if (vendor == 0x054c && (product == 0x0e45 || product == 0x0e46))
		return Q1WMR_KIND_SENSE;
	if (vendor != kVendor)
		return Q1WMR_KIND_NONE;
	switch (product) {
	case 0x065b: return Q1WMR_KIND_REFERENCE;
	case 0x065d: return Q1WMR_KIND_ODYSSEY;
	case 0x066a: return Q1WMR_KIND_G2;
	}
	return Q1WMR_KIND_NONE;
}

// --- firmware commands ------------------------------------------------------------------------------------------

constexpr uint8_t kCmdReset = 0x00;   //!< "reinit internal state" (answered with code 0x06)
constexpr uint8_t kCmdRead = 0x02;    //!< read a block (answered with code 0x02)
constexpr uint8_t kCmdQuiesce = 0x04; //!< with block 0xc1, addr 2: "quiesce/restart tasks" (code 0x06)
constexpr int kCmdSize = 64;
constexpr int kAnswerSize = 78;

inline void FwCommand(uint8_t out[kCmdSize], uint8_t cmd, uint8_t block, uint32_t addr)
{
	memset(out, 0, kCmdSize);
	out[0] = 0x06;
	out[1] = cmd;
	out[2] = block;
	out[3] = (uint8_t)addr;
	out[4] = (uint8_t)(addr >> 8);
	out[5] = (uint8_t)(addr >> 16);
	out[6] = (uint8_t)(addr >> 24);
}

struct FwAnswer
{
	uint8_t code, cmd, block, len;
	uint32_t remaining;
	const uint8_t *data;
};

//! An input report that answers command `cmd` with `code`; false for anything else (input reports, other answers).
inline bool ParseFwAnswer(const uint8_t *b, int n, uint8_t code, uint8_t cmd, FwAnswer *a)
{
	if (n != kAnswerSize || b[0] != code || b[2] != cmd)
		return false;
	a->code = b[0];
	a->cmd = b[2];
	a->block = b[4];
	a->remaining = b[5] | b[6] << 8 | b[7] << 16 | (uint32_t)b[8] << 24;
	a->len = b[9] > 68 ? 68 : b[9];
	a->data = b + 10;
	return true;
}

//! The configuration block (2): two bytes, then JSON XOR-ed with Monado's key (q1wmr_config_key.h). In place, on
//! the bytes after those two.
inline void Deobfuscate(uint8_t *json, size_t n)
{
	for (size_t i = 0; i < n; i++)
		json[i] ^= kConfigKey[i % sizeof(kConfigKey)];
}

// --- haptics ------------------------------------------------------------------------------------------------------

//! The output report that starts (amplitude > 0) or stops the vibration.
inline void HapticReport(uint8_t out[3], float amplitude)
{
	const int i = (int)lroundf((amplitude < 0 ? 0 : amplitude > 1 ? 1 : amplitude) * 100);
	out[0] = 0x04;
	out[1] = i > 0 ? 3 : 2; // ordinal 3: Buzz Continuous; 2: Stop
	out[2] = (uint8_t)(i > 0 ? i : 0);
}

// --- input report -----------------------------------------------------------------------------------------------

struct Input
{
	uint32_t buttons = 0; //!< enum q1wmr_button
	float trigger = 0, squeeze = 0, stick[2] = {0, 0}, pad[2] = {0, 0};
	uint8_t battery = 0; //!< Battery Strength 0..255 (HID page 6, usage 0x20 in the descriptor); sags under load
	int32_t acc[3] = {0, 0, 0}, gyro[3] = {0, 0, 0}; //!< raw
	int16_t temperature = 0;
	uint32_t ticks = 0; //!< 100 ns
};

inline int32_t Read24(const uint8_t *p)
{
	return (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
}

inline float Stick(int v) // 12 bits, 0x7ff in the middle
{
	float f = (float)(v - 0x7ff) / 0x7ff;
	return f > 1 ? 1 : f < -1 ? -1 : f;
}

//! A round dead zone, the rest rescaled to 0..1: the reference controller's stick rests off centre (0.04, 0.14 measured
//! 2026-12-18, left alone); Monado's G2 code has a dead zone too.
constexpr float kStickDeadZone = 0.2f;
inline void DeadZone(float s[2])
{
	const float r = sqrtf(s[0] * s[0] + s[1] * s[1]);
	if (r < kStickDeadZone) {
		s[0] = s[1] = 0;
		return;
	}
	const float k = (r > 1 ? 1 : (r - kStickDeadZone) / (1 - kStickDeadZone)) / r;
	s[0] *= k;
	s[1] *= k;
}

//! Report 0x01 (b[0] == 0x01, n == 45 with the id). False for other reports.
inline bool ParseInput(uint32_t kind, const uint8_t *b, int n, Input *in)
{
	if (n != 45 || b[0] != 0x01)
		return false;
	const uint8_t *p = b + 1;
	const uint8_t btn = p[0];
	in->buttons = btn & (Q1WMR_BTN_STICK | Q1WMR_BTN_HOME | Q1WMR_BTN_MENU | Q1WMR_BTN_SQUEEZE);
	const int sx = p[1] | (p[2] & 0x0f) << 8, sy = p[2] >> 4 | p[3] << 4;
	in->stick[0] = Stick(sx);
	in->stick[1] = Stick(sy);
	DeadZone(in->stick);
	in->trigger = p[4] / 255.0f;
	if (kind == Q1WMR_KIND_G2) {
		in->squeeze = p[5] / 255.0f;
		if (p[6] & 0x02)
			in->buttons |= Q1WMR_BTN_PRIMARY;
		if (p[6] & 0x01)
			in->buttons |= Q1WMR_BTN_SECONDARY;
		in->pad[0] = in->pad[1] = 0;
	} else {
		in->buttons |= btn & (Q1WMR_BTN_PAD_CLICK | Q1WMR_BTN_PAD_TOUCH);
		in->squeeze = (btn & Q1WMR_BTN_SQUEEZE) ? 1.0f : 0.0f;
		// 0..0x64 each, 0xff when not touched; y grows upwards on the pad (2026-12-18: a finger held at the
		// top edge read 0x64 on the reference controller)
		in->pad[0] = p[5] == 0xff ? 0.0f : (p[5] - 0x32) / 50.0f;
		in->pad[1] = p[6] == 0xff ? 0.0f : (p[6] - 0x32) / 50.0f;
	}
	in->battery = p[7];
	for (int i = 0; i < 3; i++)
		in->acc[i] = Read24(p + 8 + 3 * i);
	in->temperature = (int16_t)(p[17] | p[18] << 8);
	for (int i = 0; i < 3; i++)
		in->gyro[i] = Read24(p + 19 + 3 * i);
	in->ticks = p[28] | p[29] << 8 | p[30] << 16 | (uint32_t)p[31] << 24;
	return true;
}

//! The controller rests: its firmware switched its motion sensors off, and its reports carry six zeros (read on a reference
//! controller, 2026-12-23). Taken for samples, "no gravity" is a free fall: SteamVR's controller fell 48 cm in the 0.27 s before
//! it was held, and Meta's tracker, given the same, flew away with its Touch controller. Sensors that work are never all at 0.
inline bool SensorsOff(const Input &in)
{
	return !in.acc[0] && !in.acc[1] && !in.acc[2] && !in.gyro[0] && !in.gyro[1] && !in.gyro[2];
}

// --- IMU calibration (the configuration's InertialSensors) -------------------------------------------------------

struct SensorCal
{
	double mix[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}; //!< MixingMatrixTemperatureModel's constant terms, row-major
	double bias[3] = {0, 0, 0};                  //!< BiasTemperatureModel's constant terms
	double rot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}; //!< Rt.Rotation, row-major
	double t[3] = {0, 0, 0};                     //!< Rt.Translation, m: see SensorPosition
};

// Where the sensor is in the LEDs' frame (WMR axes), m. Rt maps the LEDs' frame to the sensor's, x_s = R x + t (the
// samples are turned back with R^T, as in Calibrate and Monado's wmr_config_precompute_transforms), so the sensor sits
// at -R^T t: in the handle, ~11 cm behind the ring (-z, Monado's controller bounding box).
inline void SensorPosition(const SensorCal &c, double out[3])
{
	for (int i = 0; i < 3; i++)
		out[i] = -(c.rot[i] * c.t[0] + c.rot[3 + i] * c.t[1] + c.rot[6 + i] * c.t[2]);
}

struct ImuCal
{
	SensorCal acc, gyro;
};

//! Raw sample to a calibrated vector in OpenXR axes (x right, y up, z back) of the controller:
//!   v = F * transpose(R) * (M * raw * scale + bias)
//! F = WMR (x right, y down, z forward) to OpenXR, R the sensor's Rt rotation (row-major in the JSON). As Monado's
//! wmr_config_precompute_transforms with no eye pose (P_oxr_sensor = P_oxr_wmr * inverse(pose_from_rt)). Measured
//! 2026-12-18, reference controller held still pointing forward, up and down: with transpose(R), gravity came out as
//! (0.08, 0.96, 0.26), (0.25, 0.38, -0.89) and (0.07, 0.22, 0.98), i.e. the controller's -z is where it points and
//! its +y is up when held level; with R itself the frame was ~90 degrees off about x.
//! Accelerometer: 1 g = 490000 raw (m/s^2 out); gyroscope: 1e-5 rad/s per unit.
inline void Calibrate(const SensorCal &c, const int32_t raw[3], double scale, double out[3])
{
	double v[3], w[3];
	for (int i = 0; i < 3; i++)
		v[i] = c.mix[3 * i] * raw[0] * scale + c.mix[3 * i + 1] * raw[1] * scale + c.mix[3 * i + 2] * raw[2] * scale +
		       c.bias[i];
	for (int i = 0; i < 3; i++)
		w[i] = c.rot[i] * v[0] + c.rot[3 + i] * v[1] + c.rot[6 + i] * v[2];
	out[0] = w[0];
	out[1] = -w[1];
	out[2] = -w[2];
}

constexpr double kAccScale = 1.0 / 49000.0; //!< raw to m/s^2
constexpr double kGyroScale = 1e-5;         //!< raw to rad/s

// --- orientation from the IMU (Mahony's filter) ------------------------------------------------------------------

struct Fusion
{
	double q[4] = {1, 0, 0, 0}; //!< w, x, y, z: controller to world (y up)
	double bias[3] = {0, 0, 0}; //!< gyroscope bias estimate, rad/s (tilt axes only: yaw is unobserved)
	bool started = false;

	//! The gravity-aligned start: the orientation whose up matches the accelerometer, no yaw.
	void Start(const double acc[3])
	{
		const double n = sqrt(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
		if (n < 1e-6)
			return;
		// rotate the controller's measured up (acc/n) onto the world's up (0, 1, 0)
		const double ux = acc[0] / n, uy = acc[1] / n, uz = acc[2] / n;
		// q = (1 + u.up, u x up) normalised, u x up = (-uz, 0, ux) with up = y
		double w = 1 + uy, x = -uz, y = 0, z = ux;
		double l = sqrt(w * w + x * x + y * y + z * z);
		if (l < 1e-9) { // upside down: half a turn about x
			w = 0, x = 1, y = 0, z = 0, l = 1;
		}
		q[0] = w / l, q[1] = x / l, q[2] = y / l, q[3] = z / l;
		started = true;
	}

	//! One sample: gyro (rad/s) and acc (m/s^2) in controller axes, dt seconds.
	void Update(const double gyro[3], const double acc[3], double dt)
	{
		if (!started) {
			Start(acc);
			return;
		}
		double g[3] = {gyro[0] - bias[0], gyro[1] - bias[1], gyro[2] - bias[2]};
		const double n = sqrt(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
		// correct the tilt only while the accelerometer reads about 1 g (not while the hand accelerates)
		if (n > 0.85 * 9.81 && n < 1.15 * 9.81) {
			// the world's up seen from the controller: q^-1 * (0, 1, 0)
			const double w = q[0], x = q[1], y = q[2], z = q[3];
			const double vx = 2 * (x * y + w * z), vy = 1 - 2 * (x * x + z * z), vz = 2 * (y * z - w * x);
			const double ax = acc[0] / n, ay = acc[1] / n, az = acc[2] / n;
			const double e[3] = {ay * vz - az * vy, az * vx - ax * vz, ax * vy - ay * vx};
			for (int i = 0; i < 3; i++) {
				g[i] += kP * e[i];
				bias[i] -= kI * e[i] * dt;
			}
		}
		// q = q * exp(g dt / 2)
		const double hx = g[0] * dt / 2, hy = g[1] * dt / 2, hz = g[2] * dt / 2;
		const double w = q[0], x = q[1], y = q[2], z = q[3];
		double r[4] = {w - x * hx - y * hy - z * hz, x + w * hx + y * hz - z * hy, y + w * hy + z * hx - x * hz,
		               z + w * hz + x * hy - y * hx};
		const double l = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2] + r[3] * r[3]);
		for (int i = 0; i < 4; i++)
			q[i] = r[i] / l;
	}

	//! a controller-frame vector in the world frame
	void ToWorld(const double v[3], double out[3]) const
	{
		const double w = q[0], x = q[1], y = q[2], z = q[3];
		const double tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
		out[0] = v[0] + w * tx + (y * tz - z * ty);
		out[1] = v[1] + w * ty + (z * tx - x * tz);
		out[2] = v[2] + w * tz + (x * ty - y * tx);
	}

	static constexpr double kP = 1.0;   //!< tilt correction gain, rad/s per unit of error
	static constexpr double kI = 0.02;  //!< bias learning gain
};

} // namespace q1wmr
