// q1wmr_ledsync.h: a WMR controller's LEDs flashing on the Quest's CONTROLLER exposures (docs/wmr-controllers.md,
// "Optical tracking"). The controller flashes its LEDs at a time the host gives it in its own clock, in a LED control
// packet (report 0x03; format from Monado, thaytan's dev-constellation-controller-tracking branch, BSL-1.0); q1wmrd
// sends one for each CONTROLLER frame set camtap writes, for the next exposure.
#pragma once

#include <stdint.h>

namespace q1wmr {

//! Report 0x03, LED control:
//!   [0] 0x03, [1] a counter shared with the keepalives, [2] bits 0-1 a counter 1, 2, 3, 1... (never 0), bits 2-7 the
//!   pulse length's low 6 bits, [3] bits 0-2 its high 3 bits (1..399), bits 3-7 and [4..10] the flash time in the
//!   controller's microseconds (55 bits), [10] bits 2-7 and [11] bits 0-4 an unknown 11-bit value (Windows: 0..1023),
//!   [11] bits 5-6 the "LED train type" (Windows always sends 1).
inline void LedControlPacket(uint8_t b[12], uint8_t cmdCounter, uint8_t syncCounter, int pulse, uint64_t deviceUs,
                             int u2 = 500, uint8_t train = 1)
{
	pulse = pulse < 1 ? 1 : pulse > 399 ? 399 : pulse;
	u2 = u2 < 0 ? 0 : u2 > 1023 ? 1023 : u2;
	b[0] = 0x03;
	b[1] = cmdCounter;
	b[2] = (uint8_t)((syncCounter & 0x3) | ((pulse & 0x3f) << 2));
	b[3] = (uint8_t)(((pulse >> 6) & 0x7) | ((deviceUs & 0x1f) << 3));
	b[4] = (uint8_t)(deviceUs >> 5);
	b[5] = (uint8_t)(deviceUs >> 13);
	b[6] = (uint8_t)(deviceUs >> 21);
	b[7] = (uint8_t)(deviceUs >> 29);
	b[8] = (uint8_t)(deviceUs >> 37);
	b[9] = (uint8_t)(deviceUs >> 45);
	b[10] = (uint8_t)(((deviceUs >> 53) & 0x3) | (u2 << 2));
	b[11] = (uint8_t)(((u2 >> 6) & 0x1f) | ((train & 0x3) << 5));
}

//! The controller's clock (its reports' 100 ns ticks) against CLOCK_MONOTONIC: the smallest delay between a sample's
//! time and its report's arrival over the last second, the reports that came through Bluetooth the fastest.
class DeviceClock
{
public:
	void Push(int64_t arrivalNs, uint32_t ticks)
	{
		if (!have)
			ext = ticks, have = true;
		else
			ext += (uint32_t)(ticks - lastTicks);
		lastTicks = ticks;
		const int i = n++ % kN;
		at[i] = arrivalNs;
		delay[i] = arrivalNs - (int64_t)(ext * 100);
	}
	//! false until a sample of the last second is known
	bool ToDeviceUs(int64_t monoNs, int64_t nowNs, uint64_t &us) const
	{
		int64_t off;
		if (!Offset(nowNs, off) || monoNs < off)
			return false;
		us = (uint64_t)((monoNs - off) / 1000);
		return true;
	}
	//! the last pushed sample's time in CLOCK_MONOTONIC: its ticks plus the link's smallest delay (the arrival is a few
	//! ms later and jitters with the Bluetooth link's schedule)
	bool LastSampleNs(int64_t nowNs, int64_t &monoNs) const
	{
		int64_t off;
		if (!have || !Offset(nowNs, off))
			return false;
		monoNs = (int64_t)(ext * 100) + off;
		return true;
	}

private:
	bool Offset(int64_t nowNs, int64_t &off) const
	{
		bool any = false;
		for (int i = 0; i < kN && i < n; i++)
			if (nowNs - at[i] < 1000000000 && (!any || delay[i] < off))
				off = delay[i], any = true;
		return any;
	}
	static const int kN = 256; // > 1 s of reports (~115 a second)
	int64_t at[kN] = {}, delay[kN] = {};
	int n = 0;
	uint64_t ext = 0;
	uint32_t lastTicks = 0;
	bool have = false;
};

//! The CONTROLLER exposures: 30 a second, the period followed from the frame sets' capture times.
class Exposures
{
public:
	void Add(int64_t captureNs)
	{
		if (last && captureNs > last) {
			const int64_t d = captureNs - last, k = (d + period / 2) / period;
			if (k >= 1 && k <= 4)
				period += (d / k - period) / 8;
		}
		last = captureNs;
	}
	//! the first exposure at or after `after`
	int64_t Next(int64_t after) const
	{
		if (!last)
			return 0;
		if (after <= last)
			return last;
		const int64_t k = (after - last + period - 1) / period;
		return last + k * period;
	}
	int64_t Period() const { return period; }

private:
	int64_t last = 0, period = 33333333;
};

} // namespace q1wmr
