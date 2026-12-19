// wmr_leds.h: the WMR controllers' LED brightness, set by the headset from what its cameras see, as Windows does
// (docs/wmr-controllers.md, "LED brightness").
//
// Microsoft's MotionControllerSystem.dll (hololenssensors driver 10.0.19041.2054, read 2026-12-19: its DynamicBrightness
// settings and the function that logs "Device side: %s, Median amplitude: %6.1lf, Brightness: %3d") measures the median
// amplitude of the controller's LED blobs and moves the brightness (1..399, the LED control packet's) toward a target:
// - blobs seen: brightness * target / median, unless that is within 10 % of the current one (NewValueTolerancePercents);
// - none seen: up by 5 % of 399 (BrightnessIncreaseStepPercents of MaxBrightnessValuePrimary);
// - kept within [MinValueBoost + 1 = 51, 399]; 200 when the dynamic brightness is off (InitialOrStaticBrightness).
// Its target is 300 DN of its detector's amplitude, on its cameras at gain 16. Ours is the blob's peak above its
// surroundings, in the 8-bit CONTROLLER frames at 400 us and gain 4 (q1wmrhal.h): kTarget keeps it under the
// saturation (2026-12-19 at a fixed 399: 54 % of the blobs saturated, up to 18 px, and Meta's tracker reset its matches
// on "Anomalous blob size"). Microsoft's floor of 51 is too bright here: a controller on the desk 25 cm from the
// cameras still gave saturated blobs of 11 to 33 px at 51 (2026-12-19, 20:13); the packet takes 1 to 399.
// Lost by Meta's tracking, the controller has no place to look for its blobs: Microsoft's "none seen, brighter" then
// drove it to 399 and saturated blobs at the very time it had to be found again (user, 2026-12-19: lost and never
// found again, "the LEDs are too bright"). A fixed value while lost was no better: at 200, 25 cm from the cameras, its
// blobs were saturated and up to 42 px, Meta's tracker reset its matches on "Anomalous blob size" and never found it,
// so it stayed lost and at 200 (20:27). Lost, it then took every blob no tracked controller owned: with the controllers
// put down (their LEDs off) that was the room's lamps, 26 to 34 saturated blobs, and the brightness went down to 46 and
// on; picked up again, they were too dim to be found and never came back (21:15). Microsoft only measures the blobs it
// matched to the controller, and so do we since. Lost, back at 200, the right controller then stayed lost: tracked, the
// left one settled between 25 and 130 at arm's length, so 200 saturated ("Anomalous blob size" on R), and its blobs in
// the left one's place drove that one down to 25 (21:20). Lost, it now sweeps kLostLevels, each held kLostSteps measures
// (0.6 s): one of them suits the distance it is at, whatever that is, and the tracking finds it there. In sight but
// without a blob (its LEDs turned away, hidden by the hand) the same rule drove it to 399 within 2 s (worn, 20:16:
// "shine bright like a diamond", nothing tracked): it is kept instead, and goes up only from blobs measured too dim,
// by kMaxRise a step at most. A step goes half way (in ratio): the full one hunted between 170 and 399 worn, the median
// changing with the LEDs in sight (20:34).
//
// Plain logic, no SteamVR: test_wmr_leds.cpp.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace q1wmrleds {

constexpr int kMin = 4, kMax = 399, kStart = 200; //!< kStart: Microsoft's InitialOrStaticBrightness
//! DN above the surroundings: bright blobs, as the Touch LEDs give Meta's tracker. At 130, with the controller lost at
//! 80, its blobs peaked at 50-190 and Meta's tracker never found it again (2026-12-19 20:19).
constexpr double kTarget = 200;
constexpr double kTolerance = 0.10;  //!< Microsoft's NewValueTolerancePercents
constexpr double kMaxRise = 1.25;    //!< the most a step multiplies the brightness by
constexpr int kMinPeak = 40;         //!< a pixel that bright can be an LED (the CONTROLLER frames are ~0-15 elsewhere)
constexpr int kBackgroundAt = 4;     //!< px: the surroundings, past a small blob's edge

struct Blob
{
	int x, y;
	int amplitude; //!< peak minus the darkest of 8 pixels kBackgroundAt away
};

/*
 * The blobs of one 8-bit image: the pixels at least kMinPeak bright that are the largest of their 3 x 3 neighbours, an
 * equal neighbour counting against the later one in raster order, and that have no blob found before them within
 * kBackgroundAt pixels (a round saturated plateau has a first pixel on each of its upper rows). At most max of them.
 */
inline int FindBlobs(const uint8_t *img, int w, int h, int stride, Blob *out, int max)
{
	int n = 0;
	const int b = kBackgroundAt;
	for (int y = b; y < h - b; y++) {
		const uint8_t *r = img + (size_t)y * stride;
		for (int x = b; x < w - b; x++) {
			const int v = r[x];
			if (v < kMinPeak)
				continue;
			const uint8_t *u = r - stride, *d = r + stride;
			// earlier neighbours must be lower, later ones not higher
			if (u[x - 1] >= v || u[x] >= v || u[x + 1] >= v || r[x - 1] >= v || r[x + 1] > v || d[x - 1] > v ||
			    d[x] > v || d[x + 1] > v)
				continue;
			const uint8_t *ub = r - (size_t)b * stride, *db = r + (size_t)b * stride;
			int bg = std::min({(int)ub[x - b], (int)ub[x], (int)ub[x + b], (int)r[x - b], (int)r[x + b], (int)db[x - b],
			                   (int)db[x], (int)db[x + b]});
			bool near = false;
			for (int j = n - 1; j >= 0 && out[j].y >= y - b && !near; j--)
				near = abs(out[j].x - x) <= b;
			if (near)
				continue;
			if (n < max)
				out[n++] = {x, y, v - bg};
		}
	}
	return n;
}

//! A tracking camera, as Quest1CamCalib: fisheye (Fisheye62's radial part; enough to tell the two controllers apart)
struct Cam
{
	double f = 0, cx = 0, cy = 0, k[6] = {};
	double R[3][3] = {}; //!< head from camera (OpenCV axes)
	double t[3] = {};    //!< the camera's centre in the head
	int w = 640, h = 480;
	bool ok = false;

	//! a point of the head frame to pixels; false behind the lens' field or out of the image
	bool Project(const double p[3], double &px, double &py, double &depth) const
	{
		const double q[3] = {p[0] - t[0], p[1] - t[1], p[2] - t[2]};
		const double x = R[0][0] * q[0] + R[1][0] * q[1] + R[2][0] * q[2];
		const double y = R[0][1] * q[0] + R[1][1] * q[1] + R[2][1] * q[2];
		const double z = R[0][2] * q[0] + R[1][2] * q[1] + R[2][2] * q[2];
		const double r = sqrt(x * x + y * y), th = atan2(r, z);
		if (!ok || th > 1.45)
			return false;
		double poly = 1, tp = 1;
		for (int j = 0; j < 6; j++) {
			tp *= th * th;
			poly += k[j] * tp;
		}
		const double thd = th * poly;
		px = cx + f * (r > 1e-12 ? thd * x / r : 0);
		py = cy + f * (r > 1e-12 ? thd * y / r : 0);
		depth = sqrt(x * x + y * y + z * z);
		return px >= 0 && py >= 0 && px < w && py < h;
	}
};

//! One controller's place in one camera's image, for telling its blobs from the other one's
struct Place
{
	bool in = false;
	double px = 0, py = 0, radius = 0;
};

//! the controller at depth (m) covers its LED ring (~6 cm) and the pose's error: the place's radius, px. The place is the
//! ring's centre (wmr_pose.h, RingInMeta); 12 cm and 30 px took in the other controller held beside it (21:37).
inline double PlaceRadius(double f, double depth)
{
	return 15 + f * 0.08 / std::max(depth, 0.1);
}

//! Which controller a blob is (0, 1), or -1: the nearest of the places it lies in
inline int Owner(const Blob &b, const Place place[2])
{
	int best = -1;
	double bestD = 0;
	for (int h = 0; h < 2; h++) {
		if (!place[h].in)
			continue;
		const double dx = b.x - place[h].px, dy = b.y - place[h].py, d = dx * dx + dy * dy;
		if (d <= place[h].radius * place[h].radius && (best < 0 || d < bestD))
			best = h, bestD = d;
	}
	return best;
}

inline double Median(std::vector<int> &v)
{
	if (v.empty())
		return 0;
	const size_t m = v.size() / 2;
	std::nth_element(v.begin(), v.begin() + m, v.end());
	double hi = v[m];
	if (v.size() % 2)
		return hi;
	return (hi + *std::max_element(v.begin(), v.begin() + m)) / 2;
}

/*
 * One controller's brightness. Step() once per measure with its blobs' amplitudes since the last step (none: kept);
 * Lost() instead while Meta's tracking does not place it.
 */
class Brightness
{
public:
	int Value() const { return value; }
	void Reset() { value = kStart, lost = 0; }
	int Lost()
	{
		value = kLostLevels[lost / kLostSteps % kLostCount];
		lost++;
		return value;
	}
	int Step(std::vector<int> &amplitudes)
	{
		if (lost) // found again: from the level it was found at
			lost = 0;
		if (!amplitudes.empty()) {
			const double ratio = kTarget / std::max(Median(amplitudes), 1.0);
			if (std::fabs(ratio - 1) >= kTolerance)
				value = (int)(value * std::min(std::sqrt(ratio), kMaxRise));
		}
		value = std::max(kMin, std::min(kMax, value));
		return value;
	}

	static constexpr int kLostCount = 3, kLostSteps = 3;
	static constexpr int kLostLevels[kLostCount] = {40, 80, 160};

private:
	int value = kStart;
	unsigned lost = 0;
};

} // namespace q1wmrleds
