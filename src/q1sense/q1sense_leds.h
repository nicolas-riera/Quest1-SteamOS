// q1sense_leds.h: where a PS VR2 Sense controller's LEDs are. The controllers do not tell. Measured with a Quest 1's own cameras on
// one pair (2026-12-26, docs/controllers-psvr2.md, "The LED model"): where the light is seen to come from, through the plastic.
#pragma once

namespace q1sense {

struct Led
{
	double pos[3], normal[3]; //!< metres; the controller's axes (x right, y up, z back)
};

constexpr int kLeds = 17;
//! The right controller's, from their middle. The left one is its mirror image (measured apart: 0.6 mm in the median, 1.0 at worst).
constexpr Led kRightLeds[kLeds] = {
    {{-0.0575, -0.0272, 0.0176}, {-0.97, -0.24, 0.01}},
    {{-0.0429, -0.0413, 0.0315}, {-0.60, -0.48, 0.64}},
    {{0.0149, -0.0685, 0.0237}, {0.17, -0.85, 0.49}},
    {{0.0360, -0.0664, 0.0052}, {0.45, -0.80, -0.40}},
    {{0.0569, -0.0433, 0.0162}, {0.81, -0.49, 0.33}},
    {{0.0699, -0.0206, -0.0017}, {0.97, -0.18, 0.15}},
    {{0.0662, 0.0150, -0.0028}, {0.94, 0.34, 0.06}},
    {{0.0320, 0.0093, -0.0687}, {0.49, 0.31, -0.82}},
    {{0.0499, 0.0341, 0.0131}, {0.67, 0.63, 0.39}},
    {{0.0018, 0.0098, -0.0751}, {0.01, 0.24, -0.97}},
    {{0.0043, 0.0519, 0.0185}, {0.05, 0.91, 0.41}},
    {{-0.0172, 0.0519, 0.0066}, {-0.31, 0.92, -0.22}},
    {{-0.0291, 0.0406, 0.0246}, {-0.41, 0.75, 0.52}},
    {{-0.0472, 0.0306, 0.0125}, {-0.77, 0.62, -0.15}},
    {{-0.0289, 0.0089, -0.0671}, {-0.48, 0.23, -0.85}},
    {{-0.0496, 0.0138, 0.0295}, {-0.71, 0.35, 0.62}},
    {{-0.0596, 0.0015, 0.0164}, {-0.98, 0.20, -0.09}},
};
//! Their middle from the IMU. That one is not mirrored: it is about 10 mm to a side.
constexpr double kMiddle[2][3] = {{-0.0075, 0.0200, 0.0178}, {0.0177, 0.0210, 0.0178}}; // left, right

//! One of a hand's LEDs from its IMU, in the controller's axes
inline Led LedOf(bool right, int i)
{
	Led l = kRightLeds[i];
	if (!right)
		l.pos[0] = -l.pos[0], l.normal[0] = -l.normal[0];
	for (int k = 0; k < 3; k++)
		l.pos[k] += kMiddle[right][k];
	return l;
}

} // namespace q1sense
