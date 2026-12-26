// wmr_leds.h: the WMR controllers' LED brightness, set by the headset from what its cameras see, as Windows does
// (docs/wmr-controllers.md, "LED brightness").
//
// Microsoft's MotionControllerSystem.dll (hololenssensors driver 10.0.19041.2054, read 2026-12-19: its DynamicBrightness
// settings) measures the median amplitude of the controller's LED blobs and moves the brightness (1..399, the LED control
// packet's, a duty: the blobs' amplitude is proportional to it) toward a target: brightness * target / median, unless
// that is within 10 % of the current one; up by a step while none is seen; kept within [51, 399].
// Ours does it at every frame set and goes there at once: the packet that lit a frame set is known (q1wmr_shm.h,
// led_sent), so the value that would have given the target is too, whatever was asked for since.
//
// Measured worn (2026-12-20, gain 4, 400 us): a LED that flashes on the exposure gives 600 to 1400 DN at 1 m at brightness
// 100 (its blobs saturated, so at least), 4 to 7 at 60 us and gain 3 (tried that afternoon and dropped, q1wmrhal.h). (The 6 DN of the
// recordings before were flashes beside it: q1wmr_ledsync.h, TimeSync.) The full brightness up close makes a glare, not a
// spot. A lost controller keeps its brightness for half a second, then
// goes to one that shows it at arm's length, and stays there.
// SAFETY: never make the LEDs pulse, not even to look for a controller (q1wmr_ledsync.h, LedLevel, which enforces it).
//
// Plain logic, no SteamVR: test_wmr_leds.cpp.
#pragma once

#include <algorithm>
#include <cmath>

namespace q1wmrleds {

constexpr int kMin = 5, kMax = 399, kStart = 100;
constexpr double kLight = 1.0; //!< DN at 1 m for a brightness of 1
constexpr double kTarget = 120;     //!< DN above the surroundings: clear of the noise, well under the saturation
constexpr double kTolerance = 0.10; //!< Microsoft's NewValueTolerancePercents
constexpr int kSaturated = 225;     //!< DN above the surroundings: brighter than can be told
constexpr int kLost = 150;           //!< where a lost one is looked for
constexpr int kMisses = 15;          //!< frame sets without it before that: a hand passing is not the distance

//! One controller's brightness. Seen() or Missed() once per frame set.
class Brightness
{
public:
	int Value() const { return value; }
	void Reset() { value = kStart, missed = 0; }
	//! amplitude: the median of its blobs'; lit: the brightness the frame set was lit with (0: not known)
	int Seen(int amplitude, int lit)
	{
		missed = 0;
		if (lit <= 0)
			lit = value;
		const double want = amplitude >= kSaturated ? lit * 0.5 : lit * kTarget / std::max(amplitude, 5);
		if (std::fabs(want / value - 1) >= kTolerance)
			value = std::max(kMin, std::min(kMax, (int)std::lround(want)));
		return value;
	}
	int Missed()
	{
		if (++missed == kMisses)
			value = kLost;
		return value;
	}

private:
	int value = kStart, missed = 0;
};

//! When the LEDs flash, from what the cameras see of them (2026-12-20).
//!
//! q1wmrd puts each flash on the exposure through the controller's clock, read over Bluetooth (q1wmr_ledsync.h,
//! TimeSync). That reading moves by 3 ms and more when the link changes pace (polled every 5 ms while the controller is
//! seen, slowly while it rests or waits): the flash is 3 ms wide, the exposure 0.4 ms, so the cameras then got a thirtieth of
//! the light. Worn, both controllers were found in every frame set for the first half minute, then one of them in a
//! third, its light at 10 instead of 300 to 600 and the brightness at the top for nothing ("too bright", user). No reading
//! of that clock held (four tried that day). The cameras tell how much of the flash an exposure got: so the phase asked
//! for alternates a little either side of the one kept, and the one kept moves toward the side that gave more light, the
//! light through the brightness it was lit with (the distance changes far slower than every other frame set). With the
//! flash in the middle both sides get all of it and nothing moves. When none is seen for half a second the phase is looked
//! for around the one kept, half the time on it, so a controller that was only out of sight is found again at once.
//! SAFETY: only the time of the flash moves, never its brightness (LedLevel).
class Phase
{
public:
	static constexpr int kDither = 700;    //!< us either side: 0.6 ms from the edge when in the middle (1.3 ms of room)
	static constexpr int kGain = 800;      //!< us moved when one side gets all the light and the other none
	static constexpr int kSamples = 6;     //!< frame sets on each side before a move (0.4 s)
	static constexpr int kHuntAfter = 15;  //!< frame sets without a sighting before it is looked for (0.5 s)
	static constexpr int kInView = 10;     //!< a miss this soon after a sighting is a flash beside the exposure
	//! us either side of q1wmrd's own phase. Worn (2026-12-20) both controllers settled 6 ms from it, -22.8 ms, and one went
	//! to -24.2 after a jump: 8 ms was too few. Beyond, the next flash of the train is used (three, kPeriod apart).
	static constexpr int kRange = 12000;
	static constexpr int kPeriod = 11096; //!< us between the train's flashes (the firmware's ramp_controller.c)
	static constexpr int kHold = 2;        //!< frame sets on each phase looked at
	static constexpr int kProbe[16] = {0, 1500, 0, -1500, 0, 3000, 0, -3000, 0, 4500, 0, -4500, 0, 6000, 0, -6000};

	//! range: us it may go either side of the first; period: us between the flashes of a train, 0 when there is one
	explicit Phase(int range = kRange, int period = kPeriod) : range(range), period(period) {}
	void Reset() { *this = Phase(range, period); }
	//! The phase kept, us from the exposure (0: not known yet)
	int Kept() const { return centre; }
	bool Looking() const { return unseen >= kHuntAfter; }
	//! Once a frame set while the controller is awake. used: the phase that lit it (q1wmr_led_sent::offset_us; 0: not
	//! known); seen: found in it; light: its blobs' median amplitude over the brightness that lit it. Returns the phase to
	//! ask q1wmrd for (0: its own).
	int Step(int used, bool seen, double light)
	{
		if (!home && used)
			home = centre = used;
		if (!home)
			return 0;
		unseen = seen ? 0 : unseen + 1;
		if (unseen >= kHuntAfter) {
			n[0] = n[1] = 0, sum[0] = sum[1] = 0;
			const int k = looked++ / kHold, v = kProbe[k % 16];
			// without a train's next flash to meet, every other round goes on to the ends of the range
			const int beyond = period || k % 32 < 16 || !v ? 0 : v > 0 ? 6000 : -6000;
			return Clamp(centre + v + beyond);
		}
		if (looked) { // found while looking: where it was found
			looked = 0;
			if (used)
				centre = Centre(used);
			return Ask();
		}
		int d = used ? used - centre : 0; // within half a period: an asked phase may be on the train's next flash (Clamp)
		if (d > period / 2)
			d -= period;
		else if (d < -period / 2)
			d += period;
		const int side = d > kDither / 2 ? 0 : d < -kDither / 2 ? 1 : -1;
		if (side >= 0 && (seen || unseen < kInView)) {
			sum[side] += seen ? light : 0, n[side]++;
			if (n[0] >= kSamples && n[1] >= kSamples) {
				const double a = sum[0] / n[0], b = sum[1] / n[1];
				if (a + b > 0)
					centre = Centre(centre + (int)std::lround(kGain * (a - b) / (a + b)));
				n[0] = n[1] = 0, sum[0] = sum[1] = 0;
			}
		}
		return Ask();
	}

private:
	int Clamp(int v) const
	{
		if (v < home - range)
			v = period ? v + period : home - range;
		else if (v > home + range)
			v = period ? v - period : home + range;
		return std::max(-30000, std::min(-1, v)); // what q1wmrd takes
	}
	//! One flash a cycle: the range has ends, and the phase kept stays off them, or only one side is asked for and it never leaves
	int Centre(int v) const
	{
		return period ? Clamp(v) : std::max(home - range + kDither, std::min(home + range - kDither, Clamp(v)));
	}
	int Ask()
	{
		flip = !flip;
		return Clamp(centre + (flip ? kDither : -kDither));
	}
	int range, period;
	int home = 0, centre = 0, unseen = 0, looked = 0, n[2] = {};
	double sum[2] = {};
	bool flip = false;
};

} // namespace q1wmrleds
