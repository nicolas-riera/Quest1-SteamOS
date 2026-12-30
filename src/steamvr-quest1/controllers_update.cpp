// controllers_update.cpp: part of controllers.cpp (included there, not built alone): the switch between controllers
// and hands, and each hand's update.

/*
 * Hands or controllers (user, 2026-12-01: the switch must be sure the controllers are put down, and come back the
 * moment one is picked up). Meta's Quest 1 cameras serve one or the other (docs/hand-tracking.md), so this decides
 * and q1handsd switches the system:
 * - to hands when both controllers are put down (hand_hold.h, PutDown: asleep, or their motion over the last two seconds
 *   says they lie, not that a hand holds them) with nothing pressed, pushed or touched for kQuietS. Each
 *   controller's last tracked position is kept as where it was put down; until a hand is seen in front of the user, and
 *   both away from those places (hand_hold.h, MayTake), the controllers stay shown where they lie (UpdateHand).
 * - back to controllers as soon as one is touched (any capacitive sensor, button, trigger, grip or stick), never on a
 *   motion alone (user, 2026-12-23: "a touch or a button"). In hands mode the controllers sleep: it comes from libossdk
 *   through q1handsd, as the start of a use (controller_events), never a level.
 *   A try also ends when a hand stays where a controller was put down, or beside it (it holds it, hand_hold.h), but only while no hand
 *   has become a device: the controllers are still the ones shown then, so nothing switches for the user. The same goes for
 *   a controller that is moved then with a hand seen beside one (hand_hold.h, TakenAlong): asleep, it stayed frozen in place
 *   (user, 2026-12-26). With no hand in sight, or one in use, never.
 * - a try that ends without any hand having become a device is not made again before a controller moves (user,
 *   2026-12-02: holding a controller still, the mode went back and forth every second), or a while has gone by (hand_hold.h, Again).
 */
// Put down or in a hand: hand_hold.h (Motion). Asleep (Meta's tracking stops a still controller after a while): put
// down for sure.
constexpr double kQuietS = 2.0;        // awake
constexpr double kQuietAsleepS = 1.5;
constexpr double kPickupAngular = 0.5; // rad/s (~30 deg/s): in use, for the way to the hands
// No controller listed by libossdk for that long (with the head tracked): the hands, auto switch or not. libossdk
// lists a controller while it is powered and paired; one with dead batteries leaves the list.
constexpr double kUnlistedS = 5.0;
// the switch's log lines in one SteamVR session, at most
constexpr int kSwitchLogs = 300;
// after the hands, a controller not tracked again yet stays connected for that long
constexpr double kBackS = 3.0;

void State::UpdateMode(double now)
{
	bool autoSwitch = true;
	if (!HandsSetting(now, &autoSwitch)) {
		if (wantHands) {
			wantHands = false;
			CLog("quest1: hands: setting off, controllers\n");
		}
		PublishWant(false);
		PublishMode("off");
		return;
	}
	const int request = HandsRequest(now);
	// the figures a decision was made on, for a worn test to explain itself (bounded)
	auto figures = [&](const char *what) {
		if (switchLogs >= kSwitchLogs)
			return;
		switchLogs++;
		char line[2][320];
		for (int h = 0; h < 2; h++) {
			const Hand &c = hands[h];
			int n = snprintf(line[h], sizeof(line[h]), "%s %s%s%s, rms %.3f mean %.3f rad/s, tilt %.2f deg%s, quiet %.1f s%s",
			                 h ? "right" : "left",
			                 c.ctrlAwake ? "awake" : c.unseenPowered ? "not seen yet"
			                 : c.sensedMoving ? "out of sight, moving" : c.putDown.Lay() ? "asleep" : "lost while it moved",
			                 c.touched ? ", touched: " : "", c.touchedWhat, c.still.rms, c.still.mean,
			                 c.still.wanderDeg, !c.still.known ? " (no window)" : c.still.moving ? " (in a hand)" : "",
			                 c.putDown.For(now), c.haveCtrlPos ? "" : ", no place");
			if (c.wmrActive && n > 0 && n < (int)sizeof(line[h]))
				snprintf(line[h] + n, sizeof(line[h]) - n,
				         "; WMR %s%s%s, rms %.3f mean %.3f, tilt %.2f deg%s, quiet %.1f s%s",
				         c.wmr.asleep ? "at rest" : "awake", c.wmr.what ? ", touched: " : "",
				         c.wmr.what ? c.wmr.what : "", c.wmr.still.rms, c.wmr.still.mean, c.wmr.still.wanderDeg,
				         !c.wmr.still.known ? " (no window)" : c.wmr.still.moving ? " (in a hand)" : "",
				         c.wmrPutDown.For(now), c.wmr.havePlace ? "" : ", no place");
		}
		CLog("quest1: hands: %s [%s | %s]%s\n", what, line[0], line[1],
		     switchLogs == kSwitchLogs ? " (no more of these lines)" : "");
	};
	auto toHands = [&](const char *why) {
		wantHands = true;
		wantChangedAt = now;
		manualHands = false;
		for (Hand &c : hands) {
			c.restPos = c.lastCtrlPos;
			// (a controller that left the list, dead batteries, may be anywhere)
			c.haveRest = c.haveCtrlPos && !(c.unlistedSince && now - c.unlistedSince > kUnlistedS);
			c.restSure = c.haveRest && c.putDown.Lay();
			c.nearAt = -10;
			c.everActive = false;
			c.eventsBaseSet = false;
			c.wmrRestPos = {c.wmr.place[0], c.wmr.place[1], c.wmr.place[2]};
			c.wmrHaveRest = c.wmrActive && c.wmr.havePlace;
			c.held.Reset();
			c.along.Reset();
			c.wmrAlong.Reset();
			c.holding = false;
		}
		figures(why);
	};
	auto toControllers = [&](int h, const char *why, bool holding = false) {
		wantHands = false;
		manualHands = false;
		wantChangedAt = now;
		CLog("quest1: hands: %s%s: controllers\n", h < 0 ? "" : h ? "right controller " : "left controller ", why);
		// a try in which no hand became a device: none again before a controller moves (user, 2026-12-02: a
		// controller held still went back and forth every second)
		if (autoSwitch && (holding || (!hands[0].everActive && !hands[1].everActive))) {
			handsArmed = false;
			CLog("quest1: hands: %s: waiting for a controller to move before trying again\n",
			     holding ? "a controller is held still" : "no hand was taken");
			if (holding)
				handsAgain.Held(now);
		}
		const bool taken = hands[0].everActive || hands[1].everActive;
		for (Hand &x : hands) {
			x.handActive = false;
			x.putDown.Reset();
			x.wmrPutDown.Reset();
			x.motion.Reset();
			x.backUntil = now + kBackS;
			x.backShown = ShowOnWayBack(x.haveFrozen, holding, taken, false);
			x.seenTracked = false; // shown once the cameras track it again
		}
	};
	// The Windows Mixed Reality controllers (wmr.cpp) take part as the Touch ones: put down (the firmware's rest, or
	// still) they let the hands come, a new press on one brings the controllers back, and one that connects too (wmr_mode.h). Until 2026-12-20 none could be connected for the hands to
	// come automatically, and from the quick menu they stayed, in 3DoF, while the hands came (user).
	const bool wmr = Quest1WmrConnected();
	auto wmrPressed = [&](const Hand &c) { return c.wmr.connected && c.wmr.what && !c.wmrWhatBefore; };
	// no controller at all (both unlisted for kUnlistedS): the hands, so the headset can still be used; once per loss.
	// A connected WMR controller counts as listed (WmrRearmsNoController).
	const bool listed = WmrRearmsNoController((hands[0].listedKnown && !hands[0].unlistedSince) ||
	                                              (hands[1].listedKnown && !hands[1].unlistedSince),
	                                          wmr);
	if (listed && !noControllerArmed) {
		noControllerArmed = true;
		CLog("quest1: hands: a controller is listed again\n");
	}
	bool unlisted = true;
	for (const Hand &c : hands)
		unlisted = unlisted && c.unlistedSince > 0 && now - c.unlistedSince > kUnlistedS;
	if (unlisted && noControllerArmed && !wantHands && !wmr && now - wantChangedAt > 1.0) {
		noControllerArmed = false;
		toHands("to the hands, no controller connected");
		handsArmed = true;
	}
	if (WmrBringsControllersBack(wantHands, wmr, wmrBefore))
		toControllers(-1, "a WMR controller connected");
	if (putOn.Step(now, worn) && autoSwitch && wantHands && !manualHands && listed) {
		toControllers(-1, "the headset is put on");
		handsArmed = true; // (after kPutOnS)
	}
	wmrBefore = wmr;
	// a press seen once: what is pressed now is the next update's "before"
	struct Before
	{
		Hand *h;
		~Before()
		{
			for (int k = 0; k < 2; k++)
				h[k].wmrWhatBefore = h[k].wmr.connected ? h[k].wmr.what : nullptr;
		}
	} before{hands};
	if (!autoSwitch) {
		// manual (2026-12-04, user): the quick menu's button switches either way; a press or a touch on a controller
		// also brings the controllers back (motion does not: a controller knocked on the table must not)
		if (!wantHands && request == 1) {
			toHands("to the hands, asked from the quick menu");
			manualHands = true;
			handsCooldownUntil = now + 3.0;
		} else if (wantHands && request == 2) {
			toControllers(-1, "asked from the quick menu");
		} else if (wantHands) {
			for (int h = 0; h < 2; h++)
				if (now >= handsCooldownUntil && (hands[h].touched || wmrPressed(hands[h]))) {
					toControllers(h, hands[h].touched ? hands[h].touchedWhat : hands[h].wmr.what);
					break;
				}
		}
		PublishWant(wantHands);
		PublishMode(wantHands ? "hands" : "controllers");
		return;
	}
	if (!wantHands) {
		bool quiet = true, idle = true; // idle: nothing on them and no big motion, whatever their windows say
		for (int h = 0; h < 2; h++) {
			Hand &c = hands[h];
			// (a Touch controller whose place the WMR one has is not in use: it does not count)
			const bool awake = (c.ctrlAwake || c.unseenPowered) && !c.replaced;
			const bool q = c.putDown.Step(now, c.touched && !c.replaced, awake, c.haveCtrlPos, c.still, kQuietS,
			                              kQuietAsleepS, c.sensedMoving);
			quiet = quiet && (c.replaced || q);
			idle = idle && (c.replaced || (!c.touched && c.angSpeed < kPickupAngular));
			// the WMR controller in use for this hand the same way (one put aside does not count)
			if (c.wmrActive) {
				// at rest and yet moving like a hand (its samples go on, 20 a second): a hand
				const bool awake = !c.wmr.asleep || c.wmr.still.moving;
				quiet = c.wmrPutDown.Step(now, c.wmr.what != nullptr, awake, c.wmr.havePlace, c.wmr.still, kQuietS,
				                          kQuietAsleepS) &&
				        quiet;
				idle = idle && !c.wmr.what && c.wmr.angSpeed < kPickupAngular;
			} else {
				c.wmrPutDown.Reset();
			}
			// a new motion, not the one that brought the controllers back (it goes on for a moment)
			if (!handsArmed && now - wantChangedAt > 1.5 &&
			    ((c.ctrlAwake && c.angSpeed > kPickupAngular) ||
			     (c.wmrActive && !c.wmr.asleep && c.wmr.angSpeed > kPickupAngular))) {
				handsArmed = true;
				handsAgain.Moved();
				CLog("quest1: hands: %s controller moved: the hands mode may be tried again\n", h ? "right" : "left");
			}
		}
		if (handsAgain.Due(now)) // (the hand may have left the controller since)
			handsArmed = true;
		// untouched and still enough to the eye, and the hands kept away by a controller's motion alone: said once each
		// time it starts, 10 s apart at least
		bool held = false;
		for (const Hand &c : hands)
			held = held || (!c.replaced && !c.touched && (c.ctrlAwake || c.unseenPowered) && c.still.known && c.still.moving) ||
			       (c.wmrActive && !c.wmr.what && c.wmr.still.known && c.wmr.still.moving);
		held = held && idle && !quiet && handsArmed;
		if (held && !heldSaid && now - heldSaidAt > 10) {
			heldSaidAt = now;
			figures("not to the hands: nothing touched, but a controller moves as in a hand");
		}
		heldSaid = held;
		quiet = quiet && handsArmed;
		// say why not, now and then, when the controllers lie still but something counts as touched (a sensor that
		// reads its own case, the table)
		static double whyAt = 0;
		if (!quiet && now - whyAt > 30 && switchLogs < kSwitchLogs / 2) { // the other half for the decisions
			whyAt = now;
			figures("not to the hands, controllers in use");
		}
		if (quiet && now - wantChangedAt > 1.0 && !putOn.Just(now))
			toHands("to the hands, controllers put down");
	} else {
		for (int h = 0; h < 2; h++) {
			Hand &c = hands[h];
			// a touch or a button, never a motion alone (user, 2026-12-23): a knock on the table is no use of a controller
			if (c.touched) {
				toControllers(h, c.touchedWhat);
				break;
			}
			if (wmrPressed(c)) {
				toControllers(h, c.wmr.what);
				break;
			}
			const bool taken = hands[0].everActive || hands[1].everActive;
			// a hand is seen beside a controller: that is why none is taken (a second: it is often lost around one, and as it moves)
			// Never when the hands were asked for by hand
			const bool there = !manualHands && now - std::max(hands[0].nearAt, hands[1].nearAt) < 1.0;
			const bool moved = c.along.Step(now, c.ctrlAwake, c.angSpeed, taken, there);
			if (c.wmrAlong.Step(now, c.wmr.connected && !c.wmr.asleep, c.wmr.angSpeed, taken, there) || moved) {
				toControllers(h, "moved, with a hand at it");
				break;
			}
			if (c.holding && !taken) {
				toControllers(-1, h ? "the right hand holds a controller" : "the left hand holds a controller", true);
				break;
			}
		}
	}
	PublishWant(wantHands);
	PublishMode(wantHands ? "hands" : "controllers");
}

//! The pointer of a tracked hand, not filtered: a ray from the shoulder through a point between the index knuckle and the thumb's base, which stay put
//! while the fingers pinch (it went through the fingertips' midpoint: every pinch moved it, user 2026-12-01)
static void HandRay(const q1hands::Frame &hf, const Xform &link, const XrPosef &headAtHand, bool left, Vec &from, Vec &dir)
{
	from = Rotate(link.r, {hf.pointerPoint[0], hf.pointerPoint[1], hf.pointerPoint[2]});
	from = {from.x + link.t.x, from.y + link.t.y, from.z + link.t.z};
	const Quat qhead{headAtHand.orientation.w, headAtHand.orientation.x, headAtHand.orientation.y, headAtHand.orientation.z};
	// the ray's pivot: the shoulder, a little low (worn, 2026-12-02: from 20 cm under the eyes the ray pointed
	// too low for a hand held at the chest)
	const Vec off = Rotate(YawOf(qhead), {left ? -0.16 : 0.16, -0.26, 0.05});
	dir = Normalize({from.x - headAtHand.position.x - off.x, from.y - headAtHand.position.y - off.y, from.z - headAtHand.position.z - off.z});
}

//! The pointer's frame: -Z along the ray, rolled level
static Xform RayFrame(const Vec &from, const Vec &dir)
{
	const Vec z{-dir.x, -dir.y, -dir.z};
	Vec x = Cross({0, 1, 0}, z);
	if (Dot(x, x) < 1e-6)
		x = {1, 0, 0};
	x = Normalize(x);
	return {FromBasis(x, Cross(z, x), z), from};
}

//! From the thumb's tip to a finger's (Meta's joints: 19 the thumb's, 20 to 23 the index to the little finger's), metres
static double ThumbTo(const q1hands::Frame &hf, int finger)
{
	double dd = 0;
	for (int k = 0; k < 3; k++)
		dd += (hf.joints[20 + finger][k] - hf.joints[19][k]) * (hf.joints[20 + finger][k] - hf.joints[19][k]);
	return sqrt(dd);
}

void State::UpdateHand(int h, double now, const XrPosef &headPose, bool headValid, bool headTracked)
{
	TouchController *d = dev[h];
	Hand &hd = hands[h];
	XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
	gi.subactionPath = hand[h];
	auto boolean = [&](Act a) -> float {
		gi.action = act[a];
		XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
		return XR_SUCCEEDED(cxrGetActionStateBoolean(xr.session, &gi, &s)) && s.isActive && s.currentState ? 1.f : 0.f;
	};
	auto scalar = [&](Act a) -> float {
		gi.action = act[a];
		XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT};
		return XR_SUCCEEDED(cxrGetActionStateFloat(xr.session, &gi, &s)) && s.isActive ? s.currentState : 0.f;
	};
	for (int c = 0; c < C_COUNT; c++) {
		d->forced[c] = now >= press[h][c].from && now < press[h][c].until;
		d->forcedValue[c] = press[h][c].value;
	}

	// the controller's own inputs, read once
	const float bSystem = boolean(ACT_SYSTEM), bPrimary = boolean(ACT_PRIMARY), tPrimary = boolean(ACT_PRIMARY_TOUCH),
	            bSecondary = boolean(ACT_SECONDARY), tSecondary = boolean(ACT_SECONDARY_TOUCH),
	            trigger0 = scalar(ACT_TRIGGER), tTrigger = boolean(ACT_TRIGGER_TOUCH), squeeze = scalar(ACT_SQUEEZE),
	            bStick = boolean(ACT_STICK_CLICK), tStick = boolean(ACT_STICK_TOUCH),
	            tThumbrest = boolean(ACT_THUMBREST_TOUCH);
	XrVector2f stick{0, 0};
	{
		gi.action = act[ACT_STICK];
		XrActionStateVector2f s{XR_TYPE_ACTION_STATE_VECTOR2F};
		if (XR_SUCCEEDED(cxrGetActionStateVector2f(xr.session, &gi, &s)) && s.isActive)
			stick = s.currentState;
	}
	hd.touchedWhat = bSystem > 0 ? "system button" : bPrimary > 0 || tPrimary > 0 ? (h ? "A" : "X")
	                 : bSecondary > 0 || tSecondary > 0 ? (h ? "B" : "Y")
	                 : trigger0 > 0.05f || tTrigger > 0 ? "trigger" : squeeze > 0.05f ? "grip"
	                 : bStick > 0 || tStick > 0 || stick.x * stick.x + stick.y * stick.y > 0.06f ? "thumbstick"
	                 : tThumbrest > 0 ? "thumb rest" : nullptr;
	hd.touched = hd.touchedWhat != nullptr;
	if (!hd.touched)
		hd.touchedWhat = "";

	// the controller's pose and motion, in either mode: picking it up in hands mode switches back
	XrSpaceVelocity vel{XR_TYPE_SPACE_VELOCITY};
	XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
	loc.next = &vel;
	const bool valid = XR_SUCCEEDED(cxrLocateSpace(grip[h], xr.local, xr.now(), &loc)) &&
	                   (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) &&
	                   now >= movingUntil[h]; // (a bench's moving hand, whatever a controller that lies about says)
	// The controller Meta's service has for this hand may be the one we make up for a WMR controller (q1vtouch_model.h): never a
	// Touch controller of the user's, neither here nor for the few updates it stays after it went.
	const int64_t nowNs = MonoNs();
	const q1vthal_shm *hal = HalSaid(now);
	const int whose = TrackedOurs(h, now);
	const bool made = whose > 0 || (whose < 0 && q1vthal_shown(hal, h, nowNs));
	const bool seen = valid && !made;
	hd.ctrlAwake = seen;
	hd.angSpeed = 0;
	if (seen && (vel.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT)) {
		const XrVector3f &w = vel.angularVelocity;
		hd.angSpeed = sqrt(w.x * w.x + w.y * w.y + w.z * w.z);
		// and over the last seconds, with its tilt (yaw does not move it): put down, or in a hand (hand_hold.h)
		const XrQuaternionf &q = loc.pose.orientation;
		const Vec up = Rotate(Conj(Quat{q.w, q.x, q.y, q.z}), {0, 1, 0});
		const double rate[3] = {w.x, w.y, w.z}, tilt[3] = {up.x, up.y, up.z};
		hd.motion.Add(now, rate, tilt);
	}

	// Meta's hand tracking (hands.cpp, q1handsd). The head at the hand sample's time puts the hand into the OpenXR
	// local space, whatever that space's origin is.
	q1hands::Frame hf;
	const bool handRead = q1hands::Read(h, &hf);
	if (handRead && hf.valid)
		systemHands = hf.handsMode;
	const int halReal = q1vthal_real(hal, h, nowNs);
	const bool touchThere = RealTouchListed(hf.controllerConnected, whose > 0 || q1vthal_ours(hal, h, nowNs), halReal);
	// A controller Meta's cameras have not seen since SteamVR started has no pose in OpenXR (q1trackd, liveness), so it
	// read as asleep, and one held still went to the hands after 1.5 s. libossdk still says how fast it turns.
	hd.unseenPowered = !seen && !hd.haveCtrlPos && handRead && hf.valid && touchThere && !made &&
	                   hf.controllerAngVel >= 0;
	if (hd.unseenPowered) {
		const double rate[3] = {hf.controllerAngVel, 0, 0};
		hd.motion.Add(now, rate, nullptr);
	}
	hd.still = hd.motion.At(now);
	// one that the cameras have seen and lost: libossdk may still hear it, in a hand out of their sight (hand_hold.h). By its
	// tremor alone: a rate that stopped at some value says nothing.
	if (!seen && hd.haveCtrlPos && handRead && hf.valid && touchThere && !made && hf.controllerAngVel >= 0) {
		const double rate[3] = {hf.controllerAngVel, 0, 0};
		hd.motion.Add(now, rate, nullptr);
		hd.still = hd.motion.At(now);
		hd.sensedMoving = hd.still.rms > kNoTiltRms;
	} else {
		hd.sensedMoving = false;
	}
	hd.listedKnown = handRead && hf.valid && hf.headValid;
	if (!hd.listedKnown || touchThere)
		hd.unlistedSince = 0;
	else if (!hd.unlistedSince)
		hd.unlistedSince = now;
	// for a WMR controller's place, below
	hd.listed = hd.touchListed.Step(now, handRead, hf.valid, hd.listedKnown, touchThere, halReal == 0, now - hd.lastValid, kUnlistedS);
	const bool handSeen = handRead && hf.tracked && hf.headValid && headValid;
	const bool handsMode = wantHands; // what we asked for: the controllers lie still
	bool ossdkPress = false;          // a press or a touch on this Touch controller asleep in the hands mode
	// In hands mode trackingservice puts the controllers to sleep, and OpenXR then reports them disconnected with
	// nothing pressed (q1trackd drops a controller without a pose): a press or a pick-up shows only in libossdk,
	// which q1handsd reads directly (worn, 2026-12-02: nothing brought the controllers back, not even a button).
	if (handsMode && handRead && hf.valid) {
		if (!hd.eventsBaseSet || now < handsCooldownUntil) { // the cooldown's uses do not count
			hd.eventsBase = hf.controllerEvents;
			hd.eventsBaseSet = true;
		} else if (hf.controllerEvents != hd.eventsBase && !hd.touched) {
			hd.touched = true;
			hd.touchedWhat = "pressed or touched (libossdk)";
			ossdkPress = true;
		}
		if (hf.controllerAngVel > hd.angSpeed) {
			hd.ctrlAwake = true;
			hd.angSpeed = hf.controllerAngVel;
		}
	}
	// The WMR controller of this hand (wmr_mode.h): it takes the Touch controller's place when the other hand has a
	// controller already, else SteamVR's other hand. With both of this hand there, the one last pressed is in use
	// (WmrHotswap, user 2026-12-20); the other one is put aside: the Touch one muted and no device, the WMR one no device,
	// its LEDs at their lowest. In the hands mode both are put aside: the hand is this device (user, 2026-12-20: the WMR
	// controllers stayed, in 3DoF, while the hands came).
	const bool wmrHere = Quest1WmrRead(h, hd.wmr), wmrThere = Quest1WmrConnected(!h);
	auto sim = [&](Comp c, float atLeast) { return d->forced[c] && d->forcedValue[c] >= atLeast; }; // simulated presses
	const bool touchButton = bSystem > 0 || bPrimary > 0 || bSecondary > 0 || trigger0 >= 0.5f || squeeze >= 0.5f ||
	                         bStick > 0 || ossdkPress || q1vthal_down(hal, h, nowNs) || sim(C_SYSTEM_CLICK, 0.5f) || sim(C_PRIMARY_CLICK, 0.5f) ||
	                         sim(C_SECONDARY_CLICK, 0.5f) || sim(C_STICK_CLICK, 0.5f) || sim(C_TRIGGER_VALUE, 0.5f) ||
	                         sim(C_GRIP_VALUE, 0.5f);
	const bool wmrInUse = hd.hot.Step(now, hd.listed, wmrHere, touchButton, hd.wmr.button);
	const bool shared = WmrReplacesTouch(wmrHere, hd.listed, hands[!h].listed, wmrThere);
	if (hd.hot.Switched())
		CLog("quest1: %s hand: the %s controller is in use (pressed)\n", d->left ? "left" : "right",
		     wmrInUse ? "WMR" : "Touch");
	const bool replaced = shared && wmrInUse && !handsMode;
	hd.wmrActive = wmrHere && (!shared || wmrInUse);
	Quest1WmrSetIgnored(h, wmrHere && (handsMode || !hd.wmrActive));
	Quest1WmrSetOtherHand(h, WmrTakesOtherHand(wmrHere, hd.listed, hands[!h].listed, wmrThere));
	if (replaced != hd.replaced)
		CLog("quest1: %s controller %s\n", d->left ? "left" : "right", replaced ? "replaced by the WMR one" : "back");
	hd.replaced = replaced;
	// the Touch controller taken by a press: that press is not the game's (WmrHotswap::Swallow)
	d->muted = replaced || (made && !handsMode) || (shared && !wmrInUse && hd.hot.Swallow());
	Quest1WmrSetReplaces(h, replaced);
	if (!hd.wmrActive)
		hd.wmrHaveRest = false;

	XrPosef headAtHand = headPose;
	Quat qx; // OpenXR local space from libossdk's tracking space
	Vec tx;
	Vec palmC, palmN;
	if (handSeen) {
		// Both are world spaces, so the link between them is fixed: it comes from the two heads at one same instant,
		// q1handsd's read of libossdk's head (update_ns) and OpenXR's head at that time. Worn, 2026-12-04: with the
		// hand still and the head turning, the drawn hand moved and came back: since the state is read raw (q1handsd.c,
		// get_hands) the hand sample is older than q1handsd's read of the head, and OpenXR's head was taken at the
		// sample's time, so the link turned with the head between the two. The link is also smoothed (it only changes
		// when a space is recentred: a jump over 3 cm or 2 degrees is taken at once).
		XrSpaceLocation hl{XR_TYPE_SPACE_LOCATION};
		XrPosef headLink = headPose;
		if (XR_SUCCEEDED(cxrLocateSpace(view, xr.local, xr.now() + (hf.headNs - MonoNs()), &hl)) &&
		    (hl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
			headLink = hl.pose;
		if (XR_SUCCEEDED(cxrLocateSpace(view, xr.local, xr.now() + (hf.sampleNs - MonoNs()), &hl)) &&
		    (hl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
			headAtHand = hl.pose; // where the user looked when the cameras saw the hand
		Quat qhx{headLink.orientation.w, headLink.orientation.x, headLink.orientation.y, headLink.orientation.z};
		Quat qho{hf.headRot[0], hf.headRot[1], hf.headRot[2], hf.headRot[3]};
		Quat lq = Mul(qhx, Conj(qho));
		Vec rho = Rotate(lq, {hf.headPos[0], hf.headPos[1], hf.headPos[2]});
		Vec lt{headLink.position.x - rho.x, headLink.position.y - rho.y, headLink.position.z - rho.z};
		if (lq.w < 0)
			lq = {-lq.w, -lq.x, -lq.y, -lq.z};
		Quat dl = Mul(lq, Conj(linkQ));
		if (dl.w < 0)
			dl = {-dl.w, -dl.x, -dl.y, -dl.z};
		const double dAng = 2 * acos(std::min(1.0, dl.w)) * 180 / M_PI;
		const Vec dT{lt.x - linkT.x, lt.y - linkT.y, lt.z - linkT.z};
		if (!haveLink || dAng > 2.0 || Dot(dT, dT) > 0.03 * 0.03) {
			if (haveLink)
				CLog("quest1: hands: link to Meta's space jumped %.1f deg, %.0f mm\n", dAng, sqrt(Dot(dT, dT)) * 1000);
			linkQ = lq;
			linkT = lt;
			haveLink = true;
		} else { // ~0.15 s at 90 updates a second
			const double a = 0.07;
			Quat q = linkQ;
			if (q.w * lq.w + q.x * lq.x + q.y * lq.y + q.z * lq.z < 0)
				lq = {-lq.w, -lq.x, -lq.y, -lq.z};
			q = {q.w + a * (lq.w - q.w), q.x + a * (lq.x - q.x), q.y + a * (lq.y - q.y), q.z + a * (lq.z - q.z)};
			const double n = sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
			linkQ = {q.w / n, q.x / n, q.y / n, q.z / n};
			linkT = {linkT.x + a * dT.x, linkT.y + a * dT.y, linkT.z + a * dT.z};
		}
		linkSpreadDeg = std::max(linkSpreadDeg, dAng);
		linkSpreadM = std::max(linkSpreadM, sqrt(Dot(dT, dT)));
		if (now - linkLogAt > 5) {
			if (linkLogAt > 0)
				CLog("quest1: hands: link to Meta's space, raw spread over 5 s: %.2f deg, %.1f mm\n", linkSpreadDeg,
				     linkSpreadM * 1000);
			linkLogAt = now;
			linkSpreadDeg = linkSpreadM = 0;
		}
		qx = linkQ;
		tx = linkT;
		palmN = Rotate(qx, {hf.palmNormal[0], hf.palmNormal[1], hf.palmNormal[2]});
		palmC = Rotate(qx, {hf.palmCenter[0], hf.palmCenter[1], hf.palmCenter[2]});
		palmC = {palmC.x + tx.x, palmC.y + tx.y, palmC.z + tx.z};
	}
	// A hand becomes this device the first time it is seen in front of the user (within 65 degrees of the view, 15 cm
	// out at least) and away from where both controllers were put down (MayTake): a hand still holding a controller, or
	// resting beside one, does not take over. It stays the device while tracked; lost for 0.3 s it must qualify again.
	double toController = 1e3; // the palm to the nearest place where a controller was put down
	double toLying = 1e3;      // ... of those known to be there
	if (handSeen)
		for (const Hand &c : hands)
			for (int k = 0; k < 2; k++) { // the Touch one, the WMR one
				if (!(k ? c.wmrHaveRest : c.haveRest))
					continue;
				const Vec &r = k ? c.wmrRestPos : c.restPos;
				const Vec dv{palmC.x - r.x, palmC.y - r.y, palmC.z - r.z};
				const double m = sqrt(Dot(dv, dv));
				toController = std::min(toController, m);
				if (k || c.restSure)
					toLying = std::min(toLying, m);
			}
	hd.holding = hd.held.Step(now, handsMode && handSeen, hd.handActive, toController);
	if (handsMode && handSeen && !hd.handActive) {
		Quat qh{headAtHand.orientation.w, headAtHand.orientation.x, headAtHand.orientation.y, headAtHand.orientation.z};
		Vec rel = Rotate(Conj(qh), {palmC.x - headAtHand.position.x, palmC.y - headAtHand.position.y,
		                            palmC.z - headAtHand.position.z});
		double dist = sqrt(Dot(rel, rel));
		bool front = rel.z < -0.15 && dist > 0 && -rel.z / dist > cos(65 * M_PI / 180);
		if (toLying <= kNearControllerM)
			hd.nearAt = now;
		const bool inUse = manualHands || hands[0].everActive || hands[1].everActive;
		const bool otherNear = now - hands[!h].nearAt < 0.5;
		const bool away = MayTake(toController, toLying, otherNear, inUse);
		if (!(front && away)) {
			static double whyAt[2];
			if (now - whyAt[h] > 2) {
				whyAt[h] = now;
				CLog("quest1: hands: %s hand seen, not taken: %s (head frame %.2f %.2f %.2f m)\n", d->left ? "left" : "right",
				     !front ? "not in front of the user" : toController <= kAtControllerM ? "where a controller was put down"
				     : toLying <= kNearControllerM ? "beside a controller" : "the other hand is beside a controller",
				     rel.x, rel.y, rel.z);
			}
		}
		if (front && away) {
			hd.handActive = true;
			hd.everActive = true;
			hd.pinchDown = false;
			hd.pinchKind = PK_NONE;
			hd.pinchFlipAt = 0;
			hd.ptrPos = OneEuro();
			hd.ptrDir = OneEuro();
			hd.scroll.Reset();
			hd.heldRay.Reset();
			hd.lastSampleNs = 0;
			hd.draw.Reset();
			CLog("quest1: %s hand tracked: the hand is the device\n", d->left ? "left" : "right");
		}
	}
	if (handSeen && hd.handActive)
		hd.handSeenAt = now;
	if (hd.handActive && (!handsMode || now - hd.handSeenAt > 0.3)) {
		hd.handActive = false;
		hd.haveHandVel = false;
		hd.scroll.Reset();
		hd.heldRay.Reset();
		hd.handVel = hd.handAngVel = Vec{};
		hd.lastHandT = 0;
		hd.draw.Reset();
		hd.pinchDown = false;
		hd.pinchKind = PK_NONE;
		CLog("quest1: %s hand lost\n", d->left ? "left" : "right");
	}
	const bool useHand = hd.handActive && handSeen;
	// Hands mode, this hand not seen: until a hand has been, the controller shows where it was put down (its pose is only
	// predicted from its IMU now); after, nothing, as Meta's OS. A hand out of sight is not a controller taken up: a game that
	// asks what the hand holds hears that nothing changed (worn, 2026-12-27: Hand Physics Lab went over to its controllers
	// each time both hands were lost)
	const bool frozen = handsMode && ShowPutDown(hd.haveFrozen, hands[0].everActive, hands[1].everActive, manualHands);
	const bool onHand = FreeHandIsDevice(handsMode, frozen);
	if (onHand) { // from here on `d` is the device in use, the other one is away
		freeHand[h]->muted = d->muted;
		memcpy(freeHand[h]->forced, d->forced, sizeof(d->forced));
		memcpy(freeHand[h]->forcedValue, d->forcedValue, sizeof(d->forcedValue));
		d = freeHand[h];
	}
	(onHand ? dev[h] : freeHand[h])->Park();

	// gestures, debounced (user, 2026-12-01: one pinch gave a double click): the thumb and the index finger pinched
	// (under 22 mm, apart again over 28 mm) for 20 ms, released for 30 ms, so a pinch's jitter makes one click. With
	// the palm facing the user for 0.2 s it presses the floating button (the system button: Meta's Menu on the left,
	// Oculus on the right); otherwise it is a trigger click, in the dashboard only. A deliberate double pinch must
	// stay a double click: worn, 2026-12-02, a 0.6 s pause between presses made it impossible; worn, 2026-12-04, still
	// nearly impossible with a release at 34 mm held 60 ms (two hand samples): in a quick double pinch the fingers
	// open less than that, so the two pinches made one. The distances are between the tips' joints (bone ends, not
	// skin: touching tips read ~15-20 mm). Each system pinch is logged (length, closest, how far the fingers opened
	// before it, time since the last one) to tune this from a worn test.
	float gestureSystem = 0, gestureTrigger = 0;
	if (useHand) {
		Vec toHead = Normalize({headAtHand.position.x - palmC.x, headAtHand.position.y - palmC.y,
		                        headAtHand.position.z - palmC.z});
		// The palm faces the user when its normal points at the head within 30 degrees, and stops within 40 (worn,
		// 2026-12-04: with 53 / 69 degrees, barely turning the hand sideways gave the Menu/Oculus button); the button's
		// pinch also needs 0.2 s of facing (below). The angle is logged with each system pinch.
		hd.palmAngle = acos(std::max(-1.0, std::min(1.0, Dot(palmN, toHead)))) * 180 / M_PI;
		bool facing = hd.palmAngle < (hd.palmFacing ? 40.0 : 30.0);
		if (facing && !hd.palmFacing)
			hd.facingSince = now;
		hd.palmFacing = facing;
		if (hd.pinchDown)
			hd.pinchClosest = std::min(hd.pinchClosest, hf.pinchDist);
		else
			hd.pinchWidest = std::max(hd.pinchWidest, hf.pinchDist);
		bool raw = hf.pinchDist < (hd.pinchDown ? 0.028 : 0.022);
		if (raw == hd.pinchDown) {
			hd.pinchFlipAt = 0;
		} else if (!hd.pinchFlipAt) {
			hd.pinchFlipAt = now;
		} else if (now - hd.pinchFlipAt >= (raw ? 0.02 : 0.03)) {
			hd.pinchDown = raw;
			hd.pinchFlipAt = 0;
			const double since = now - hd.pinchChangedAt;
			hd.pinchChangedAt = now;
			if (raw) {
				// the second pinch of a double click (within 0.6 s of the first's release) needs only the palm within
				// 60 degrees, no new dwell: worn, 2026-12-04, the pinches were all seen (pairs 0.18-0.31 s apart) but
				// a double click still failed now and then, with the palm drifting to 21-27 degrees during the pairs:
				// a moment past 40 degrees restarted the 0.2 s of facing and the second pinch was nothing
				const bool second = now - hd.systemUpAt < 0.6 && hd.palmAngle < 60;
				if ((hd.palmFacing && now - hd.facingSince > 0.2 && now - hd.systemUpAt > 0.05) || second)
					hd.pinchKind = PK_SYSTEM;
				else if (!hd.palmFacing && dashboard && now - hd.triggerUpAt > 0.05)
					hd.pinchKind = PK_TRIGGER;
				else
					hd.pinchKind = PK_NONE;
				// one that stops the page a middle pinch has set going, or comes while that pinch moves it, is no press
				if (hd.scroll.TakesIndexPinch(hd.pinchKind == PK_SYSTEM))
					hd.pinchKind = PK_NONE;
				if (hd.pinchKind == PK_TRIGGER)
					hands[!h].scroll.StopGlide();
				if (hd.pinchKind == PK_SYSTEM)
					CLog("quest1: hands: %s system pinch (palm %.0f deg from the head, facing %.2f s; open %.0f mm for "
					     "%.0f ms before, last press %.2f s ago)\n",
					     d->left ? "left" : "right", hd.palmAngle, now - hd.facingSince, hd.pinchWidest * 1000,
					     since * 1000, now - hd.systemDownAt);
				else if (hd.palmAngle < 60 || now - hd.systemUpAt < 1.0)
					CLog("quest1: hands: %s pinch not taken as the button (palm %.0f deg, %s %.2f s, last button "
					     "release %.2f s ago)\n", d->left ? "left" : "right", hd.palmAngle,
					     hd.palmFacing ? "facing for" : "not facing", hd.palmFacing ? now - hd.facingSince : 0.0,
					     now - hd.systemUpAt);
				if (hd.pinchKind == PK_SYSTEM)
					hd.systemDownAt = now;
				hd.pinchClosest = hf.pinchDist;
			} else {
				if (hd.pinchKind == PK_SYSTEM) {
					hd.systemUpAt = now;
					CLog("quest1: hands: %s system pinch released after %.0f ms (closest %.0f mm)\n",
					     d->left ? "left" : "right", since * 1000, hd.pinchClosest * 1000);
				} else if (hd.pinchKind == PK_TRIGGER) {
					hd.triggerUpAt = now;
				}
				hd.pinchKind = PK_NONE;
				hd.pinchWidest = hf.pinchDist;
			}
		}
	} else if (!hd.handActive) {
		hd.pinchDown = hd.palmFacing = false;
		hd.pinchKind = PK_NONE;
	}
	// held through a short loss of the hand (under 0.3 s, handActive): a pinch must not let go of the button and press
	// it again when a sample or two is missing
	if (hd.handActive) {
		gestureSystem = hd.pinchDown && hd.pinchKind == PK_SYSTEM ? 1.f : 0.f;
		gestureTrigger = hd.pinchDown && hd.pinchKind == PK_TRIGGER ? 1.f : 0.f;
	}
	// The middle finger's pinch, moved up or down, scrolls the menus: the free hand's stick, which SteamVR scrolls every one of them by (hand_scroll.h).
	// With the dashboard open only, as the trigger's pinch above: a game never has it.
	HandScroll::Sample pinch, *newPinch = nullptr;
	if (useHand && hf.sampleNs != hd.lastSampleNs) {
		Vec from, dir;
		HandRay(hf, {qx, tx}, headAtHand, d->left, from, dir);
		pinch = {ThumbTo(hf, 1), hf.pinchDist, std::min(ThumbTo(hf, 2), ThumbTo(hf, 3)), asin(std::max(-1.0, std::min(1.0, dir.y)))};
		newPinch = &pinch;
	}
	const float gestureStick = (float)hd.scroll.Step(now, newPinch, hd.handActive && dashboard, !hd.palmFacing, hd.pinchDown);
	HandScroll::Drag drag;
	if (hd.scroll.Ended(&drag))
		CLog("quest1: hands: %s middle pinch: %.2f s, closest %.0f mm (index %.0f), moved %.0f deg, stick up to %.2f, %s\n", d->left ? "left" : "right",
		     drag.lasted, drag.closest * 1000, drag.indexNearest * 1000, drag.degrees, drag.most, drag.why);
	// each hand's own button (left Menu, right Oculus) is its "system": both are bound in our dashboard bindings
	float system = ControlOf(onHand, bSystem, gestureSystem);
	if (system > 0 && !hd.systemWasDown)
		hd.systemIgnored = now < hd.movingUntil && IgnoreSystemWhileMoving(now);
	hd.systemWasDown = system > 0;
	if (system == 0)
		hd.systemIgnored = false;
	else if (hd.systemIgnored)
		system = 0;
	// the left button is a running Quest game's (the pinch too); the right Oculus button stays the system's
	const bool toGame = d->left && hd.menu.ToGame(system > 0, questGame);
	d->Set(C_SYSTEM_CLICK, toGame ? 0.f : system);
	if (d->left)
		d->Set(C_MENU_CLICK, toGame ? 1.f : 0.f);
	auto set = [&](Comp c, float controller, float gesture = 0) { d->Set(c, ControlOf(onHand, controller, gesture)); };
	set(C_PRIMARY_CLICK, bPrimary);
	set(C_PRIMARY_TOUCH, tPrimary);
	set(C_SECONDARY_CLICK, bSecondary);
	set(C_SECONDARY_TOUCH, tSecondary);
	set(C_TRIGGER_VALUE, trigger0, gestureTrigger);
	set(C_TRIGGER_TOUCH, tTrigger, gestureTrigger);
	set(C_GRIP_VALUE, squeeze);
	set(C_GRIP_TOUCH, squeeze > 0.05f ? 1.f : 0.f); // no capacitive sensor on the grip
	set(C_STICK_X, stick.x);
	set(C_STICK_Y, stick.y, gestureStick);
	set(C_STICK_CLICK, bStick);
	set(C_STICK_TOUCH, tStick);
	set(C_THUMBREST_TOUCH, tThumbrest);

	// The tracked hand. The device (the raw pose) is a Touch controller held by the hand: its openxr_grip on the
	// hand's grip pose, so games that draw or hold things at the controller's poses put them in the hand. The driver
	// pose is the wrist and the raw pose's offset from it is fixed per sample; the skeleton's root is the wrist in the
	// raw frame. The pointer (the dashboard's laser, OpenXR's aim) is its own pose component. 2026-12-04: the raw pose
	// was the pointer itself (on the ray from the shoulder, rolled level), and SteamVR still placed the Touch render
	// model's components on it, so the virtual controller sat at the knuckles along the ray (docs/hand-tracking.md 13).
	// Everything but the pose itself is done once per hand sample (~30 a second; the loop runs at 90 Hz).
	const Quest1BatteryDevice battery = d->left ? Quest1Battery_Left : Quest1Battery_Right;
	if (useHand) {
		Quest1BatteryHand(battery, true);
		Quat qs = Mul(qx, Quat{hf.rot[0], hf.rot[1], hf.rot[2], hf.rot[3]});
		Vec pw = Rotate(qx, {hf.pos[0], hf.pos[1], hf.pos[2]});
		pw = {pw.x + tx.x, pw.y + tx.y, pw.z + tx.z};
		if (hf.sampleNs != hd.lastSampleNs) {
			double dts = hd.lastSampleNs ? (hf.sampleNs - hd.lastSampleNs) * 1e-9 : 0;
			hd.lastSampleNs = hf.sampleNs;
			// The pointer (HandRay): origin and direction are one-euro filtered per hand sample, nearly frozen from a
			// pinch's first sign to 0.25 s after it changed, so a click lands where the ray pointed.
			Vec pp, dir;
			HandRay(hf, {qx, tx}, headAtHand, d->left, pp, dir);
			bool steady = hd.pinchFlipAt > 0 || now - hd.pinchChangedAt < 0.25;
			hd.ptrPosF = hd.ptrPos.Step(pp, dts, steady ? 0.3 : 1.5, steady ? 0.5 : 4.0);
			hd.ptrDirF = Normalize(hd.ptrDir.Step(dir, dts, steady ? 0.15 : 0.8, steady ? 0.2 : 1.5));

			// the held controller: raw = grip * inverse(openxr_grip in raw)
			Xform grip{Mul(qx, Quat{hf.gripRot[0], hf.gripRot[1], hf.gripRot[2], hf.gripRot[3]}),
			           Rotate(qx, {hf.gripPos[0], hf.gripPos[1], hf.gripPos[2]})};
			grip.t = {grip.t.x + tx.x, grip.t.y + tx.y, grip.t.z + tx.z};
			const Xform wrist{qs, pw};
			const Xform raw = Compose(grip, Inverse(ModelPose(PC_XGRIP, d->left)));
			hd.handDfh = Compose(Inverse(wrist), raw);

			// the pointer's frame (-Z along the ray, rolled level) in the raw frame
			const Xform tipInRaw = Compose(Inverse(raw), RayFrame(hd.ptrPosF, hd.ptrDirF));
			if (!hd.heldRay.Away() && !hd.scroll.Moving()) // (else below, held)
				d->HandPointer(tipInRaw);

			// Steam Link VR's hand message: the thumb's tip on the middle, ring or little finger's (Meta's joints 19 and
			// 21-23), pinched under 22 mm and apart again over 28 mm as the index pinch above; the system pinch
			for (int f = 0; f < 3; f++) {
				const uint32_t bit = 1u << (1 + f);
				if (ThumbTo(hf, 1 + f) < ((hd.linkPinch & bit) ? 0.028 : 0.022))
					hd.linkPinch |= bit;
				else
					hd.linkPinch &= ~bit;
			}
			hd.linkTip = tipInRaw;

			// the skeleton and the mesh: drawn below, between two samples as the wrist; the first sample as it is
			if (hd.draw.n < 1) {
				const Xform root = Inverse(hd.handDfh);
				vr::VRBoneTransform_t bones[q1hands::kBones];
				memcpy(bones, hf.bones, sizeof(bones));
				SetRootBone(bones[0], root);
				d->UpdateSkeleton(bones);
				PublishViz(h, &hf, &hd, root.r, root.t);
				PublishLink(h, bones, hd.linkTip, ModelPose(PC_XGRIP, d->left), LinkBits(hd),
				            (uint32_t)(hf.sampleNs / 1000));
			}

			// velocities from the samples' own times (a sample is tens of ms old: SteamVR predicts it to the
			// display time with them); the wrist's turn too since the state is read raw (q1handsd.c, get_hands)
			double ts = hf.sampleNs * 1e-9;
			if (hd.lastHandT > 0 && ts > hd.lastHandT + 1e-4) {
				double dtm = ts - hd.lastHandT;
				Vec v{(pw.x - hd.lastHandPos.x) / dtm, (pw.y - hd.lastHandPos.y) / dtm, (pw.z - hd.lastHandPos.z) / dtm};
				Quat dr = Mul(qs, Conj(hd.lastHandRot)); // world-frame turn since the last sample
				if (dr.w < 0)
					dr = {-dr.w, -dr.x, -dr.y, -dr.z};
				double sn = sqrt(dr.x * dr.x + dr.y * dr.y + dr.z * dr.z), ang = 2 * atan2(sn, dr.w);
				Vec wv = sn > 1e-9 ? Vec{dr.x / sn * ang / dtm, dr.y / sn * ang / dtm, dr.z / sn * ang / dtm} : Vec{};
				if (Dot(wv, wv) > 15.0 * 15.0) // a tracking jump, not a turn
					wv = {};
				double a = hd.haveHandVel ? 0.35 : 1.0;
				hd.handVel = {hd.handVel.x + a * (v.x - hd.handVel.x), hd.handVel.y + a * (v.y - hd.handVel.y),
				              hd.handVel.z + a * (v.z - hd.handVel.z)};
				hd.handAngVel = {hd.handAngVel.x + a * (wv.x - hd.handAngVel.x),
				                 hd.handAngVel.y + a * (wv.y - hd.handAngVel.y),
				                 hd.handAngVel.z + a * (wv.z - hd.handAngVel.z)};
				hd.haveHandVel = true;
			}
			if (ts > hd.lastHandT + 1e-4) {
				hd.lastHandPos = pw;
				hd.lastHandRot = qs;
				hd.lastHandT = ts;
				Vec tips[5]; // Meta's joints 19 (thumb) to 23
				for (int f = 0; f < 5; f++)
					tips[f] = {hf.joints[19 + f][0], hf.joints[19 + f][1], hf.joints[19 + f][2]};
				Hand::Fingers &ns = hd.draw.Add(ts, now, pw, qs, tips);
				ns.dfh = hd.handDfh;
				memcpy(ns.bones, hf.bones, sizeof(ns.bones));
				for (int j = 0; j < 24; j++)
					for (int c = 0; c < 3; c++)
						ns.joints[j][c] = (float)hf.joints[j][c];
				memcpy(ns.skin, hf.skin, sizeof(ns.skin));
				for (int c = 0; c < 3; c++)
					ns.palmDev[c] = (float)hf.palmDev[c];
			}
		}

		Vec po = pw, vo = hd.handVel, wo = hd.handAngVel;
		Quat qo = qs;
		Xform dfhI = hd.handDfh;
		HandDraw<Hand::Fingers>::Drawn dr;
		const bool drawn = hd.draw.At(now, dr); // false with the first sample alone
		if (drawn) {
			po = dr.p, qo = dr.q, vo = dr.v, wo = dr.w;
			// The fingers, at every update as the wrist (2026-12-08): changed only with each sample, 20-30 a second, they
			// moved in steps while the wrist moved smoothly (worn: "the hand moves are fluid, not the fingers"), and the
			// mesh was drawn with the newest fingers on a wrist ~100 ms older. Everything is the samples' weighted sum, the
			// rotations normalized after it (a sample's step is a few degrees).
			{
				static q1hands::Frame vf[2]; // the update thread's only (UpdateHand)
				q1hands::Frame &fi = vf[h];
				memset(fi.joints, 0, sizeof(fi.joints));
				memset(fi.skin, 0, sizeof(fi.skin));
				memset(fi.palmDev, 0, sizeof(fi.palmDev));
				vr::VRBoneTransform_t bones[q1hands::kBones] = {};
				QuatSum turn[q1hands::kBones], dfhR;
				Vec dfhT;
				dr.Each([&](const Hand::Fingers &x, double w) {
					const float g = (float)w;
					dfhR.Add(x.dfh.r, w);
					dfhT = {dfhT.x + w * x.dfh.t.x, dfhT.y + w * x.dfh.t.y, dfhT.z + w * x.dfh.t.z};
					for (int j = 0; j < q1hands::kBones; j++) {
						for (int c = 0; c < 4; c++)
							bones[j].position.v[c] += g * x.bones[j].position.v[c];
						const vr::HmdQuaternionf_t &q = x.bones[j].orientation;
						turn[j].Add({q.w, q.x, q.y, q.z}, w);
					}
					for (int j = 0; j < 24; j++) {
						for (int c = 0; c < 3; c++)
							fi.joints[j][c] += w * x.joints[j][c];
						for (int c = 0; c < 12; c++)
							fi.skin[j][c] += g * x.skin[j][c];
					}
					for (int c = 0; c < 3; c++)
						fi.palmDev[c] += w * x.palmDev[c];
				});
				dfhI = {dfhR.Get(), dfhT};
				const Xform root = Inverse(dfhI);
				for (int j = 0; j < q1hands::kBones; j++) {
					const Quat q = turn[j].Get();
					bones[j].orientation = {(float)q.w, (float)q.x, (float)q.y, (float)q.z};
				}
				SetRootBone(bones[0], root);
				d->UpdateSkeleton(bones);
				// Steam Link VR's hand message: the same bones as SteamVR's skeleton (the PC draws them on the pose
				// of this device it gets with them)
				PublishLink(h, bones, hd.linkTip, ModelPose(PC_XGRIP, d->left), LinkBits(hd), (uint32_t)(now * 1e6));
				fi.sampleNs = (int64_t)(now * 1e9); // a new picture for q1handviz at each update
				PublishViz(h, &fi, &hd, root.r, root.t);
			}
			if (now - hd.drawLogAt > 10) {
				hd.drawLogAt = now;
				CLog("quest1: hands: %s drawn %.0f ms behind, its fingers %.0f (samples %.0f ms old when first seen)\n",
				     d->left ? "left" : "right", hd.draw.wrist.delay * 1e3, hd.draw.finger.delay * 1e3, hd.draw.age * 1e3);
			}
		}
		// While the page moves the laser stays where it was in the room, whatever the hand does: its place in the hand is set anew at each update, and
		// SteamVR is given no velocity to carry the hand, and the laser with it, on to the time of the picture
		if (hd.scroll.Moving() || hd.heldRay.Away()) {
			const Xform hand = Compose({qo, po}, dfhI), tip = Compose(hand, hd.linkTip);
			Vec from = tip.t, dir = Rotate(tip.r, {0, 0, -1});
			if (hd.heldRay.Step(now, hd.scroll.Moving(), from, dir)) {
				d->HandPointer(Compose(Inverse(hand), RayFrame(from, dir)));
				vo = wo = Vec{};
			} else {
				d->HandPointer(hd.linkTip);
			}
		}
		DriverPose_t p{};
		p.qWorldFromDriverRotation.w = 1;
		Quest1FrameApply(p);
		p.qRotation = {qo.w, qo.x, qo.y, qo.z};
		p.vecPosition[0] = po.x;
		p.vecPosition[1] = po.y;
		p.vecPosition[2] = po.z;
		const Xform &dfh = dfhI; // the skeleton's root above is its inverse: the same sample pair
		p.qDriverFromHeadRotation = {dfh.r.w, dfh.r.x, dfh.r.y, dfh.r.z};
		p.vecDriverFromHeadTranslation[0] = dfh.t.x;
		p.vecDriverFromHeadTranslation[1] = dfh.t.y;
		p.vecDriverFromHeadTranslation[2] = dfh.t.z;
		const float vsc = VelocityScale();
		p.vecVelocity[0] = vo.x * vsc;
		p.vecVelocity[1] = vo.y * vsc;
		p.vecVelocity[2] = vo.z * vsc;
		const Vec wl = Rotate(Conj(qo), wo); // in the device's frame, as the controllers' below
		p.vecAngularVelocity[0] = wl.x * vsc;
		p.vecAngularVelocity[1] = wl.y * vsc;
		p.vecAngularVelocity[2] = wl.z * vsc;
		// interpolated: the pose is now's; else the sample's own time
		p.poseTimeOffset = drawn ? 0.0 : -std::min(0.1, std::max(0.0, now - hf.sampleNs * 1e-9));
		p.poseIsValid = true;
		p.result = TrackingResult_Running_OK;
		p.willDriftInYaw = false;
		p.deviceIsConnected = true;
		hd.lastValid = now;
		hd.wasValid = true;
		d->Publish(p);
		return;
	}
	if (hd.handActive)
		return; // lost for a moment (under 0.3 s): SteamVR keeps the last pose
	if (d->pointerOnHand)
		d->ControllerPointer();
	PublishViz(h, nullptr, nullptr, Quat{}, Vec{});
	PublishLink(h, nullptr, Xform{}, Xform{}, 0, 0);
	if (handsMode) {
		Quest1BatteryHand(battery, !frozen);
		DriverPose_t p = frozen ? hd.frozen : DriverPose_t{};
		if (!frozen) {
			p.qWorldFromDriverRotation.w = 1;
			Quest1FrameApply(p);
			p.qRotation.w = 1;
			p.qDriverFromHeadRotation.w = 1;
			p.poseIsValid = false;
			p.result = TrackingResult_Running_OutOfRange;
			p.deviceIsConnected = true;
		}
		d->Publish(p);
		return;
	}
	Quest1BatteryHand(battery, false);

	// pose
	DriverPose_t p{};
	p.qWorldFromDriverRotation.w = 1;
	Quest1FrameApply(p);
	p.qRotation.w = 1;
	p.qDriverFromHeadRotation.w = 1;
	if (valid) {
		if (!made)
			hd.lastValid = now;
		Quat imu{loc.pose.orientation.w, loc.pose.orientation.x, loc.pose.orientation.y, loc.pose.orientation.z};
		// debug: /tmp/quest1-ctl-fix (read every second, meta mode): bits 1/2/4 negate the orientation's x/y/z
		// (turns that axis's rotation the other way), 8/16/32 turn the controller frame by 180 deg about
		// x/y/z, 64 takes Meta's pose as the raw pose (identity; worse than the default, user 2026-11-01)
		// After the mask: "<dx> <dy> <dz> <pitch>" (cm, deg), an offset of the raw pose in the aim frame
		// (dx outwards, mirrored per hand; y up, -z forward) for lining the Touch models up with the real
		// controllers.
		static double fixRead;
		static int fix = 64;
		static float off[4] = {0.7f, 3.5f, -4.0f, 39.4f};
		if (MetaTracking()) {
			if (now - fixRead > 1.0) {
				fixRead = now;
				FILE *f = fopen("/tmp/quest1-ctl-fix", "r");
				// defaults tuned by the user against the real controllers (2026-11-01): Meta's pose as the
				// raw pose, pitched 39.4 deg, 0.7 cm out, 3.5 cm up, 4 cm forward
				int v = 64;
				float o[4] = {0.7f, 3.5f, -4.0f, 39.4f};
				if (f && fscanf(f, "%d %f %f %f %f", &v, &o[0], &o[1], &o[2], &o[3]) >= 1 &&
				    (v != fix || memcmp(o, off, sizeof(o))))
					CLog("quest1: controller fix %d, offset %.1f %.1f %.1f cm, pitch %.1f deg\n", v, o[0], o[1], o[2],
					     o[3]);
				if (f)
					fclose(f);
				fix = v;
				memcpy(off, o, sizeof(off));
			}
			if (fix & 1)
				imu.x = -imu.x;
			if (fix & 2)
				imu.y = -imu.y;
			if (fix & 4)
				imu.z = -imu.z;
			if (fix & 8)
				imu = Mul(imu, Quat{0, 1, 0, 0});
			if (fix & 16)
				imu = Mul(imu, Quat{0, 0, 1, 0});
			if (fix & 32)
				imu = Mul(imu, Quat{0, 0, 0, 1});
		}
		hd.lastUp = Rotate(Conj(imu), {0, 1, 0});
		hd.haveUp = true;
		// Meta's tracker reports the controller's aim pose itself, not the raw IMU frame
		Quat imuToAim = MetaTracking() ? Quat{} : ImuToAim(h);
		Quat head{headPose.orientation.w, headPose.orientation.x, headPose.orientation.y, headPose.orientation.z};

		// heading: on the first pose, then each time the system button is held
		if (system == 0) {
			hd.systemDownSince = 0;
			hd.recenteredThisHold = false;
		} else if (hd.systemDownSince == 0) {
			hd.systemDownSince = now;
		}
		bool hold = hd.systemDownSince > 0 && now - hd.systemDownSince > kRecenterHold && !hd.recenteredThisHold;
		// with Meta's 6DoF tracking (/etc/quest1-tracking = meta) the controller headings are already in the
		// head's world: aligning them would rotate them about Y
		if (MetaTracking()) {
			hd.yaw = Quat{1, 0, 0, 0};
			hd.aligned = true;
		} else if (headValid && (!hd.aligned || hold)) {
			Quat aimYaw = YawOf(Mul(imu, imuToAim));
			hd.yaw = Mul(YawOf(head), Conj(aimYaw));
			hd.aligned = true;
			hd.recenteredThisHold = hold;
			CLog("quest1: %s controller heading aligned with the head\n", d->left ? "left" : "right");
		}
		Quat ctrl = Mul(hd.yaw, imu); // the IMU frame, heading-corrected
		Quat aim = Mul(ctrl, imuToAim);

		// position: tracked by Monado if it can, else an arm model hung below the head: elbow
		// beside and below it (turning with the head's heading), forearm along the aim
		Vec pos{loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
		// Meta's tracker keeps predicting an occluded controller (IMU): its position stays valid
		bool havePos = MetaTracking() ? (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0
		                              : (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0;
		if (!havePos) {
			Vec hp{headValid ? headPose.position.x : 0, headValid ? headPose.position.y : 0,
			       headValid ? headPose.position.z : 0};
			Vec elbow = Rotate(YawOf(head), {d->left ? -0.17 : 0.17, -0.45, -0.05});
			Vec forearm = Rotate(aim, {0, 0, -0.30});
			pos = {hp.x + elbow.x + forearm.x, hp.y + elbow.y + forearm.y, hp.z + elbow.z + forearm.z};
		}
		if (!made && (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT)) { // where it is put down, for the hands mode
			hd.lastCtrlPos = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
			hd.haveCtrlPos = true;
			// its LEDs flash in the WMR controllers' camera frames too (wmr.cpp keeps them out)
			const double tp[3] = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
			const double tq[4] = {loc.pose.orientation.w, loc.pose.orientation.x, loc.pose.orientation.y,
			                      loc.pose.orientation.z};
			if (!hd.replaced) // else Meta's tracking may have taken the WMR controller for it: never in the way
				Quest1WmrTouchSeen(h, tp, tq);
		}
		if (hd.replaced && whose > 0) { // Meta's pose of the Touch controller the WMR one is for it (wmr_vtouch.h)
			const double sp[3] = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
			const double sq[4] = {loc.pose.orientation.w, loc.pose.orientation.x, loc.pose.orientation.y,
			                      loc.pose.orientation.z};
			Quest1WmrStandInSeen(h, sp, sq, (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0,
			                     (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) != 0);
		}
		p.qRotation = {ctrl.w, ctrl.x, ctrl.y, ctrl.z};
		p.vecPosition[0] = pos.x;
		p.vecPosition[1] = pos.y;
		p.vecPosition[2] = pos.z;
		// the arm-model point is the grip: grip = ctrl * imuToAim * rotX(60) and raw = grip * inverse(openxr_grip)
		// Meta's pose is used like the aim pose of the 3DoF path (rotation user-verified); identity as the
		// raw pose (bit 64) looked worse
		Xform dfh = MetaTracking() && (fix & 64) ? Xform{}
		                                          : Compose({Mul(imuToAim, RotX(60.0)), {}}, Inverse(GripInRaw(d->left)));
		if (MetaTracking())
			dfh = Compose({RotX(off[3]), {(d->left ? -off[0] : off[0]) / 100.0, off[1] / 100.0, off[2] / 100.0}}, dfh);
		p.qDriverFromHeadRotation = {dfh.r.w, dfh.r.x, dfh.r.y, dfh.r.z};
		p.vecDriverFromHeadTranslation[0] = dfh.t.x;
		p.vecDriverFromHeadTranslation[1] = dfh.t.y;
		p.vecDriverFromHeadTranslation[2] = dfh.t.z;
		{ // for IgnoreSystemWhileMoving
			bool fast = false;
			if (vel.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT) {
				const XrVector3f &w = vel.angularVelocity;
				fast = w.x * w.x + w.y * w.y + w.z * w.z > kMovingAngular * kMovingAngular;
			}
			if (havePos && (vel.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT)) {
				const XrVector3f &v = vel.linearVelocity;
				fast = fast || v.x * v.x + v.y * v.y + v.z * v.z > kMovingLinear * kMovingLinear;
			}
			if (fast)
				hd.movingUntil = now + kMovingHoldS;
		}
		const float vs = VelocityScale();
		if (vs > 0 && (vel.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT)) {
			// OpenXR gives the rate in the base space; SteamVR (vrserver's prediction, vrlink's) takes it in the
			// device's frame, the frame of qRotation (camera.cpp, docs/streaming.md item 12). Given in the base
			// space, a turn was predicted about another axis as soon as the controller was not upright, facing -Z:
			// with a steady 300 deg/s turn (tools/headset-dev/fake-ctrl-spin.patch, ctrlpred.cpp), SteamVR's pose
			// 50 ms ahead was 9.2 deg off on average (p95 19.9) that way, 4.2 (p95 14.1) in qRotation's frame and
			// 8.3 in the frame of qRotation * qDriverFromHead (2026-12-06).
			Vec w = Rotate(hd.yaw, {vel.angularVelocity.x, vel.angularVelocity.y, vel.angularVelocity.z});
			w = Rotate(Conj(ctrl), w);
			p.vecAngularVelocity[0] = w.x * vs;
			p.vecAngularVelocity[1] = w.y * vs;
			p.vecAngularVelocity[2] = w.z * vs;
		}
		if (vs > 0 && MetaTracking() && havePos && (vel.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT)) {
			p.vecVelocity[0] = vel.linearVelocity.x * vs;
			p.vecVelocity[1] = vel.linearVelocity.y * vs;
			p.vecVelocity[2] = vel.linearVelocity.z * vs;
		}
		p.poseIsValid = true;
		p.result = TrackingResult_Running_OK;
		// Meta mode: after the head's tracking comes back (and at start), a controller its cameras have not seen
		// yet has only an IMU-predicted position, often far off: shown as searching (connected, buttons working,
		// not drawn) until its first tracked position, as Meta's OS does (user, 2026-11-05). While the head itself
		// is lost the controllers stay as they are.
		if (MetaTracking()) {
			if (!headTracked)
				hd.seenTracked = false;
			else if (!made && (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT))
				hd.seenTracked = true;
			if (headTracked && !hd.seenTracked) {
				p.poseIsValid = false;
				p.result = TrackingResult_Running_OutOfRange;
			}
		}

		if (debug) {
			static double lastDbg[2];
			if (now - lastDbg[h] > 1.0) {
				lastDbg[h] = now;
				Vec fwd = Rotate(aim, {0, 0, -1});
				CLog("quest1: %s imu-up %+.2f %+.2f %+.2f, aim heading %+.0f pitch %+.0f deg, grip %+.2f %+.2f "
				     "%+.2f, monado %+.2f %+.2f %+.2f\n",
				     d->left ? "L" : "R", hd.lastUp.x, hd.lastUp.y, hd.lastUp.z, atan2(-fwd.x, -fwd.z) * 57.2958,
				     asin(std::max(-1.0, std::min(1.0, fwd.y))) * 57.2958, pos.x, pos.y, pos.z,
				     loc.pose.position.x, loc.pose.position.y, loc.pose.position.z);
			}
		}
	} else if (Simulated(h, now)) {
		// a simulated press on a sleeping controller: held still below and in front of the head, whichever way it faces
		// (along the room's axes until 2026-12-16: from one session to the next its model was out of sight or filled
		// the view, 3 ms of GPU a frame, and the benches did not compare)
		const Quat face{headPose.orientation.w, headPose.orientation.x, headPose.orientation.y, headPose.orientation.z};
		Vec in{h ? 0.2 : -0.2, -0.25, -0.45};
		Quat held = face;
		if (now < movingUntil[h]) {
			// 6 cm to the sides and 4 up and down, 12 degrees of a turn of the wrist, with the velocities SteamVR would get for it
			const double w = 2 * M_PI * 0.7 * movingSpeed[h], a = w * now + h, vs = VelocityScale();
			in.x += 0.06 * sin(a);
			in.y += 0.04 * sin(1.3 * a);
			const Vec v = Rotate(face, {0.06 * w * cos(a), 0.04 * 1.3 * w * cos(1.3 * a), 0});
			const double turn = 0.21 * sin(0.9 * a);
			held = Mul(face, Quat{cos(turn / 2), 0, sin(turn / 2), 0});
			p.vecVelocity[0] = v.x * vs, p.vecVelocity[1] = v.y * vs, p.vecVelocity[2] = v.z * vs;
			p.vecAngularVelocity[1] = 0.21 * 0.9 * w * cos(0.9 * a) * vs;
		}
		const Vec at = Rotate(face, in);
		p.vecPosition[0] = headPose.position.x + at.x;
		p.vecPosition[1] = headPose.position.y + at.y;
		p.vecPosition[2] = headPose.position.z + at.z;
		p.qRotation = {held.w, held.x, held.y, held.z};
		p.poseIsValid = true;
		p.result = TrackingResult_Running_OK;
	} else {
		p.poseIsValid = false;
		p.result = TrackingResult_Running_OutOfRange;
		hd.seenTracked = false;
	}
	p.willDriftInYaw = !MetaTracking();
	// asleep controllers stop reporting: show them as off after a second without a pose
	p.deviceIsConnected = !hd.replaced && ((!made && now - hd.lastValid < 1.0) || Simulated(h, now));
	if (hd.replaced || (made && !Simulated(h, now)))
		p.poseIsValid = false;
	// Back from the hands, the controllers are asleep or searched for by the cameras for a second: connected, not drawn (but
	// for one that never went away for the user: hand_hold.h, ShowOnWayBack)
	if (now < hd.backUntil && !hd.replaced && !made) {
		hd.backShown = ShowOnWayBack(hd.haveFrozen, hd.backShown, false, hd.touched || hd.angSpeed > kPickupAngular);
		if (valid && p.poseIsValid)
			hd.backUntil = 0; // tracked again
		else if (hd.backShown)
			p = hd.frozen;
		p.deviceIsConnected = true;
	}
	if (seen != hd.wasValid)
		CLog("quest1: %s controller %s\n", d->left ? "left" : "right", seen ? "tracking" : "lost");
	hd.wasValid = seen;
	{ // the controller's hand: fingers curled by the trigger and grip, the thumb by what it touches
		// as SteamVR has them, so with a simulated press too: without it a bench never saw what a finger's move alone sets off (2026-12-28, #217)
		const bool thumb = d->Sent(C_PRIMARY_TOUCH) + d->Sent(C_SECONDARY_TOUCH) + d->Sent(C_STICK_TOUCH) + d->Sent(C_THUMBREST_TOUCH) > 0;
		const float grip = d->Sent(C_GRIP_VALUE), target[5] = {thumb ? 0.5f : 0.0f, d->Sent(C_TRIGGER_VALUE), grip, grip, grip};
		bool changed = false;
		for (int i = 0; i < 5; i++) {
			hd.curl[i] += 0.5f * (target[i] - hd.curl[i]);
			changed |= fabsf(hd.curl[i] - hd.curlSent[i]) > 0.01f;
		}
		if (changed && p.deviceIsConnected) {
			vr::VRBoneTransform_t bones[q1hands::kBones];
			if (q1hands::CurledBones(h, hd.curl, bones)) {
				d->UpdateSkeleton(bones);
				memcpy(hd.curlSent, hd.curl, sizeof(hd.curl));
			}
		}
	}
	hd.frozen = p; // shown, still, while it lies put down in hands mode
	for (int k = 0; k < 3; k++)
		hd.frozen.vecVelocity[k] = hd.frozen.vecAngularVelocity[k] = hd.frozen.vecAcceleration[k] =
		    hd.frozen.vecAngularAcceleration[k] = 0;
	hd.frozen.poseTimeOffset = 0;
	hd.haveFrozen = p.poseIsValid;
	if (!hd.kind.Drawn(now)) { // SteamVR still changes the model (controller_kind.h, Shown)
		p.poseIsValid = false;
		p.result = TrackingResult_Running_OutOfRange;
	}
	d->Publish(p, Simulated(h, now));
}

//! Which controller each hand holds, before its pose is read
void State::UpdateKinds(double now)
{
	static std::string list;
	static double listAt = 0;
	int tracked[2];
	for (int h = 0; h < 2; h++) // the one we make up for a WMR controller has the Quest 1's LED model: it says nothing of the user's
		tracked[h] = TrackedOurs(h, now) > 0 ? q1kind::UNKNOWN : q1kind::TypeOfTracked(TrackedLedModel(h, now));
	if (now >= listAt && (tracked[0] == q1kind::UNKNOWN || tracked[1] == q1kind::UNKNOWN)) {
		listAt = now + 0.1;
		list = ReadSmall("/run/q1track/controllers");
	}
	for (int h = 0; h < 2; h++)
		if (hands[h].kind.Step(now, tracked[h], tracked[h] == q1kind::UNKNOWN ? q1kind::HandType(list, h) : q1kind::UNKNOWN))
			dev[h]->SetQuest2(hands[h].kind.type == q1kind::JEDI);
}
