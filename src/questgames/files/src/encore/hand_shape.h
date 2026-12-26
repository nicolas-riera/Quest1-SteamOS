// hand_shape.h: the size of the hand that games are given to draw (patches/35-free-hands.patch, docs/quest-games.md).
//
// SteamVR has no hand mesh, so the engine makes one, with the skeleton that a game poses with the tracked joints. Upstream's is 12.5 cm from the wrist to
// the tip of the middle finger, with bones of 2.5 cm all alike: a game that draws its hands from it had them a third too small, with controllers too (worn,
// 2026-12-26, Hand Physics Lab). This one is a grown-up's, 18.7 cm, with the bones' usual lengths.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>

namespace encore {
struct Place { float x, z; };  // metres from the wrist: x towards the thumb, z towards the fingers
// In the order of XrHandJointEXT: the palm, the wrist, the thumb's four, then five a finger from the palm's bone to the tip.
inline constexpr std::array<Place, 26> kHand{{
    {.000f, .050f}, {.000f, .000f},
    {.020f, .030f}, {.038f, .060f}, {.052f, .087f}, {.063f, .110f},
    {.015f, .035f}, {.024f, .092f}, {.027f, .131f}, {.028f, .155f}, {.029f, .177f},
    {.003f, .035f}, {.003f, .095f}, {.003f, .138f}, {.003f, .165f}, {.003f, .187f},
    {-.009f, .034f}, {-.017f, .088f}, {-.020f, .127f}, {-.021f, .152f}, {-.022f, .174f},
    {-.019f, .032f}, {-.035f, .078f}, {-.041f, .108f}, {-.044f, .127f}, {-.046f, .146f},
}};
// The knuckles: their distance from the wrist does not change with the fingers' bend, which makes them the measure of a tracked hand's size.
inline constexpr std::array<int, 4> kKnuckles{7, 12, 17, 22};
}  // namespace encore
