// q1sense_motion.h: a PS VR2 Sense controller's reports as q1wmrd's slots want them (src/q1wmr/q1wmr_shm.h): its motion in the
// controller's axes, its clock, its flashes on the CONTROLLER exposures and its vibration. Pure logic: test_q1sense.cpp.
#pragma once

#include <algorithm>
#include <cmath>

#include "../q1wmr/q1wmr_proto.h"
#include "../q1wmr/q1wmr_shm.h"
#include "q1sense_proto.h"

namespace q1sense {

//! The IMU's axes to the controller's (x right, y up, z back): it is tilted in the handle. Measured on a pair held level, then
//! pointed straight up (2026-12-26): 45 degrees about x, the same on both, x along the controller's.
inline void ToBody(const double v[3], double out[3])
{
	const double s = 0.70710678118654752;
	out[0] = v[0], out[1] = s * (v[1] + v[2]), out[2] = s * (v[2] - v[1]);
}

inline uint32_t SlotButtons(const Input &in)
{
	static const uint32_t press[][2] = {{kPs, Q1WMR_BTN_HOME}, {kMenu, Q1WMR_BTN_MENU}, {kLowFace, Q1WMR_BTN_PRIMARY},
	                                    {kHighFace, Q1WMR_BTN_SECONDARY}, {kSqueeze, Q1WMR_BTN_SQUEEZE}, {kStick, Q1WMR_BTN_STICK}};
	static const uint32_t touch[][2] = {{kTouchLowFace, Q1WMR_BTN_PRIMARY_TOUCH}, {kTouchHighFace, Q1WMR_BTN_SECONDARY_TOUCH},
	                                    {kTouchSqueeze, Q1WMR_BTN_SQUEEZE_TOUCH}, {kTouchTrigger, Q1WMR_BTN_TRIGGER_TOUCH},
	                                    {kTouchStick, Q1WMR_BTN_STICK_TOUCH}};
	uint32_t b = 0;
	for (const auto &p : press)
		b |= in.buttons & p[0] ? p[1] : 0;
	for (const auto &t : touch)
		b |= in.touches & t[0] ? t[1] : 0;
	return b;
}

//! The stick rests a few hundredths off its centre
inline void Stick(const float in[2], float out[2])
{
	const float dead = 0.1f, r = std::sqrt(in[0] * in[0] + in[1] * in[1]);
	const float k = r <= dead ? 0 : std::min(1.0f, (r - dead) / (1 - dead)) / r;
	out[0] = in[0] * k, out[1] = in[1] * k;
}

struct Motion
{
	Calibration cal;
	q1wmr::Fusion fusion;
	double acc[3] = {}, gyro[3] = {}; //!< controller axes: m/s^2, rad/s (the bias learnt taken out)

	//! false: the sample of the report before, again
	bool Update(const Input &in)
	{
		const uint32_t step = in.imu_ticks - last;
		if (any && !step)
			return false;
		double a[3], g[3], w[3];
		for (int i = 0; i < 3; i++) {
			a[i] = ((double)in.accel[i] - cal.accel_bias[i]) * cal.accel_scale[i];
			g[i] = ((double)in.gyro[i] - cal.gyro_bias[i]) * cal.gyro_scale[i];
		}
		ToBody(a, acc), ToBody(g, w);
		fusion.Update(w, acc, any ? std::min(step / 3e6, 0.1) : 0);
		for (int i = 0; i < 3; i++)
			gyro[i] = w[i] - fusion.bias[i];
		any = true, last = in.imu_ticks;
		return true;
	}

private:
	bool any = false;
	uint32_t last = 0;
};

//! The controller's clock against the host's: the least delay a report ever had, loosened by more than the two clocks drift
//! apart. That least delay is a few ms itself: a recording's poses agree best with the motion taken 4 to 8 ms earlier than
//! without it, and with 5.5 ms taken out the cameras had the flashes 3 ms the other way (2026-12-26).
class Clock
{
public:
	void Report(uint32_t ticks, int64_t arrivalNs)
	{
		ext = any ? ext + (uint32_t)(ticks - last) : ticks;
		const int64_t kept = best + (arrivalNs - at) / 100000; // 10 us a second
		int64_t off = arrivalNs - TicksToNs(ext);
		if (!any || off < kept - 1000000000) // the first one, or it started its clock again
			ext = ticks, off = best = arrivalNs - TicksToNs(ext);
		else
			best = std::min(kept, off);
		any = true, last = ticks, at = arrivalNs;
	}
	bool Known() const { return any; }
	//! a time of the controller's, near its last report, on the host's clock
	int64_t ToHost(uint32_t ticks) const { return TicksToNs(ext + (int64_t)(int32_t)(ticks - last)) + best - kLeastNs; }
	uint32_t ToTicks(int64_t hostNs) const { return (uint32_t)NsToTicks(hostNs - best + kLeastNs); }

	static constexpr int64_t kLeastNs = 2500000;

private:
	bool any = false;
	uint32_t last = 0;
	uint64_t ext = 0;
	int64_t best = 0, at = 0;
};

//! What the IMU reports happened this long before the time it gives. Not the clock's doing: the flashes, put by the same clock, are
//! where they should be. From the cameras (2026-12-26, a pair shaken and turned): 3 to 5 ms.
constexpr int64_t kSampleAgeNs = 4000000;

constexpr uint8_t kFlashUnits = 42; //!< 2.1 ms, the longest: the exposure, and what the clock can be off
//! The flash's phase as the driver counts it (wmr_leds.h, Phase): it goes 12 ms either side of the first one it is told and
//! stays below 0, so this is the one in the middle of the exposure.
constexpr int kHomeUs = -15000;

//! The LEDs' settings for a flash on that exposure and every one after it
inline Leds FlashOn(const Clock &clock, int64_t exposureNs, int offsetUs, int64_t periodNs, uint8_t sequence)
{
	Leds l;
	l.phase = kLedPrescan, l.sequence = sequence, l.period = kFlashUnits;
	l.position = clock.ToTicks(exposureNs + (int64_t)(offsetUs - kHomeUs - kFlashUnits * 25) * 1000);
	l.cycle = (uint32_t)(periodNs * 3);
	return l;
}

//! The motor: on for the time asked, then off
class Vibration
{
public:
	explicit Vibration(uint32_t asked) : seq(asked) {}
	//! the strength to send now, 0..255, or -1 for nothing to send
	int Step(uint32_t asked, float amplitude, float seconds, int64_t nowNs)
	{
		if (asked != seq) {
			seq = asked;
			const int level = seconds > 0 ? (int)std::lround(std::max(0.0f, std::min(1.0f, amplitude)) * 255) : 0;
			end = level ? nowNs + (int64_t)(std::min(seconds, 5.0f) * 1e9) : 0;
			return level;
		}
		if (!end || nowNs < end)
			return -1;
		end = 0;
		return 0;
	}
	bool On() const { return end != 0; }

private:
	uint32_t seq;
	int64_t end = 0;
};

} // namespace q1sense
