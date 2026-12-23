// The Windows Mixed Reality controllers' part in the hands / controllers switch (controllers_update.cpp).
#pragma once

//! A WMR controller that connects is a controller taken in hand: back to the controllers from the hands mode, in both
//! switch modes. 2026-12-18 (user): with the Touch controllers off and the switch manual, the hands came on when the WMR
//! controller dropped for a moment and stayed on after it was back. One that stays connected no longer keeps the hands
//! away (2026-12-20, user: the hands mode must work with the WMR controllers as with the Touch ones, put down or by the
//! quick menu's button, until one is pressed).
inline bool WmrBringsControllersBack(bool wantHands, bool wmr, bool wmrBefore)
{
	return wantHands && wmr && !wmrBefore;
}

//! The switch to the hands when no controller is left happens once per loss, re-armed when a controller is listed
//! again: a connected WMR controller counts. 2026-12-18 (user): the Touch controllers off, the WMR controller turned
//! off, and the hands did not come on (the switch had been used once already, and only a Touch controller re-armed it).
inline bool WmrRearmsNoController(bool touchListed, bool wmr) { return touchListed || wmr; }

//! Whether a connected WMR controller takes the place of the Touch controller of its hand (2026-12-20, user: the right WMR
//! controller replaces the right Touch one, the left the left; but with a single Touch controller connected and the WMR
//! one of the same side, both must work). So when the other hand has a controller already, of either kind, or when there is no
//! Touch controller on this hand at all (2026-12-23: the WMR one then has the hand's place in Meta's tracking too).
inline bool WmrReplacesTouch(bool wmrThisHand, bool touchThisHand, bool touchOtherHand, bool wmrOtherHand)
{
	return wmrThisHand && (!touchThisHand || touchOtherHand || wmrOtherHand);
}

//! Whether a Touch controller counts as listed at an update where q1handsd's shared memory could not be read (a copy
//! during its write, or an update over 300 ms old): the last answer while q1handsd was read less than unlistedS ago, and
//! only then whether its pose was valid lately. 2026-12-21 (user, worn): "with just the left WMR controller it is the left
//! Touch in Steam Link VR, until it randomly becomes the right one". The right Touch controller was asleep on the table:
//! listed, without a pose. One unread update made it unlisted, the WMR controller took SteamVR's right hand for that
//! update (WmrTakesOtherHand), and was given the left one back 10 to 30 ms later; Steam Link VR kept the right one.
inline bool ListedWithoutQ1handsd(bool before, double sinceReadS, double sinceValidS, double unlistedS)
{
	return sinceReadS < unlistedS ? before : sinceValidS < unlistedS;
}

//! Whether libossdk's list has a Touch controller of the user's on this hand. While a WMR controller stands in, the one it lists is
//! the one we make up (ours; q1vtouch_model.h), for some seconds after too, and the sensors HAL alone knows of a real one
//! (hal: 1 connected, 0 not, -1 not known).
inline bool RealTouchListed(bool ossdk, bool ours, int hal) { return ours ? hal == 1 : ossdk; }

//! Whether a hand has a Touch controller (Hand::listed): listed, or less than unlistedS ago. A controller asleep on the table is
//! still connected. Not from the time it is first missed: with hand tracking off q1handsd writes twice a second, 200 ms of each
//! half second go unread, and a controller that was not there counted as listed for ever.
class TouchListed
{
public:
	//! Once per update. read: q1handsd's memory was read; answers: Meta's service answers it; known: with the head tracked (else
	//! its list says nothing); real: RealTouchListed; none: the sensors HAL says that no real one is connected; validS: since
	//! its last valid pose
	bool Step(double now, bool read, bool answers, bool known, bool real, bool none, double validS, double unlistedS)
	{
		if (read && answers)
			readAt = now;
		if (known) {
			// before the first list: there, not to give a WMR controller the other hand while libossdk starts
			if (real || (!at && !none))
				at = now;
			listed = at && now - at < unlistedS;
		} else if (!read) { // one unread update changes nothing
			listed = ListedWithoutQ1handsd(listed, now - readAt, validS, unlistedS);
		}
		return listed;
	}

private:
	double at = 0, readAt = -1e9;
	bool listed = false;
};

//! Two controllers of one side and none of the other: SteamVR has one right hand and one left, the WMR one takes the
//! free one.
inline bool WmrTakesOtherHand(bool wmrThisHand, bool touchThisHand, bool touchOtherHand, bool wmrOtherHand)
{
	return wmrThisHand && touchThisHand && !touchOtherHand && !wmrOtherHand;
}

//! Which controller of one hand is in use when a Touch and a WMR controller are both there for it (2026-12-20, user: a
//! press on the other one moves to it; the one put aside stays connected, ignored, its LEDs at their lowest). A press of
//! a button only (the trigger or the grip pulled at least halfway counts): not a touch, a push of the stick or a motion,
//! so that a controller knocked on the table or moved in a pocket does not take over. And:
//! - the press must start after kIdleS with nothing pressed on that controller (a button held through its wake-up or its
//!   connection is no new press);
//! - nothing pressed on the one in use for kInUseS (it is not in use while the other is pressed);
//! - kCooldownS since the last change, so that the two never go back and forth;
//! - the press that switches is not given to the game: Swallow() until everything is released on it.
//! A WMR controller that connects is taken (it was just turned on to be used); a Touch controller that connects while
//! the WMR one is there is not.
class WmrHotswap
{
public:
	static constexpr double kIdleS = 0.3, kInUseS = 0.5, kCooldownS = 1.5;

	//! Once per update, whatever is connected. Returns whether the WMR controller is the one in use (always when the
	//! Touch one is not there, never when the WMR one is not).
	bool Step(double now, bool touchThere, bool wmrThere, bool touchButton, bool wmrButton)
	{
		if (wmrThere && !have[1])
			wmr = true, changedAt = now, swallow = wmrButton;
		else if (touchThere && !have[0] && !wmrThere)
			wmr = false;
		for (int k = 0; k < 2; k++) {
			const bool there = k ? wmrThere : touchThere, button = there && (k ? wmrButton : touchButton);
			if (there && !have[k]) // its state when it comes is no press
				down[k] = button, upAt[k] = button ? -1e9 : now, pressedAt[k] = button ? now : -1e9;
			edge[k] = button && !down[k] && now - upAt[k] >= kIdleS;
			if (button)
				pressedAt[k] = now;
			else if (down[k])
				upAt[k] = now;
			down[k] = button;
			have[k] = there;
		}
		if (touchThere && wmrThere) {
			const int other = wmr ? 0 : 1, inUse = wmr ? 1 : 0;
			if (edge[other] && now - pressedAt[inUse] >= kInUseS && now - changedAt >= kCooldownS)
				wmr = !wmr, changedAt = now, swallow = true, switched = true;
		}
		const bool w = wmrThere && (wmr || !touchThere);
		if (swallow && !(w ? wmrButton : touchButton))
			swallow = false;
		return w;
	}
	//! The controller now in use came with a press that must not reach the game: hold its inputs until it is released
	bool Swallow() const { return swallow; }
	//! A switch happened in the last Step (for the log), cleared by reading it
	bool Switched()
	{
		const bool s = switched;
		switched = false;
		return s;
	}

private:
	bool wmr = true, swallow = false, switched = false;
	bool have[2] = {}, down[2] = {}, edge[2] = {};
	double upAt[2] = {-1e9, -1e9}, pressedAt[2] = {-1e9, -1e9}, changedAt = -1e9;
};
