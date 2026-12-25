// q1sense_proto.h: PlayStation VR2 Sense controllers over Bluetooth: their reports (docs/controllers-psvr2.md).
// Pure functions, linked with nothing yet. Written from Monado's drivers/pssense (BSL-1.0, NOTICE.md) and never tried
// on a controller: none is at hand.
//
// Copyright 2023, Collabora, Ltd.
// Copyright 2023, Jarett Millard
// Copyright 2026, Beyley Cardellio
// SPDX-License-Identifier: BSL-1.0
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace q1sense {

constexpr uint16_t kVendor = 0x054c, kProductLeft = 0x0e45, kProductRight = 0x0e46;
constexpr size_t kInputLen = 78, kOutputLen = 78, kFeatureLen = 64, kPollingLen = 48;
constexpr size_t kHapticLen = 32; //!< signed 8-bit samples per output report, 3000 a second
constexpr size_t kCalibrationLen = 116;
constexpr uint8_t kInputReport = 0x31, kOutputReport = 0x31, kCalibrationFeature = 0x05, kPollingFeature = 0x08;
//! the byte the CRC of each kind of report starts with
constexpr uint8_t kSeedInput = 0xa1, kSeedOutput = 0xa2, kSeedFeature = 0xa3, kSeedSetFeature = 0x53;

//! The controller counts in thirds of a microsecond (32 bits: they wrap every 23.8 minutes)
inline int64_t TicksToNs(uint64_t ticks) { return (int64_t)(ticks * 1000 / 3); }
inline uint64_t NsToTicks(int64_t ns) { return (uint64_t)ns * 3 / 1000; }

inline uint16_t U16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
inline int16_t S16(const uint8_t *p) { return (int16_t)U16(p); }
inline uint32_t U32(const uint8_t *p) { return (uint32_t)U16(p) | (uint32_t)U16(p + 2) << 16; }
inline void Put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
inline void Put32(uint8_t *p, uint32_t v) { Put16(p, (uint16_t)v), Put16(p + 2, (uint16_t)(v >> 16)); }

//! CRC-32 (the usual one, reflected 0xedb88320); crc: 0, or what the bytes before gave
inline uint32_t Crc32(uint32_t crc, const uint8_t *p, size_t n)
{
	crc = ~crc;
	while (n--) {
		crc ^= *p++;
		for (int i = 0; i < 8; i++)
			crc = crc >> 1 ^ (0xedb88320u & (0u - (crc & 1)));
	}
	return ~crc;
}

//! the last 4 bytes of a report: the CRC of its seed and of the rest
inline uint32_t ReportCrc(uint8_t seed, const uint8_t *report, size_t len)
{
	return Crc32(Crc32(0, &seed, 1), report, len - 4);
}

enum Button : uint32_t
{
	kPs = 1 << 0,
	kMenu = 1 << 1,      //!< Create (left), Options (right)
	kLowFace = 1 << 2,   //!< Square (left), Cross (right)
	kHighFace = 1 << 3,  //!< Triangle (left), Circle (right)
	kSqueeze = 1 << 4,
	kTrigger = 1 << 5,
	kStick = 1 << 6,
};

enum Touch : uint32_t
{
	kTouchLowFace = 1 << 0,
	kTouchHighFace = 1 << 1,
	kTouchSqueeze = 1 << 2,
	kTouchTrigger = 1 << 3,
	kTouchStick = 1 << 4,
};

struct Input
{
	uint32_t buttons, touches;
	float stick[2];          //!< -1..1, x right, y up
	float trigger;           //!< 0..1
	float trigger_proximity; //!< 0..1
	float squeeze_proximity; //!< 0..1
	uint32_t seq;
	int16_t gyro[3], accel[3]; //!< raw: Calibration
	uint32_t imu_ticks;      //!< when the sample was taken, the controller's clock
	uint32_t device_ticks;   //!< the controller's clock at the report
	uint32_t host_us;        //!< the time written in the last output report it took (OutputReport)
	float battery;           //!< 0..1, or -1 when the controller reports a fault
	bool charging;
};

//! One Bluetooth input report. false: another report, the short one sent before the calibration is read, or a bad CRC.
//! right: which controller (the two share the bits' places, not their meaning)
inline bool ParseInput(const uint8_t *r, size_t len, bool right, Input &out)
{
	if (len != kInputLen || r[0] != kInputReport || U32(r + len - 4) != ReportCrc(kSeedInput, r, len))
		return false;
	const uint8_t *c = r + 2; // after the report id and a Bluetooth byte
	const uint8_t b0 = c[7], b1 = c[8], b2 = c[9];
	memset(&out, 0, sizeof(out));
	out.stick[0] = (c[0] - 128) / 128.0f;
	out.stick[1] = (c[1] - 128) / -128.0f;
	out.trigger = c[2] / 255.0f;
	out.trigger_proximity = c[3] / 255.0f;
	out.squeeze_proximity = c[4] / 255.0f;
	auto button = [&](bool on, Button bit) { out.buttons |= on ? bit : 0; };
	auto touch = [&](bool on, Touch bit) { out.touches |= on ? bit : 0; };
	button(b1 & 0x10, kPs);
	button(b1 & (right ? 0x02 : 0x01), kMenu);
	button(b0 & (right ? 0x02 : 0x01), kLowFace);
	button(b0 & (right ? 0x04 : 0x08), kHighFace);
	button(b0 & (right ? 0x20 : 0x10), kSqueeze);
	button(b0 & (right ? 0x80 : 0x40), kTrigger);
	button(b1 & (right ? 0x08 : 0x04), kStick);
	touch(b2 & 0x02, kTouchLowFace);
	touch(b2 & 0x01, kTouchHighFace);
	touch(b2 & 0x08, kTouchSqueeze);
	touch(b1 & 0x80, kTouchTrigger);
	touch(b2 & 0x04, kTouchStick);
	out.seq = U32(c + 11);
	for (int i = 0; i < 3; i++)
		out.gyro[i] = S16(c + 15 + 2 * i), out.accel[i] = S16(c + 21 + 2 * i);
	out.imu_ticks = U32(c + 27);
	const uint8_t state = c[41] >> 4, level = c[41] & 0x0f;
	out.charging = state == 1 || state == 2;
	out.battery = state == 2 ? 1.0f : state > 2 ? -1.0f : level >= 10 ? 1.0f : level * 0.1f + 0.05f;
	out.host_us = U32(c + 43);
	out.device_ticks = U32(c + 47);
	return true;
}

//! One half of the calibration (feature report 0x05, read twice; reading it also turns the full input reports on) put
//! at its place in data[kCalibrationLen]. Returns the half (1 or 2), 0 when the report is not one or its CRC is wrong.
inline int AddCalibrationPart(const uint8_t *r, size_t len, uint8_t *data)
{
	if (len != kFeatureLen || r[0] != kCalibrationFeature || U32(r + len - 4) != ReportCrc(kSeedFeature, r, len))
		return 0;
	const int half = r[1] == 0 ? 1 : r[1] == 0x81 ? 2 : 0;
	if (half)
		memcpy(data + (half - 1) * (kCalibrationLen / 2), r + 2, kCalibrationLen / 2);
	return half;
}

struct Calibration
{
	float gyro_bias[3], gyro_scale[3];   //!< rad/s = (raw - bias) * scale
	float accel_bias[3], accel_scale[3]; //!< m/s^2 = (raw - bias) * scale
};

inline bool ParseCalibration(const uint8_t *d, Calibration &out)
{
	// per axis: where the values at +1 g and -1 g, and at the reference turn rate either way, are
	static const int ap[3] = {0x00, 0x0e, 0x1c}, am[3] = {0x06, 0x14, 0x22};
	static const int gp[3] = {0x2a, 0x38, 0x46}, gm[3] = {0x30, 0x3e, 0x4c};
	float ref = (S16(d + 0x4e) + S16(d + 0x50)) * 0.5f * 0.017453292f; // degrees/s to rad/s
	if (!(ref > 0))
		ref = 3 * 3.14159265f;
	for (int i = 0; i < 3; i++) {
		const float bias = S16(d + 0x24 + 2 * i);
		const float up = S16(d + gp[i]) - bias, down = S16(d + gm[i]) - bias;
		const float span = ((up < 0 ? -up : up) + (down < 0 ? -down : down)) / 2;
		const float mid = (S16(d + ap[i]) + S16(d + am[i])) / 2.0f, g = S16(d + ap[i]) - mid;
		if (span == 0 || g == 0)
			return false;
		out.gyro_bias[i] = bias, out.gyro_scale[i] = ref / span;
		out.accel_bias[i] = mid, out.accel_scale[i] = 9.80665f / g;
	}
	return true;
}

//! Where the controller is in finding its flash (the LEDs' settings' first byte). PRESCAN takes an absolute time.
enum LedPhase : uint8_t
{
	kLedPrescan = 1,
	kLedStable = 4, //!< takes a shift from where its flashes are
	kLedOff = 5,
};

//! The LEDs: one flash every cycle, on the controller's own clock, until told otherwise
struct Leds
{
	uint8_t phase = kLedOff;
	uint8_t sequence = 0;  //!< the settings are read when this changes
	uint8_t period = 0;    //!< the flash's length, 50 us a unit (1..42)
	uint32_t position = 0; //!< PRESCAN: a flash's time in ticks; otherwise the shift in ticks
	uint32_t cycle = 0;    //!< from one flash to the next, in thirds of a nanosecond
};

struct Output
{
	uint8_t sequence = 0; //!< 0..15, one more each report
	uint8_t counter = 0;  //!< one more each report (the haptic stream needs it)
	uint32_t host_us = 0; //!< now: echoed in the input reports
	bool rumble = false;
	uint8_t amplitude = 0;
	uint8_t rumble_mode = 0x40; //!< 0x00 120 Hz, 0x20 60 Hz, 0x40 as a pad's rumble
	bool trigger_off = false;   //!< sets the trigger's resistance off
	Leds leds;
	const int8_t *haptics = nullptr; //!< kHapticLen samples, or silence
};

inline void OutputReport(uint8_t r[kOutputLen], const Output &o)
{
	memset(r, 0, kOutputLen);
	r[0] = kOutputReport, r[1] = (uint8_t)(o.sequence << 4), r[2] = 0x10;
	uint8_t *s = r + 3;
	if (o.rumble)
		s[0] |= (uint8_t)(0x03 | o.rumble_mode), s[2] = o.amplitude;
	if (o.trigger_off)
		s[0] |= 0x04, s[4] = 0x05;
	Put32(s + 15, o.host_us);
	s[19] = o.leds.phase, s[20] = o.leds.sequence, s[21] = o.leds.period;
	Put32(s + 22, o.leds.position);
	Put32(s + 26, o.leds.cycle);
	memset(s + 30, 0xff, 4); // no LED singled out
	r[41] = o.counter;
	if (o.haptics)
		memcpy(r + 42, o.haptics, kHapticLen);
	Put32(r + kOutputLen - 4, ReportCrc(kSeedOutput, r, kOutputLen));
}

//! The feature report that brings the input reports down to the rate meant for PCs (about 133 a second)
inline void PollingRateReport(uint8_t r[kPollingLen])
{
	memset(r, 0, kPollingLen);
	r[0] = kPollingFeature, r[1] = 0x0e;
	Put16(r + 2, 0x000c), Put16(r + 4, 0x0002);
	Put32(r + kPollingLen - 4, ReportCrc(kSeedSetFeature, r, kPollingLen));
}

} // namespace q1sense
