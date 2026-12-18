// q1wmr_ledsync.h: a WMR controller's LEDs flashing on the Quest's CONTROLLER exposures (docs/wmr-controllers.md,
// "Optical tracking"). The controller flashes its LEDs at a time the host gives it in its own clock, in a LED control
// packet (report 0x03; format from Monado, thaytan's dev-constellation-controller-tracking branch, BSL-1.0); q1wmrd
// sends one for each CONTROLLER frame set camtap writes, for the next exposure.
#pragma once

#include <stdint.h>

#include <algorithm>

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
//! time and its report's arrival, the reports that came through Bluetooth the fastest. Over 20 s, not 1 s: measured
//! 2026-12-18 (both controllers, 60 s of reports), the smallest delay of each second wandered 0 to 7 ms above the
//! link's, and the flash time made from it moved by as much, once a second: the LEDs went in and out of the 40 us
//! exposure, camera by camera (the blobs of a still controller stepped between 0, 17, 34 and 68), and the tracking was
//! lost. Over 20 s the error was 0.3 ms at most. The two clocks drifted 0 to 6 us a second: the drift is followed
//! from the history (a minute of 1 s buckets) so that a 20 s old minimum still counts (until 30 s are known, an old
//! minimum lags by the drift over its age: 0.1 ms at the 6 us/s measured). A link that became slower for good (the last
//! 5 s all over 3 ms above the 15 s before) starts again from the newest second: for some seconds the error is then
//! the jitter's, as before, until the window fills again.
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
		lastArrival = arrivalNs;
		const int64_t d = arrivalNs - (int64_t)(ext * 100);
		if (!nb || arrivalNs - B(nb - 1).start >= kBucketNs) {
			if (nb >= kRecent + 1)
				SlowerForGood(arrivalNs);
			B(nb) = Bucket{arrivalNs, arrivalNs, d};
			nb++;
			if (nb - first > kBuckets)
				first = nb - kBuckets;
		} else if (d < B(nb - 1).min) {
			B(nb - 1).at = arrivalNs, B(nb - 1).min = d;
		}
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
	//! the drift of the controller's clock against CLOCK_MONOTONIC (ns of delay per s), 0 until 30 s are known
	double Drift() const { return Slope() * 1e9; }

private:
	struct Bucket
	{
		int64_t start, at, min; //!< the bucket's first arrival, its fastest report's arrival and delay
	};
	static const int kBuckets = 64;           //!< a minute of history (the drift)
	static const int kRecent = 5;             //!< a slower link: the last 5 s
	static const int64_t kBucketNs = 1000000000, kWindowNs = 20000000000ll, kSlowerNs = 3000000;
	Bucket &B(int i) { return buckets[i % kBuckets]; }
	const Bucket &B(int i) const { return buckets[i % kBuckets]; }
	//! the delay grows (or shrinks) by this per ns: the oldest third of the history's minimum against the newest
	//! third's, once they are 30 s apart; within 200 ppm (a crystal's is tens)
	double Slope() const
	{
		const int n = nb - first;
		if (n < 30)
			return kept;
		const Bucket *o = nullptr, *w = nullptr;
		for (int i = first; i < first + n / 3; i++)
			if (!o || B(i).min < o->min)
				o = &B(i);
		for (int i = nb - n / 3; i < nb; i++)
			if (!w || B(i).min < w->min)
				w = &B(i);
		if (w->at - o->at < 20000000000ll)
			return 0;
		const double k = (double)(w->min - o->min) / (double)(w->at - o->at);
		return k < -2e-4 ? -2e-4 : k > 2e-4 ? 2e-4 : k;
	}
	bool Offset(int64_t nowNs, int64_t &off) const
	{
		if (!nb || nowNs - lastArrival >= 1000000000)
			return false;
		const double k = Slope();
		bool any = false;
		for (int i = nb - 1; i >= first && nowNs - B(i).start < kWindowNs; i--) {
			const int64_t o = B(i).min + (int64_t)(k * (double)(nowNs - B(i).at));
			if (!any || o < off)
				off = o, any = true;
		}
		return any;
	}
	//! raw minima, not drift-corrected: a step in the newest buckets moves the drift estimate too (it would hide the step)
	void SlowerForGood(int64_t nowNs)
	{
		int64_t before = INT64_MAX, recent = INT64_MAX;
		for (int i = nb - 1; i >= first && nowNs - B(i).start < kWindowNs; i--)
			(i >= nb - kRecent ? recent : before) = std::min(i >= nb - kRecent ? recent : before, B(i).min);
		// start again from the newest second (the older of the last 5 may be from before the step, their minima high only
		// by the jitter); the drift is kept until 30 s are known again
		if (before != INT64_MAX && recent - before > kSlowerNs)
			kept = Slope(), first = nb - 1;
	}
	Bucket buckets[kBuckets] = {};
	int nb = 0, first = 0;
	double kept = 0; //!< the drift before a restart
	int64_t lastArrival = 0;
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
