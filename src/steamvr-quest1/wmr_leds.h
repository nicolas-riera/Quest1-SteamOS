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
// Measured on a recording (2026-12-20, gain 4, 400 us, 1700 fixes): a LED gives ~6 DN at 1 m at brightness 100, so 399
// saturates within 30 cm only, and at arm's length it takes 200 and more to be clear of the noise. Saturated blobs do
// not lose the tracking (0.5 px at 250 DN); they did Meta's, which threw its matches away on them: the levels swept
// while lost, 40 / 80 / 160, were for it. So a lost controller goes up to the full brightness in a few frame sets.
//
// Plain logic, no SteamVR: test_wmr_leds.cpp.
#pragma once

#include <algorithm>
#include <cmath>

namespace q1wmrleds {

constexpr int kMin = 30, kMax = 399, kStart = 200; //!< kStart: Microsoft's InitialOrStaticBrightness
constexpr double kTarget = 120;     //!< DN above the surroundings: clear of the noise, well under the saturation
constexpr double kTolerance = 0.10; //!< Microsoft's NewValueTolerancePercents
constexpr int kSaturated = 225;     //!< DN above the surroundings: brighter than can be told
constexpr int kMisses = 3;          //!< frame sets without it before it goes up: a hand passing is not the distance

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
		if (++missed >= kMisses)
			value = std::min(kMax, std::max(kMin, value * 3 / 2));
		return value;
	}

private:
	int value = kStart, missed = 0;
};

} // namespace q1wmrleds
