// q1wmr_ledsync.h: a WMR controller's LEDs flashing on the Quest's CONTROLLER exposures (docs/wmr-controllers.md,
// "Optical tracking"). The controller flashes its LEDs at a time the host gives it in its own clock, in a LED control
// packet (report 0x03; format from Monado, thaytan's dev-constellation-controller-tracking branch, BSL-1.0); q1wmrd
// sends one for each CONTROLLER frame set camtap writes, for the next exposure.
#pragma once

#include <stdint.h>

#include <algorithm>

namespace q1wmr {

//! Report 0x03, LED control. The fields are the arguments Microsoft's driver checks before it packs them
//! (CrystalKeySetLedPulseTrain in MotionControllerHid.dll 10.0.19041.2054) and what the controller's firmware does with
//! them (its ramp_controller.c and led_driver.c, in the same file), read 2026-12-19:
//!   [0] 0x03, [1] a counter shared with the time syncs (TimeSync), [2] bits 0-1 the train's id 1, 2, 3, 1... (never 0;
//!   an id already set is refused), bits 2-7 the brightness' low 6 bits, [3] bits 0-2 its high 3 bits (1..399, the duty
//!   of a 48 kHz PWM), bits 3-7 and [4..10] the train's start in the controller's microseconds (55 bits), [10] bits 2-7
//!   and [11] bits 0-4 the flashes' width, 1000 us + 2 us a unit (1000..5000), [11] bits 5-6 the train's type (1 and 2:
//!   three flashes, one in the middle of each 11.1 ms camera frame from the start on; Windows sends 1).
//! Until then brightness was taken for the flash's length and the width for an unknown value (2000 us, by chance).
inline void LedControlPacket(uint8_t b[12], uint8_t cmdCounter, uint8_t syncCounter, int pulse, uint64_t deviceUs,
                             int widthUs = 2000, uint8_t train = 1)
{
	pulse = pulse < 1 ? 1 : pulse > 399 ? 399 : pulse;
	const int u2 = ((widthUs < 1000 ? 1000 : widthUs > 5000 ? 5000 : widthUs) - 1000) / 2;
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

//! The controller's clock (100 ns ticks) against CLOCK_MONOTONIC, from both directions of the link, as Microsoft's
//! driver does (crystalkeytimesync.cpp, hid_manager.c in the firmware; worked out on the reports, 2026-12-19): each
//! report carries the counter of the last packet that reached the controller ([40]) and the middle between that packet's
//! arrival and the report's own time ([41..44]; valid while [39]'s top bits are 01; its bits 4-5 are the id of the LED
//! train that is set). With t1 the host's time when it sent the packet, t2 its arrival and t3 the report in the
//! controller's time, t4 the report's arrival at the host:
//!   t1 - t2 <= offset <= t4 - t3, whatever the two delays were.
//! t3 is the sample's time plus a constant (~6 ms: the report leaves later), which moves the two bounds apart by as much
//! and leaves their middle, the offset.
//! Both bounds are taken from one exchange (a packet and the report that names it), as NTP does, and the exchange with the
//! shortest round trip is kept, moved along with the two clocks' drift and worth less as it ages. Polled every 5 ms, as it
//! is while it is tracked, a controller keeps a queue each way: the bounds 15.6 ms apart, 2 to 4 when it is polled slowly.
//! The queues are not the same each way, so the middle is 3.7 ms off between the two (the LEDs' light moved by that in the
//! phase sweep of 2026-12-20, and stayed within 1 ms over ten rounds polled fast). Only the exchanges polled fast count
//! (Report, steady): always the same error, which the flash's phase holds (q1wmrd, kLedPhaseNs). Until 2026-12-20 the best upper and the best lower bound of the last 20 s were taken each on its own: for
//! 20 s after a connection one came from before the queue and the other from after, and their middle was 3.3 ms early.
class TimeSync
{
public:
	//! a packet with this counter (reports 0x03 and 0x05) is being sent
	void Sent(uint8_t counter, int64_t nowNs) { sent[counter] = nowNs; }
	//! An input report (45 bytes) arrived. steady: the link has been polled fast for a while; the others only move the
	//! controller's time on, and give a rough offset until the first steady one.
	void Report(const uint8_t *b, int64_t arrivalNs, bool steady = true)
	{
		const uint32_t ticks = U32(b + 29), mid = U32(b + 41);
		ext = have ? ext + (uint32_t)(ticks - lastTicks) : ticks;
		if (have && arrivalNs - lastArrival > 200000000)
			stalledAt = arrivalNs;
		// its samples further apart than 5 ms: at rest, or going to be (known a second later only)
		if (have && (uint32_t)(ticks - lastTicks) > 300000)
			slowAt = arrivalNs;
		steady = steady && (!slowAt || arrivalNs - slowAt > 1000000000);
		have = true;
		lastTicks = ticks;
		lastArrival = arrivalNs;
		const int64_t t3 = (int64_t)(ext * 100), u = arrivalNs - t3;
		if (steady)
			upper.Add(arrivalNs, u, false);
		if (!best.both && (!any || u < best.off)) // until a first exchange: the report's own delay is not known
			best = Exchange{arrivalNs, u, INT64_MAX / 4, false}, any = true;
		const int64_t t1 = sent[b[40]];
		const int32_t back = (int32_t)(ticks - mid); // half the time the packet waited for the report, less the constant
		// Not after the link stalled: the reports that waited name packets whose counter another one has taken since (it
		// comes round in about a second), and such an exchange looks short.
		if (!steady || b[39] >> 6 != 1 || !t1 || arrivalNs - t1 >= 300000000 || back <= -200000 || back >= 2000000 ||
		    (stalledAt && arrivalNs - stalledAt <= 1500000000))
			return;
		const int64_t l = t1 - (t3 - 2 * (int64_t)back * 100), half = (u - l) / 2;
		if (half < 0)
			return;
		lower.Add(arrivalNs, l, true);
		const Exchange x{arrivalNs, l + half, half, true};
		// beside the one kept by more than both can be off, and so for half a second: the controller restarted its clock
		const int64_t kept = Now(best, arrivalNs);
		strange = best.both && llabs(x.off - kept) > x.half + Error(best, arrivalNs) + 1000000 ? strange + 1 : 0;
		if (!best.both || strange > 100 || x.half <= Error(best, arrivalNs))
			best = x, strange = 0;
	}
	//! offset = monotonic - controller's time, known to `error` at worst; false without a report in the last second
	bool Offset(int64_t nowNs, int64_t &off, int64_t *error = nullptr) const
	{
		if (!have || nowNs - lastArrival >= 1000000000)
			return false;
		off = Now(best, nowNs);
		if (error)
			*error = best.both ? Error(best, nowNs) : INT64_MAX;
		return true;
	}
	bool ToDeviceUs(int64_t monoNs, int64_t nowNs, uint64_t &us) const
	{
		int64_t off;
		if (!Offset(nowNs, off) || monoNs < off)
			return false;
		us = (uint64_t)((monoNs - off) / 1000);
		return true;
	}
	//! the last report's sample time in CLOCK_MONOTONIC
	bool LastSampleNs(int64_t nowNs, int64_t &monoNs) const
	{
		int64_t off;
		if (!Offset(nowNs, off))
			return false;
		monoNs = (int64_t)(ext * 100) + off;
		return true;
	}
	//! the two clocks' drift, parts per million (us a second)
	double Drift() const
	{
		const double over = lower.over + upper.over;
		return over < 60 ? 0 : std::max(-30.0, std::min(30.0, (lower.moved + upper.moved) / over * 1e-3));
	}

private:
	static uint32_t U32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
	struct Exchange
	{
		int64_t at = 0, off = 0, half = 0; //!< half: half the round trip, what off can be wrong by
		bool both = false;                 //!< false: a report alone
	};
	//! How far the best bound of each 10 s moved from one to the next, the steps left out (the delays change by
	//! milliseconds as the polling does; the clocks cannot): their drift.
	struct Bound
	{
		static constexpr int64_t kBinNs = 10000000000;
		int64_t at = 0, v = 0, last = 0;
		bool haveLast = false;
		double moved = 0, over = 0; //!< ns moved over s
		void Add(int64_t nowNs, int64_t x, bool largest)
		{
			if (at && nowNs - at < kBinNs) {
				if (largest ? x > v : x < v)
					v = x;
				return;
			}
			if (at && haveLast && nowNs - at < 2 * kBinNs && v - last < 400000 && v - last > -400000)
				moved += (double)(v - last), over += kBinNs * 1e-9;
			last = v, haveLast = at != 0;
			at = nowNs, v = x;
		}
	};
	int64_t Now(const Exchange &e, int64_t nowNs) const { return e.off + (int64_t)((double)(nowNs - e.at) * 1e-6 * Drift()); }
	int64_t Error(const Exchange &e, int64_t nowNs) const
	{
		const double s = (lower.over + upper.over) / 2, unsure = s < 30 ? 15 : std::max(1.0, 250 / s); // us a second
		return e.half + (int64_t)((double)(nowNs - e.at) * 1e-6 * unsure);
	}
	Exchange best;
	Bound lower, upper;
	bool any = false;
	int strange = 0;
	int64_t sent[256] = {};
	int64_t lastArrival = 0, stalledAt = 0, slowAt = 0;
	uint64_t ext = 0;
	uint32_t lastTicks = 0;
	bool have = false;
};

//! SAFETY: the LEDs are visible light, and light that pulses 3 times a second and more can set off a photosensitive
//! epileptic seizure. On 2026-12-20 the driver went through every brightness while a controller was lost, 2 to 3 times a
//! second: it pulsed strongly (seen by the user, stopped at once). So whatever is asked, what is sent goes through here: up
//! slowly, and never up again in the second after it went down, so one pulse a second at most. Do not send a LED control
//! packet's brightness any other way.
class LedLevel
{
public:
	//! the brightness to send for this exposure (one call each); asked 1..399
	int Next(int asked, int64_t nowNs)
	{
		if (asked < level) {
			level = asked, down = nowNs;
		} else if (asked > level && nowNs - down >= 1000000000) {
			level = std::min(asked, level + std::max(1, level * 8 / 100));
		}
		return level;
	}
	//! the LEDs went dark (none asked for, the controller at rest): they come back as after any fall
	void Dark(int64_t nowNs)
	{
		if (!dark)
			level = kFirst, down = nowNs;
		dark = true;
	}
	void Lit() { dark = false; }

private:
	static const int kFirst = 20;
	int level = kFirst;
	int64_t down = -1000000000;
	bool dark = false;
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
	//! The exposure a LED packet is for: the first whose flash (the exposure plus offsetNs) comes at least leadNs after
	//! now, so that the packet crosses Bluetooth before its flash time. Taken as the first exposure at least 10 ms ahead
	//! until 2026-12-18: with the flash 13.6 ms before the exposure, it asked for flashes up to 3.6 ms in the past, and
	//! the frames were not lit by the packet thought (the dither's side read off the frame set slipped, the phase loop
	//! ran to its limit).
	int64_t Target(int64_t nowNs, int64_t offsetNs, int64_t leadNs) const { return Next(nowNs + leadNs - offsetNs); }

private:
	int64_t last = 0, period = 33333333;
};

//! A controller left still rests by itself: its firmware sends a sample every 50 ms, turns the LEDs off and ignores the
//! flash trains until it is moved (2026-12-19). Awake its samples are 5 ms apart, 25 ms at most when the chip polls it
//! seldom. At rest after 20 slow ones in a row (1 s), awake at the first fast one.
class RestDetector
{
public:
	//! the time between the last two samples, the controller's clock
	bool Update(double stepS)
	{
		if (stepS < 0.040)
			slow = 0;
		else if (stepS < 0.5 && slow < 20)
			slow++;
		return slow >= 20;
	}

private:
	int slow = 0;
};

} // namespace q1wmr
