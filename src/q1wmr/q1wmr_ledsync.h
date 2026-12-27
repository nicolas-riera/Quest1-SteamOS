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
//! The tightest bounds ever seen are kept, moved along with the two clocks' drift (0 to 6 us a second measured,
//! 2026-12-18) and loosened by what that drift is not known to. Until 2026-12-20 they were those of the last 20 s. But
//! polled every 5 ms, as it is while it is tracked, a controller keeps a queue: its reports wait some 9 ms more, the
//! packets 3 (the bounds 15.6 ms apart, 3.8 when polled slowly, as for the first second or at rest). So 20 s after it
//! connected the offset jumped by 3.3 ms, the flashes fell beside the exposures and the cameras got 30 times less of
//! their light (160 DN at 1 m before, 4 to 5 after; worn recording): lost in sunlight, at most angles, in fast moves.
class TimeSync
{
public:
	//! a packet with this counter (reports 0x03 and 0x05) is being sent
	void Sent(uint8_t counter, int64_t nowNs) { sent[counter] = nowNs; }
	//! an input report (45 bytes) arrived
	void Report(const uint8_t *b, int64_t arrivalNs)
	{
		const uint32_t ticks = U32(b + 29), mid = U32(b + 41);
		// The controller's clock cannot gain on ours by more than a report waited. One that does has started again, as one that
		// was put down did (worn, 2026-12-27): read as going round it was up to 429 s on, half of that went into the samples' dates
		// until `crossed` (half a second), and the driver took no sample older than those: the controller stood still.
		if (have && (int64_t)(uint32_t)(ticks - lastTicks) * 100 > arrivalNs - lastArrival + 500000000)
			StartAgain();
		ext = have ? ext + (uint32_t)(ticks - lastTicks) : ticks;
		if (have && arrivalNs - lastArrival > 200000000)
			stalledAt = arrivalNs;
		have = true;
		lastTicks = ticks;
		lastArrival = arrivalNs;
		const int64_t t3 = (int64_t)(ext * 100);
		Add(hi, arrivalNs, arrivalNs - t3, -1);
		const int64_t t1 = sent[b[40]];
		const int32_t back = (int32_t)(ticks - mid); // half the time the packet waited for the report, less the constant
		// Not after the link stalled: the reports that waited name packets whose counter another one has taken since (it
		// comes round in about a second), and that bound would be kept.
		if (b[39] >> 6 == 1 && t1 && arrivalNs - t1 < 300000000 && back > -200000 && back < 2000000 &&
		    (!stalledAt || arrivalNs - stalledAt > 1500000000))
			Add(lo, arrivalNs, t1 - (t3 - 2 * (int64_t)back * 100), 1);
		// bounds turned inside out and staying so: the controller restarted its clock
		crossed = lo.any && At(lo, arrivalNs, 1) > At(hi, arrivalNs, -1) + 1000000 ? crossed + 1 : 0;
		if (crossed > 100)
			lo = Bound(), hi = Bound(), crossed = 0;
	}
	//! nothing is known of the controller's clock any more, nor which packets it means
	void StartAgain()
	{
		lo = Bound(), hi = Bound(), crossed = 0, have = false, stalledAt = 0;
		for (int64_t &s : sent)
			s = 0;
	}
	//! offset = monotonic - controller's time, known to `error` at worst; false without a report in the last second
	bool Offset(int64_t nowNs, int64_t &off, int64_t *error = nullptr) const
	{
		if (!have || nowNs - lastArrival >= 1000000000 || !hi.any)
			return false;
		const int64_t u = At(hi, nowNs, -1), l = lo.any ? At(lo, nowNs, 1) : u;
		off = l + (u - l) / 2;
		if (error)
			*error = lo.any ? std::max<int64_t>((u - l) / 2, 0) : INT64_MAX;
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
	double Drift() const { return Rate(); }

private:
	static uint32_t U32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
	static constexpr int64_t kBinNs = 10000000000; //!< the drift is read from the best bound of each 10 s
	struct Bound
	{
		bool any = false;
		int64_t v = 0, at = 0; //!< the tightest, and when it was
		int64_t binAt = 0, bin = 0, last = 0; //!< this bin's best, and the one's before
		bool haveLast = false;
		double moved = 0, over = 0; //!< ns moved over s, from bin to bin
	};
	//! The drift: how far the bins' best bounds moved, the steps left out (the delays change by milliseconds as the
	//! polling does; the clocks cannot).
	double Rate() const
	{
		const double over = lo.over + hi.over;
		return over < 60 ? 0 : std::max(-30.0, std::min(30.0, (lo.moved + hi.moved) / over * 1e-3));
	}
	//! the drift is known to this, us a second
	double Unsure() const
	{
		const double s = (lo.over + hi.over) / 2;
		return s < 30 ? 8 : std::max(0.5, 250 / s);
	}
	//! a bound now: moved with the drift, loosened (side: 1 the lower one, -1 the upper one)
	int64_t At(const Bound &b, int64_t nowNs, int side) const
	{
		return b.v + (int64_t)((double)(nowNs - b.at) * 1e-6 * (Rate() - side * Unsure()));
	}
	void Add(Bound &b, int64_t nowNs, int64_t v, int side)
	{
		if (!b.binAt || nowNs - b.binAt >= kBinNs) {
			if (b.binAt && b.haveLast && nowNs - b.binAt < 2 * kBinNs) {
				const double d = (double)(b.bin - b.last);
				if (d < 400000 && d > -400000)
					b.moved += d, b.over += kBinNs * 1e-9;
			}
			b.last = b.bin, b.haveLast = b.binAt != 0;
			b.binAt = nowNs, b.bin = v;
		} else if (side > 0 ? v > b.bin : v < b.bin) {
			b.bin = v;
		}
		const int64_t old = b.any ? At(b, nowNs, side) : 0;
		if (!b.any || (side > 0 ? v > old : v < old))
			b.any = true, b.v = v, b.at = nowNs;
		else if (nowNs - b.at > kBinNs) // the drift learnt since does not go back to before it was
			b.v = old, b.at = nowNs;
	}
	Bound lo, hi;
	int crossed = 0;
	int64_t sent[256] = {};
	int64_t lastArrival = 0, stalledAt = 0;
	uint64_t ext = 0;
	uint32_t lastTicks = 0;
	bool have = false;
};

//! How many packets (reports 0x03 and 0x05) may be on their way to the controller: the reports say which one reached it
//! last ([40], see TimeSync). While the headset looks for Bluetooth devices (Steam's Bluetooth page is open) the chip has
//! little time for the link, and at 290 packets a second they filled the socket's queue within seconds: BlueZ then took the
//! controller away (2026-12-23, docs/bluetooth.md, "A controller lost while the headset looks for others"). A packet that
//! waits that long is of no use anyway: its flash is over.
class SendWindow
{
public:
	static constexpr int kMost = 32;                //!< in normal use 5 to 10 are
	static constexpr int64_t kProbeNs = 125000000;  //!< one goes out this often all the same, so that a wrong count ends
	//! may the packet with this counter be sent now?
	bool Ready(uint8_t counter, int64_t nowNs) const
	{
		return !seen || (uint8_t)(counter - 1 - reached) < kMost || nowNs - lastSent >= kProbeNs;
	}
	void Sent(int64_t nowNs) { lastSent = nowNs; }
	//! an input report (45 bytes) arrived
	void Report(const uint8_t *b)
	{
		if (b[39] >> 6 == 1)
			seen = true, reached = b[40];
	}

private:
	bool seen = false; //!< this controller says what reached it
	uint8_t reached = 0;
	int64_t lastSent = 0;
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

//! A LED packet leaves this long before its flash (Exposures::Due), and not at all when less than the least is left. Until 2026-12-27 it left as a
//! frame set came (12 to 27 ms after its capture), for the first exposure whose flash was 12 ms away: measured worn, with the phase near
//! -9 ms, 16 exposures of 96 got none, 15 two, and one in three of the packets that left 16 to 20 ms ahead lit its exposure, 74 in 78 of those
//! that left 43 to 58 ms ahead. Too early is as bad: 80 ms ahead, where three wait in the controller, 28 in 96 did.
constexpr int64_t kLedLeadNs = 36000000, kLedLeastLeadNs = 24000000;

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
	//! The exposure whose packet is due now, 0: none yet. Each one once, the ones that no frame set has told of yet among them; asked every few ms.
	int64_t Due(int64_t nowNs, int64_t offsetNs)
	{
		if (!last)
			return 0;
		const int64_t at = Next(std::max(nowNs + kLedLeastLeadNs - offsetNs, given + period / 2));
		if (at + offsetNs - nowNs > kLedLeadNs)
			return 0;
		return given = at;
	}

private:
	int64_t last = 0, period = 33333333, given = 0;
};

//! A controller left still rests by itself: its firmware sends a sample every 50 ms, turns the LEDs off and ignores the
//! flash trains until it is moved (2026-12-19). Awake its samples are 5 ms apart, 25 ms at most when the chip polls it
//! seldom. At rest at the first one with the sensors off (q1wmr_proto.h, SensorsOff) or after 20 slow ones in a row (1 s),
//! awake at the first fast one with them on.
class RestDetector
{
public:
	//! the time between the last two samples, the controller's clock
	bool Update(double stepS, bool sensorsOff)
	{
		if (sensorsOff)
			slow = 20;
		else if (stepS < 0.040)
			slow = 0;
		else if (stepS < 0.5 && slow < 20)
			slow++;
		return slow >= 20;
	}

private:
	int slow = 0;
};

} // namespace q1wmr
