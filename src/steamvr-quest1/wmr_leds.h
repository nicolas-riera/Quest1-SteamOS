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
// 100 (its blobs saturated, so at least), 70 to 160 at the 60 us and gain 3 used since (q1wmrhal.h). (The 6 DN of the
// recordings before were flashes beside it: q1wmr_ledsync.h, TimeSync.) The full brightness up close makes a glare, not a
// spot. A lost controller is looked for at every brightness in turn: up by
// half at each frame set, then from a low one again.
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
constexpr int kAgain = 25;          //!< where a search starts again
constexpr int kMisses = 3;          //!< frame sets without it before it goes up: a hand passing is not the distance

//! One controller's brightness. Seen() or Missed() once per frame set.
class Brightness
{
public:
	int Value() const { return value; }
	void Reset() { value = kStart, missed = atMax = 0; }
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
		if (++missed >= kMisses)
			value = value < kMax ? std::min(kMax, value * 3 / 2 + 1) : ++atMax >= kMisses ? kAgain : kMax;
		if (value < kMax)
			atMax = 0;
		return value;
	}

private:
	int value = kStart, missed = 0, atMax = 0;
};

} // namespace q1wmrleds
