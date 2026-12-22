// controllers_xr.cpp: part of controllers.cpp (included there, not built alone): the OpenXR side's state, the
// calibration, the test knobs, and what is published for the hands' view and mode.

// --- the OpenXR side ------------------------------------------------------------------------------------------

//! One-euro filter of a 3-vector (Casiez et al. 2012): smooth when slow, little lag when fast.
struct OneEuro
{
	bool init = false;
	Vec x, dx;
	static double Alpha(double dt, double cutoff)
	{
		double tau = 1.0 / (2 * M_PI * cutoff);
		return 1.0 / (1.0 + tau / dt);
	}
	Vec Step(const Vec &v, double dt, double minCutoff, double beta)
	{
		if (!init || dt <= 0) {
			init = true;
			x = v;
			dx = {0, 0, 0};
			return x;
		}
		Vec d{(v.x - x.x) / dt, (v.y - x.y) / dt, (v.z - x.z) / dt};
		double ad = Alpha(dt, 1.0);
		dx = {dx.x + ad * (d.x - dx.x), dx.y + ad * (d.y - dx.y), dx.z + ad * (d.z - dx.z)};
		double a = Alpha(dt, minCutoff + beta * sqrt(dx.x * dx.x + dx.y * dx.y + dx.z * dx.z));
		x = {x.x + a * (v.x - x.x), x.y + a * (v.y - x.y), x.z + a * (v.z - x.z)};
		return x;
	}
};

//! The wrist's pose held while the hand is still, let go at once when it moves (2026-12-09, State::UpdateHand). The
//! hand's speed is the larger of its position's and its rotation's (12 cm off the wrist), each from the raw samples
//! (smoothed at 8 Hz: the engine's noise back and forth cancels) or from how far the new sample is from the held pose
//! (in 30 ms). Under 0.08 m/s the pose follows at 0.5 Hz; above, 100 Hz more per m/s.
struct HandStill
{
	bool init = false;
	Vec p, v, lastP;
	Quat q, lastQ;
	Vec w;
	static Vec TurnRate(const Quat &from, Quat to, double dt) // the world-frame rotation vector / dt
	{
		if (from.w * to.w + from.x * to.x + from.y * to.y + from.z * to.z < 0)
			to = {-to.w, -to.x, -to.y, -to.z};
		const Quat d = Mul(to, Conj(from));
		const double sn = sqrt(d.x * d.x + d.y * d.y + d.z * d.z), ang = 2 * atan2(sn, d.w);
		return sn > 1e-9 ? Vec{d.x / sn * ang / dt, d.y / sn * ang / dt, d.z / sn * ang / dt} : Vec{0, 0, 0};
	}
	static double Len(const Vec &a) { return sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
	void Step(const Vec &np, const Quat &nq, double dt, Vec &op, Quat &oq)
	{
		if (!init || dt <= 0) {
			init = true;
			p = lastP = np, q = lastQ = nq;
			v = w = {0, 0, 0};
			op = p, oq = q;
			return;
		}
		const double ad = OneEuro::Alpha(dt, 8.0), kLever = 0.12, kGap = 0.03;
		const Vec rv{(np.x - lastP.x) / dt, (np.y - lastP.y) / dt, (np.z - lastP.z) / dt};
		const Vec rw = TurnRate(lastQ, nq, dt);
		v = {v.x + ad * (rv.x - v.x), v.y + ad * (rv.y - v.y), v.z + ad * (rv.z - v.z)};
		w = {w.x + ad * (rw.x - w.x), w.y + ad * (rw.y - w.y), w.z + ad * (rw.z - w.z)};
		const Vec off{np.x - p.x, np.y - p.y, np.z - p.z};
		const double speed = std::max({Len(v), Len(w) * kLever, Len(off) / kGap, Len(TurnRate(q, nq, kGap)) * kLever});
		const double a = OneEuro::Alpha(dt, 0.5 + 100.0 * std::max(0.0, speed - 0.08));
		p = {p.x + a * off.x, p.y + a * off.y, p.z + a * off.z};
		q = NLerp(q, nq, a);
		lastP = np, lastQ = nq;
		op = p, oq = q;
	}
};

enum { PK_NONE, PK_SYSTEM, PK_TRIGGER };

struct Hand
{
	//! aim = imu * imuToAim. Calibrated (see Calibrate) or rotX(pitchDeg), the rift_s convention.
	Quat imuToAim;
	bool calibrated = false;
	//! heading correction applied on top of Monado's orientation so the aim points where the head
	//! looked when it was last recentered (Monado aligns the IMU's -Z, not the aim)
	Quat yaw;
	bool aligned = false;
	double systemDownSince = 0;
	bool recenteredThisHold = false;
	double movingUntil = 0;     //!< the controller moved fast until then (IgnoreSystemWhileMoving)
	bool systemIgnored = false; //!< this press of the system button is ignored (it began while moving)
	bool systemWasDown = false;
	double lastValid = -10;
	bool wasValid = false;
	//! Meta mode: the cameras have tracked it since the head's position was last lost (else it is searching)
	bool seenTracked = false;
	Vec lastUp{0, 1, 0}; //!< world up in the IMU frame, for the calibration
	bool haveUp = false;
	Vec calForward, calDown; //!< calibration samples: up while pointing forward / down
	bool haveForward = false, haveDown = false;
	// Meta's hand tracking (hands.cpp)
	std::atomic<bool> handActive{false}; //!< the device is the tracked hand (no haptics then)
	bool everActive = false; //!< a hand was this device since the hands mode began (until then the controller shows)
	uint32_t eventsBase = 0;  //!< q1handsd's count of this controller's uses when the hands mode began
	bool eventsBaseSet = false;
	double handSeenAt = -10;
	bool palmFacing = false, pinchDown = false;
	double facingSince = 0;   //!< the palm has faced the user since then
	double palmAngle = 180;   //!< the palm normal to the head, degrees
	double pinchFlipAt = 0;   //!< the raw pinch has differed from pinchDown since then (debounce)
	double pinchChangedAt = -10;
	double systemUpAt = -10, triggerUpAt = -10; //!< the last release of each gesture
	double systemDownAt = -10;                  //!< the last system pinch
	double pinchClosest = 1, pinchWidest = 0;   //!< during this pinch / since the last release (log)
	int pinchKind = 0;        //!< what this pinch does: PK_NONE, PK_SYSTEM, PK_TRIGGER
	uint32_t linkPinch = 0;   //!< the middle, ring and little finger pinches sent to the PC (bits of 03 17)
	Xform linkTip;            //!< the pointer (the hand message's tip pose), raw frame, per sample
	Vec lastHandPos;
	double lastHandT = 0;
	Vec handVel;
	bool haveHandVel = false;
	Quat lastHandRot;  //!< the wrist's rotation at lastHandT (world)
	Vec handAngVel;    //!< world, rad/s
	Xform handDfh;     //!< the raw pose (a controller held by the hand) in the wrist's frame, per hand sample
	int64_t lastSampleNs = 0;
	//! the last hand samples (world), for drawing the hand between two of them, interpDelay behind now
	//! (State::UpdateHand, 2026-12-08)
	struct HandSample
	{
		double t, seen; //!< the sample's time, when the driver first saw it (s, monotonic)
		Vec p;
		Quat q;
		//! the fingers, drawn between the same two samples: the skeleton (root in the raw frame) and the mesh
		Xform dfh; //!< handDfh of this sample (the skeleton's root is its inverse)
		vr::VRBoneTransform_t bones[q1hands::kBones];
		float joints[24][3], skin[24][12], palmDev[3];
	};
	HandSample hist[8];
	int nhist = 0;
	HandStill histStill; //!< the wrist's samples held while still, before they go into hist (2026-12-09)
	double interpDelay = 0.08, interpLogAt = 0;
	OneEuro ptrPos, ptrDir; //!< the pointer's origin and direction, filtered per hand sample
	Vec ptrPosF, ptrDirF{0, 0, -1};
	// the controller itself, for the hands / controllers switch (State::UpdateMode)
	bool touched = false;     //!< a button, the trigger, the grip or the stick is pressed, pushed or touched
	const char *touchedWhat = "";
	bool ctrlAwake = false;   //!< it reports a pose
	//! libossdk has not listed this controller since then, with the head tracked (0: listed, or not known: right
	//! after trackingservice starts, the list is empty while the head is not tracked yet)
	double unlistedSince = 0;
	double listedAt = 0;   //!< the last update where libossdk listed it (the first one read at the earliest)
	bool listed = false;   //!< libossdk lists it, or did less than kUnlistedS ago; the last known while not known
	bool replaced = false; //!< by the WMR controller of this hand
	//! the WMR controller of this hand, when there is one (wmr.h), and which of the two is in use when both are there
	//! (wmr_mode.h, WmrHotswap)
	Quest1WmrIn wmr;
	bool wmrActive = false; //!< it is there and the one in use for its place (whatever the hands mode)
	WmrHotswap hot;
	const char *wmrWhatBefore = nullptr; //!< what was pressed on it at the last update (the hands mode's end: a new press)
	double wmrQuietSince = 0;
	int wmrMoveTicks = 0;
	Vec wmrRestPos; //!< where it was put down
	bool wmrHaveRest = false;
	bool listedKnown = false; //!< q1handsd was read with the head tracked at the last update
	double handsReadAt = -1e9; //!< the last update q1handsd's shared memory was read
	double angSpeed = 0;      //!< rad/s
	double quietSince = 0;
	int moveTicks = 0;
	Vec lastCtrlPos;          //!< its last tracked position (OpenXR local space)
	bool haveCtrlPos = false;
	Vec restPos;              //!< where it was put down
	bool haveRest = false;
	DriverPose_t frozen{};    //!< its last pose in controllers mode, shown while it lies still in hands mode
	bool haveFrozen = false;
	float curl[5] = {};      //!< the controller hand's fingers, smoothed
	float curlSent[5] = {-1, -1, -1, -1, -1};
};

struct State
{
	ControllerXr xr;
	XrActionSet set = XR_NULL_HANDLE;
	XrAction act[ACT_COUNT] = {};
	XrPath hand[2] = {};
	XrSpace grip[2] = {};
	XrSpace view = XR_NULL_HANDLE;
	TouchController *dev[2] = {};
	Hand hands[2];
	std::thread thread;
	std::atomic<bool> running{false};
	std::atomic<bool> dashboard{false}; //!< SteamVR's dashboard is open (events)
	//! Meta's hand tracking: the mode this driver asks q1handsd for (UpdateMode), and the one the system is in
	std::atomic<bool> wantHands{false};
	bool systemHands = false;
	double wantChangedAt = 0;
	//! the hands mode may be tried (UpdateMode): false after a try in which no hand became a device, until a
	//! controller moves again (user, 2026-12-02)
	bool handsArmed = true;
	//! the hands mode came from the quick menu's button (manual): the controllers vanish at once, and nothing on them
	//! brings them back before handsCooldownUntil (user, 2026-12-04: they stayed frozen until a hand was tracked, and
	//! putting them down after the switch brought them back)
	bool manualHands = false;
	double handsCooldownUntil = 0;
	bool wmrBefore = false; //!< a WMR controller was connected at the last UpdateMode (wmr_mode.h)
	//! with no controller listed by libossdk the hands mode is taken whatever the auto switch says (user,
	//! 2026-12-08: dead batteries must not leave the headset without a pointer); once per loss: re-armed when a
	//! controller is listed again, so a "controllers" asked from the quick menu is kept
	bool noControllerArmed = true;
	//! OpenXR's local space from libossdk's tracking space (UpdateHand), smoothed, and how much it moved (log)
	Quat linkQ;
	Vec linkT;
	bool haveLink = false;
	double linkSpreadDeg = 0, linkSpreadM = 0, linkLogAt = 0;

	// knobs
	std::atomic<float> pitchDeg{40.0f}; //!< default aim = IMU frame pitched up by this much (rift_s: 40)
	//! scale of the velocities SteamVR predicts with: Meta's full velocities over SteamVR's whole prediction
	//! time overshoot when the hand stops (user, 2026-11-03: 0.5 is right)
	std::atomic<float> velocities{0.5f};
	//! the same while Steam Link VR streams: the PC predicts the controllers from these rates over its own horizon
	//! (30-97 ms). 1.0 from 2026-12-06 (the user saw up to ~46 deg off during fast moves, mostly the rate's wrong
	//! frame then) to 2026-12-08: worn in VRChat and Beat Saber the controllers then overshot far too much (user).
	//! Offline, a constant-rate guess 90 ms ahead on min-jerk swings of 100-140 deg in 120-200 ms: past the hand p99
	//! 102 deg at 1.0, 59 at 0.7, 34 at 0.5, while the lag at a swing's start stays ~92-98 (nothing predicts a start);
	//! on slow gestures (0.3-2 Hz) 0.5 doubles the lag p99 (11 -> 18 deg) and cuts the overshoot by 3. The braking
	//! the head's rate gets in the shim (brake_rate) did not help on swings that short. Live knob: /tmp/quest1-ctrl.
	std::atomic<float> streamVelocities{0.5f};
	float VelocityScale(); //!< velocities or streamVelocities
	std::atomic<bool> debug{false};
	time_t calMtime = 0;
	// debug: simulated presses from /tmp/quest1-ctrl-press, one per line: "<left|right> <control> [value] [hold s]
	// [delay s]", or "<left|right> connected <s>" (docs/controllers-native.md). The hand counts as connected from the
	// file's write to the press's end (or for the given time), so a sleeping controller can be tested (Steam Link VR's
	// buttons: tools/headset-dev/vrlink-buttons.py)
	struct timespec pressMtime = {};
	//! simulated presses, one per hand and control, so that several hold at once (a stick held while a button is
	//! pressed again and again)
	struct SimPress
	{
		float value = 0;
		double from = 0, until = 0;
	} press[2][C_COUNT];
	double connectedUntil[2] = {0, 0};
	bool Simulated(int h, double now) const
	{
		for (const SimPress &p : press[h])
			if (now < p.until)
				return true;
		return now < connectedUntil[h];
	}
	void PollPress();

	void Loop();
	void UpdateHand(int h, double now, const XrPosef &head, bool headValid, bool headTracked);
	void UpdateMode(double now);
	void ReadKnobs();
	void PollCalibration();
	void LoadCalibration();
	void SaveCalibration();
	Quat ImuToAim(int h) { return hands[h].calibrated ? hands[h].imuToAim : RotX(pitchDeg); }
};

State *g_state = nullptr;

bool Check(XrResult r, const char *what)
{
	if (XR_FAILED(r)) {
		CLog("quest1: controllers: %s failed (%d)\n", what, (int)r);
		return false;
	}
	return true;
}

//! openxr_grip of the Quest render models, in the controller's raw frame (left; right mirrors x).
Xform GripInRaw(bool left)
{
	return {RotX(20.6), {left ? 0.007 : -0.007, -0.00182941, 0.1019482}};
}

//! Monado runs Meta's 6DoF tracking (holo-android-tracking meta-on), read once
static bool MetaTracking()
{
	static int meta = -1;
	if (meta < 0) {
		char buf[16] = {0};
		FILE *f = fopen("/etc/quest1-tracking", "r");
		meta = f && fscanf(f, "%15s", buf) == 1 && !strcmp(buf, "meta");
		if (f)
			fclose(f);
	}
	return meta;
}

//! The rotation about +Y (heading) of q: its forward (-Z) flattened.
Quat YawOf(const Quat &q)
{
	Vec f = Rotate(q, {0, 0, -1});
	double yaw = atan2(-f.x, -f.z);
	return {cos(yaw / 2), 0, sin(yaw / 2), 0};
}

Vec Normalize(const Vec &v)
{
	double n = sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
	return n > 1e-9 ? Vec{v.x / n, v.y / n, v.z / n} : Vec{0, 1, 0};
}
double Dot(const Vec &a, const Vec &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec Cross(const Vec &a, const Vec &b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

//! Rotation whose matrix has columns x, y, z (orthonormal, right-handed).
Quat FromBasis(const Vec &x, const Vec &y, const Vec &z)
{
	double m00 = x.x, m11 = y.y, m22 = z.z, tr = m00 + m11 + m22;
	Quat q;
	if (tr > 0) {
		double s = sqrt(tr + 1.0) * 2;
		q = {0.25 * s, (y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s};
	} else if (m00 > m11 && m00 > m22) {
		double s = sqrt(1.0 + m00 - m11 - m22) * 2;
		q = {(y.z - z.y) / s, 0.25 * s, (y.x + x.y) / s, (z.x + x.z) / s};
	} else if (m11 > m22) {
		double s = sqrt(1.0 + m11 - m00 - m22) * 2;
		q = {(z.x - x.z) / s, (y.x + x.y) / s, 0.25 * s, (z.y + y.z) / s};
	} else {
		double s = sqrt(1.0 + m22 - m00 - m11) * 2;
		q = {(x.y - y.x) / s, (z.x + x.z) / s, (z.y + y.z) / s, 0.25 * s};
	}
	double n = sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
	return {q.w / n, q.x / n, q.y / n, q.z / n};
}

std::string CalibrationPath()
{
	const char *home = getenv("HOME");
	return std::string(home ? home : "/tmp") + "/.config/quest1-controllers.txt";
}

void State::LoadCalibration()
{
	FILE *f = fopen(CalibrationPath().c_str(), "r");
	if (!f)
		return;
	char side[16];
	double w, x, y, z;
	while (fscanf(f, "%15s %lf %lf %lf %lf", side, &w, &x, &y, &z) == 5) {
		int h = !strcmp(side, "left") ? 0 : !strcmp(side, "right") ? 1 : -1;
		if (h < 0)
			continue;
		hands[h].imuToAim = {w, x, y, z};
		hands[h].calibrated = true;
		CLog("quest1: %s controller calibration loaded: imu->aim %.4f %.4f %.4f %.4f\n", side, w, x, y, z);
	}
	fclose(f);
}

void State::SaveCalibration()
{
	std::string path = CalibrationPath();
	std::string dir = path.substr(0, path.rfind('/'));
	mkdir(dir.c_str(), 0755);
	FILE *f = fopen(path.c_str(), "w");
	if (!f) {
		CLog("quest1: cannot write %s\n", path.c_str());
		return;
	}
	for (int h = 0; h < 2; h++)
		if (hands[h].calibrated)
			fprintf(f, "%s %.6f %.6f %.6f %.6f\n", h ? "right" : "left", hands[h].imuToAim.w, hands[h].imuToAim.x,
			        hands[h].imuToAim.y, hands[h].imuToAim.z);
	fclose(f);
	CLog("quest1: controller calibration saved to %s\n", path.c_str());
}

// Calibration of the IMU mounting, two static poses, both controllers at once:
//   echo forward > /tmp/quest1-ctrl-cal   (pointing straight ahead, level, no roll)
//   echo down > /tmp/quest1-ctrl-cal      (pointing at the floor, buttons facing forward)
//   echo reset > /tmp/quest1-ctrl-cal     (back to the default)
// In the aim frame, world up is +Y in the first pose and +Z in the second; gravity gives both in
// the IMU frame, hence the rotation.
void State::PollCalibration()
{
	struct stat st;
	if (stat("/tmp/quest1-ctrl-cal", &st) != 0 || st.st_mtime == calMtime)
		return;
	bool first = calMtime == 0;
	calMtime = st.st_mtime;
	if (first && time(nullptr) - st.st_mtime > 5)
		return; // a stale request from an earlier run
	char what[32] = "";
	FILE *f = fopen("/tmp/quest1-ctrl-cal", "r");
	if (!f || fscanf(f, "%31s", what) != 1) {
		if (f)
			fclose(f);
		return;
	}
	fclose(f);
	for (int h = 0; h < 2; h++) {
		Hand &hd = hands[h];
		const char *side = h ? "right" : "left";
		if (!strcmp(what, "reset")) {
			hd.calibrated = hd.haveForward = hd.haveDown = false;
			CLog("quest1: %s calibration reset\n", side);
			continue;
		}
		if (!hd.haveUp || MonoSeconds() - hd.lastValid > 0.5) {
			CLog("quest1: calibration '%s': no recent %s controller pose, skipped\n", what, side);
			continue;
		}
		if (!strcmp(what, "forward")) {
			hd.calForward = hd.lastUp;
			hd.haveForward = true;
		} else if (!strcmp(what, "down")) {
			hd.calDown = hd.lastUp;
			hd.haveDown = true;
		} else {
			continue;
		}
		CLog("quest1: calibration '%s' %s: up in IMU frame %+.3f %+.3f %+.3f\n", what, side, hd.lastUp.x, hd.lastUp.y,
		     hd.lastUp.z);
		if (hd.haveForward && hd.haveDown) {
			Vec y = Normalize(hd.calForward);
			double angle = acos(std::max(-1.0, std::min(1.0, Dot(y, Normalize(hd.calDown))))) * 57.2958;
			Vec zr = hd.calDown;
			double d = Dot(zr, y);
			Vec z = Normalize({zr.x - d * y.x, zr.y - d * y.y, zr.z - d * y.z});
			Vec x = Cross(y, z);
			hd.imuToAim = FromBasis(x, y, z);
			hd.calibrated = true;
			hd.aligned = false; // re-align the heading with the new aim
			hd.haveForward = hd.haveDown = false;
			CLog("quest1: %s controller calibrated: imu->aim %.4f %.4f %.4f %.4f (poses %.0f deg apart, "
			     "90 expected)\n",
			     side, hd.imuToAim.w, hd.imuToAim.x, hd.imuToAim.y, hd.imuToAim.z, angle);
		}
	}
	if (hands[0].calibrated || hands[1].calibrated || !strcmp(what, "reset"))
		SaveCalibration();
}

void State::PollPress()
{
	struct stat st;
	if (stat("/tmp/quest1-ctrl-press", &st) != 0 ||
	    (st.st_mtim.tv_sec == pressMtime.tv_sec && st.st_mtim.tv_nsec == pressMtime.tv_nsec))
		return;
	bool first = pressMtime.tv_sec == 0;
	pressMtime = st.st_mtim;
	if (first && time(nullptr) - st.st_mtime > 5)
		return;
	FILE *f = fopen("/tmp/quest1-ctrl-press", "r");
	if (!f)
		return;
	// a and b are the right hand's primary and secondary buttons, x and y the left's
	static const struct
	{
		const char *name;
		Comp c;
	} names[] = {{"system", C_SYSTEM_CLICK},
	             {"system-touch", C_SYSTEM_TOUCH},
	             {"a", C_PRIMARY_CLICK},
	             {"x", C_PRIMARY_CLICK},
	             {"a-touch", C_PRIMARY_TOUCH},
	             {"x-touch", C_PRIMARY_TOUCH},
	             {"b", C_SECONDARY_CLICK},
	             {"y", C_SECONDARY_CLICK},
	             {"b-touch", C_SECONDARY_TOUCH},
	             {"y-touch", C_SECONDARY_TOUCH},
	             {"trigger", C_TRIGGER_VALUE},
	             {"trigger-touch", C_TRIGGER_TOUCH},
	             {"grip", C_GRIP_VALUE},
	             {"grip-touch", C_GRIP_TOUCH},
	             {"stick-x", C_STICK_X},
	             {"stick-y", C_STICK_Y},
	             {"stick", C_STICK_CLICK},
	             {"stick-touch", C_STICK_TOUCH},
	             {"thumbrest", C_THUMBREST_TOUCH}};
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		char side[16] = "", what[24] = "";
		float value = 1, hold = 0.15f, delay = 0;
		if (sscanf(line, "%15s %23s %f %f %f", side, what, &value, &hold, &delay) < 2)
			continue;
		int h = !strcmp(side, "right") ? 1 : 0;
		double now = MonoSeconds();
		if (!strcmp(what, "connected")) {
			// the hand kept connected that long (value: seconds; 0 ends it)
			connectedUntil[h] = now + std::max(0.f, value);
			CLog("quest1: simulated %s controller connected for %.0f s\n", h ? "right" : "left", value);
			continue;
		}
		int c = -1;
		for (const auto &e : names)
			if (!strcmp(what, e.name))
				c = e.c;
		if (c < 0) {
			CLog("quest1: simulated press: unknown control \"%s\"\n", what);
			continue;
		}
		SimPress &p = press[h][c];
		p.value = value;
		p.from = now + std::max(0.f, delay);
		p.until = p.from + std::max(0.f, hold);
		CLog("quest1: simulated press: %s %s = %.2f for %.2f s in %.2f s\n", h ? "right" : "left", what, value, hold,
		     delay);
	}
	fclose(f);
}

void State::ReadKnobs()
{
	FILE *f = fopen("/tmp/quest1-ctrl", "r");
	if (!f)
		return;
	float pitch = pitchDeg, vel = velocities, svel = streamVelocities;
	int dbg = debug;
	int n = fscanf(f, "%f %f %d %f", &pitch, &vel, &dbg, &svel);
	fclose(f);
	if (n < 1)
		return;
	if (pitch != pitchDeg || vel != velocities || (dbg != 0) != debug || svel != streamVelocities)
		CLog("quest1: controllers: default pitch %.1f deg, velocity scale %.2f (streaming %.2f), debug %s\n", pitch,
		     vel, svel, dbg ? "on" : "off");
	pitchDeg = pitch;
	velocities = vel;
	streamVelocities = svel;
	debug = dbg != 0;
}

//! Whether Steam Link VR streams: vrlink read the head's pose (quest1_hmd_pose.h, reader_ns) within the last second.
//! Looked at every 0.5 s.
float State::VelocityScale()
{
	static int fd = -1;
	static double checked;
	static bool streaming;
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	const int64_t now = (int64_t)ts.tv_sec * 1000000000ll + ts.tv_nsec;
	if (now * 1e-9 - checked > 0.5) {
		checked = now * 1e-9;
		if (fd < 0)
			fd = open(Q1_HMD_POSE_PATH, O_RDONLY | O_CLOEXEC);
		q1_hmd_pose p{};
		const bool was = streaming;
		streaming = fd >= 0 && pread(fd, &p, sizeof(p), 0) == (ssize_t)sizeof(p) && p.reader_ns &&
		            now - p.reader_ns < 1000000000ll;
		if (streaming != was)
			CLog("quest1: controllers: velocity scale %.2f (%s)\n", streaming ? (float)streamVelocities : (float)velocities,
			     streaming ? "Steam Link VR streams: the PC predicts" : "SteamVR here predicts");
	}
	return streaming ? streamVelocities : velocities;
}

//! Hold the system button (menu / Oculus) this long to point the controller where the head looks.
constexpr double kRecenterHold = 1.2; // Monado recenters the IMU heading at 1 s, this comes after

//! The Oculus and Menu buttons sit where the thumb lands when the controller is swung, and get pressed by mistake
//! (user, 2026-11-12; Meta's OS and the Rift S, same controllers, ignore them then). A press that begins while the
//! controller turns or moves fast, or within kMovingHoldS of it, is ignored until the button is released. Setting
//! driver_quest1/ignoreSystemWhileMoving (VR settings, "Oculus Quest"), on by default.
constexpr double kMovingAngular = 2.5; // rad/s (~145 deg/s): a swing, not a deliberate press
constexpr double kMovingLinear = 0.8;  // m/s
constexpr double kMovingHoldS = 0.15;

static bool IgnoreSystemWhileMoving(double now)
{
	static double readAt = -10;
	static bool on = true;
	if (now - readAt > 1.0) {
		readAt = now;
		EVRSettingsError err = VRSettingsError_None;
		bool v = VRSettings() ? VRSettings()->GetBool("driver_quest1", "ignoreSystemWhileMoving", &err) : true;
		on = err == VRSettingsError_None ? v : true;
	}
	return on;
}

static q1handviz_shm *VizShm()
{
	static q1handviz_shm *m = nullptr;
	static double tried = 0;
	if (m)
		return m;
	double now = MonoSeconds();
	if (now - tried < 2)
		return nullptr;
	tried = now;
	// q1handsd makes the file (root's directory) at its full size; never truncated here: q1handviz maps it too
	int fd = open(Q1HANDVIZ_PATH, O_RDWR | O_CLOEXEC);
	struct stat st;
	if (fd < 0)
		return nullptr;
	if (fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(q1handviz_shm)) {
		void *p = mmap(nullptr, sizeof(q1handviz_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		m = p == MAP_FAILED ? nullptr : (q1handviz_shm *)p;
	}
	close(fd);
	if (m)
		m->magic = Q1HANDVIZ_MAGIC;
	return m;
}

static int64_t MonoNs()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

//! The skeleton's root bone: the wrist in the raw frame
static void SetRootBone(vr::VRBoneTransform_t &b, const Xform &root)
{
	b.position.v[0] = (float)root.t.x;
	b.position.v[1] = (float)root.t.y;
	b.position.v[2] = (float)root.t.z;
	b.position.v[3] = 1.0f;
	b.orientation = {(float)root.r.w, (float)root.r.x, (float)root.r.y, (float)root.r.z};
}

//! Tells q1handviz (the hand overlay) what the tracked hand looks like; in place, tmpfs
static void PublishViz(int h, const q1hands::Frame *f, const Hand *hd, const Quat &rq, const Vec &rt)
{
	q1handviz_shm *m = VizShm();
	if (!m)
		return;
	q1handviz_hand &o = m->hand[h];
	m->seq++;
	__atomic_thread_fence(__ATOMIC_RELEASE);
	o.tracked = f != nullptr;
	o.palmFacing = hd && hd->palmFacing;
	o.pinch = hd && hd->pinchDown;
	o.buttonDown = hd && hd->pinchDown && hd->pinchKind == PK_SYSTEM;
	if (f) {
		o.rootRot[0] = rq.w, o.rootRot[1] = rq.x, o.rootRot[2] = rq.y, o.rootRot[3] = rq.z;
		o.rootPos[0] = rt.x, o.rootPos[1] = rt.y, o.rootPos[2] = rt.z;
		for (int k = 0; k < 3; k++)
			o.palmDev[k] = (float)f->palmDev[k];
		for (int j = 0; j < 24; j++)
			for (int k = 0; k < 3; k++)
				o.joints[j][k] = (float)f->joints[j][k];
		memcpy(o.skin, f->skin, sizeof(o.skin));
		o.sample = (uint32_t)(f->sampleNs / 1000);
		// the floating button (Meta's OS: Menu on the left hand, Oculus on the right): between the thumb's and the
		// index finger's tips, where the pinch closes, 2.5 cm out of the palm toward the user who looks at it (worn,
		// 2026-12-02: over the web near the thumb's base it sat too low)
		for (int k = 0; k < 3; k++)
			o.button[k] = (float)(0.5 * (f->joints[19][k] + f->joints[20][k]) + 0.025 * f->palmDev[k]);
	}
	m->updateNs = MonoNs();
	__atomic_thread_fence(__ATOMIC_RELEASE);
	m->seq++;
}

//! Tells the vrlink shim what to send the PC for hand h (docs/hand-tracking.md 16); bones == nullptr: not the device
//! The pinch bits of the hand message: middle, ring, little finger, and the system pinch (bit 4)
static uint32_t LinkBits(const Hand &hd)
{
	return hd.linkPinch | (hd.pinchDown && hd.pinchKind == PK_SYSTEM ? 1u << 4 : 0);
}

static void PublishLink(int h, const vr::VRBoneTransform_t *bones, const Xform &tip, const Xform &grip, uint32_t bits,
                        uint32_t sample)
{
	q1handviz_shm *m = VizShm();
	if (!m)
		return;
	q1handviz_shm::q1handviz_link &o = m->link[h];
	m->seq++;
	__atomic_thread_fence(__ATOMIC_RELEASE);
	o.active = bones != nullptr;
	if (bones) {
		o.bits = bits;
		o.sample = sample;
		for (int b = 0; b < 31; b++) {
			for (int k = 0; k < 4; k++)
				o.bones[b][k] = bones[b].position.v[k];
			o.bones[b][4] = bones[b].orientation.w, o.bones[b][5] = bones[b].orientation.x;
			o.bones[b][6] = bones[b].orientation.y, o.bones[b][7] = bones[b].orientation.z;
		}
		for (int s = 0; s < 2; s++) {
			const Xform &x = s ? grip : tip;
			float *d = s ? o.grip : o.tip;
			d[0] = (float)x.t.x, d[1] = (float)x.t.y, d[2] = (float)x.t.z;
			d[3] = (float)x.r.w, d[4] = (float)x.r.x, d[5] = (float)x.r.y, d[6] = (float)x.r.z;
		}
	}
	__atomic_thread_fence(__ATOMIC_RELEASE);
	m->seq++;
}

//! The mode q1handsd should put the system in (it follows within ~0.1 s; the cameras then take 1-2 s)
static void PublishWant(bool hands)
{
	if (q1handviz_shm *m = VizShm()) {
		m->wantHands = hands;
		m->wantNs = MonoNs();
	}
}

//! driver_quest1/handTracking (VR settings, "Oculus Quest"): the hands / controllers switch is on
static bool HandsSetting(double now, bool *autoSwitch = nullptr)
{
	static double readAt = -10;
	static bool on = false, autoOn = true;
	if (now - readAt > 1.0) {
		readAt = now;
		EVRSettingsError err = VRSettingsError_None;
		bool v = VRSettings() ? VRSettings()->GetBool("driver_quest1", "handTracking", &err) : false;
		on = err == VRSettingsError_None && v;
		// driver_quest1/handAutoSwitch (2026-12-04, user): off, only the quick menu's button switches to the hands
		err = VRSettingsError_None;
		v = VRSettings() ? VRSettings()->GetBool("driver_quest1", "handAutoSwitch", &err) : true;
		autoOn = err != VRSettingsError_None || v;
	}
	if (autoSwitch)
		*autoSwitch = autoOn;
	return on;
}

//! The quick menu's "Hand tracking" / "Controllers" button (src/q1qam, as steamos): /tmp/quest1-hands-request holds
//! "hands" or "controllers"; a new write (mtime) is a new request. 0 none, 1 hands, 2 controllers.
static int HandsRequest(double now)
{
	static double readAt = -10;
	static bool init = false;
	static struct timespec seen;
	if (now - readAt < 0.2)
		return 0;
	readAt = now;
	struct stat st;
	if (stat("/tmp/quest1-hands-request", &st) != 0) {
		// no request at all yet: the first one to come is new. Without this the first request after a boot (/tmp
		// empty) was taken for an old one and dropped: the button had to be pressed twice (user, 2026-12-05)
		init = true;
		return 0;
	}
	bool fresh = st.st_mtim.tv_sec != seen.tv_sec || st.st_mtim.tv_nsec != seen.tv_nsec;
	seen = st.st_mtim;
	if (!init) { // a request older than this SteamVR is not one
		init = true;
		return 0;
	}
	if (!fresh)
		return 0;
	char w[16] = {0};
	FILE *f = fopen("/tmp/quest1-hands-request", "r");
	if (!f)
		return 0;
	if (!fgets(w, sizeof(w), f))
		w[0] = 0;
	fclose(f);
	return !strncmp(w, "hands", 5) ? 1 : !strncmp(w, "controllers", 11) ? 2 : 0;
}

//! /tmp/quest1-hands-mode for the quick menu: "off", "controllers" or "hands", written when it changes
static void PublishMode(const char *mode)
{
	static const char *last = nullptr;
	if (last == mode)
		return;
	last = mode;
	FILE *f = fopen("/tmp/quest1-hands-mode.tmp", "w");
	if (!f)
		return;
	fprintf(f, "%s\n", mode);
	fclose(f);
	rename("/tmp/quest1-hands-mode.tmp", "/tmp/quest1-hands-mode");
}
