// hand_device.h: a hand has two devices in SteamVR, the controller it holds and the free hand, one of them connected at a time (issue #288,
// docs/hand-tracking.md "2026-12-30").
//
// Until 2026-12-30 one device was both. How well a device tracks fingers is said once, as its skeleton is made, and it was made as fully tracked, so
// for a moment after each finger's move on a held controller SteamVR's OpenXR gave a game an unobstructed hand: a free one. SteamVR's runtime asks
// that level of the hand's device each time: only a fully tracked one is "unobstructed", the others are "controller".
#pragma once

namespace q1hand
{

//! OpenVR's EVRSkeletalTrackingLevel (the driver checks that they are the same)
enum SkeletonLevel { SKELETON_ESTIMATED = 0, SKELETON_PARTIAL = 1, SKELETON_FULL = 2 };

//! The fingers around a controller come from its buttons and touch sensors, as an Index controller's and our Sense's (wmr.cpp)
constexpr SkeletonLevel LevelOf(bool freeHand) { return freeHand ? SKELETON_FULL : SKELETON_PARTIAL; }

//! "Touch" is what Steam's Identify knows (src/q1pairing), and "WMR" what vrlink's shim moves to the Touch's frame (quest1_vrlink_role.h)
constexpr const char *SerialOf(bool freeHand, bool left)
{
	return freeHand ? (left ? "QUEST1-Hand-Left" : "QUEST1-Hand-Right") : (left ? "QUEST1-Touch-Left" : "QUEST1-Touch-Right");
}

//! Whether the free hand is the one connected: all through the hands mode, out of sight too (a hand not seen is no controller taken up), but
//! for the time a controller put down is still shown where it lies (hand_hold.h, ShowPutDown)
constexpr bool FreeHandIsDevice(bool handsMode, bool shownPutDown) { return handsMode && !shownPutDown; }

//! What a control of the connected device gets. The controller's own is for the controller alone: a press on it is what ends the hands mode, and
//! given to both devices it would be two presses, the dashboard opened and closed again.
constexpr float ControlOf(bool freeHand, float controller, float gesture)
{
	return freeHand ? gesture : controller;
}

//! The free hand has no render model. But SteamVR draws its own generic controller in place of a device that has none as it comes (worn, 2026-12-30:
//! Steam controllers in both hands), and nothing for one whose model is taken away afterwards. So it comes with the Touch's, not to be seen.
class ModelTakenAway
{
public:
	//! Each update: whether the model goes now. `there`: SteamVR has the device
	bool Step(double now, bool there)
	{
		if (!there) {
			since = 0;
			gone = false;
			return false;
		}
		if (since == 0)
			since = now;
		if (gone || now - since < kWithModelS)
			return false;
		return gone = true;
	}
	//! ... and whether the hand may be seen: a little later, as SteamVR has to hear of it
	bool Seen(double now) const { return gone && now - since >= kWithModelS + kHeardS; }

	static constexpr double kWithModelS = 0.4, kHeardS = 0.2;

private:
	double since = 0;
	bool gone = false;
};

} // namespace q1hand
