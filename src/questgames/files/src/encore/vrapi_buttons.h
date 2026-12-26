// The bits of VrApi's Buttons (VrApi_Input.h) for a click of the thumbstick, for both of the engine's places that name them.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace encore {

// A Touch controller sets two: ovrButton_Joystick, and its own hand's ovrButton_LThumb or ovrButton_RThumb. Games read one or
// the other: of the ports that ran on the Quest through VrApi, RTCWQuest reads the first and ioq3quest the second.
constexpr std::uint32_t vrapi_stick_click(bool right) { return 0x80000000u | (right ? 0x4u : 0x400u); }

}  // namespace encore
