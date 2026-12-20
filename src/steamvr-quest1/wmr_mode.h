// The Windows Mixed Reality controllers' part in the hands / controllers switch (controllers_update.cpp).
#pragma once

//! A WMR controller in use is a controller in hand: back to the controllers while one is connected with the automatic
//! switch, and when one connects with the manual one (the quick menu's button still gives the hands while it stays
//! connected). 2026-12-18 (user): with the Touch controllers off and the switch manual, the hands came on when the
//! WMR controller dropped for a moment and stayed on after it was back.
inline bool WmrBringsControllersBack(bool wantHands, bool autoSwitch, bool wmr, bool wmrBefore)
{
	return wantHands && wmr && (autoSwitch || !wmrBefore);
}

//! The switch to the hands when no controller is left happens once per loss, re-armed when a controller is listed
//! again: a connected WMR controller counts. 2026-12-18 (user): the Touch controllers off, the WMR controller turned
//! off, and the hands did not come on (the switch had been used once already, and only a Touch controller re-armed it).
inline bool WmrRearmsNoController(bool touchListed, bool wmr) { return touchListed || wmr; }

//! Whether a connected WMR controller takes the place of the Touch controller of its hand (2026-12-20, user: the right WMR
//! controller replaces the right Touch one, the left the left; but with a single Touch controller connected and the WMR
//! one of the same side, both must work). So only when the other hand has a controller already, of either kind.
inline bool WmrReplacesTouch(bool wmrThisHand, bool touchOtherHand, bool wmrOtherHand)
{
	return wmrThisHand && (touchOtherHand || wmrOtherHand);
}

//! Two controllers of one side and none of the other: SteamVR has one right hand and one left, the WMR one takes the
//! free one.
inline bool WmrTakesOtherHand(bool wmrThisHand, bool touchThisHand, bool touchOtherHand, bool wmrOtherHand)
{
	return wmrThisHand && touchThisHand && !touchOtherHand && !wmrOtherHand;
}
