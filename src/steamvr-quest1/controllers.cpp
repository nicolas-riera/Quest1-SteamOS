// Touch controllers for driver_quest1.
//
// Monado (drivers/quest1) already exposes both Touch controllers as /interaction_profiles/oculus/
// touch_controller: orientation from each controller's IMU, position from an arm model hung off the
// head, buttons, trigger, squeeze, thumbstick and haptics. This file reads them through OpenXR
// actions on the driver's session and publishes them to SteamVR as two oculus_touch controllers with the
// Quest render models, so games see Touch controllers and their Touch bindings apply as is (user, 2026-11-07:
// they must stay Touch controllers). The dashboard uses our bindings (quest1_touch_vrcompositor_bindings.json),
// with the laser always shown (no gamepad mode: user, 2026-11-07, it does not suit these controllers).
//
// Orientation: Monado's controller orientation is the IMU frame. The aim pose is
//   aim = yaw * imu * imuToAim
// imuToAim comes from a two-pose calibration (PollCalibration, saved in
// ~/.config/quest1-controllers.txt) or defaults to rotX(40 deg), Monado's rift_s convention for the
// same Touch controllers. yaw aligns the aim heading with the head on the first pose and whenever
// the system button (menu / Oculus) is held for 1.2 s.
// SteamVR's device ("raw") pose is the Oculus driver's controller origin; the Quest render models
// give the OpenXR aim/grip poses in that frame ("openxr_aim" / "openxr_grip", 60 degrees apart), so
//   raw = aim * rotX(60) * inverse(openxr_grip)
// which goes in the qDriverFromHead/vecDriverFromHead part of the DriverPose_t.
// Position: Monado's when it is tracked (6DoF), otherwise our own arm model hung below the head
// (Monado's 3DoF controllers sit in a different tracking origin than its HMD).
//
// Live knobs (read every ~0.5 s) in /tmp/quest1-ctrl: "<default pitch deg> <velocity scale> <debug 0|1> <stream
// velocity scale>" (the scale of the velocities SteamVR predicts the poses to the display time with, 0 = no
// prediction; the second one while Steam Link VR streams, when the PC predicts them over its own 30-97 ms).

#include "controllers.h"
#include "battery.h"
#include "chaperone_frame.h"
#include "controller_kind.h"
#include "hand_device.h"
#include "hand_draw.h"
#include "hand_hold.h"
#include "hand_pace.h"
#include "hand_scroll.h"
#include "hands.h"
#include "quest_game.h"
#include "handviz_shm.h"
#include "../memguard/q1_menuhold.h"
#include "../q1track/q1hands_wake.h"
#include "../q1track/q1track_shm.h"
#include "../q1wmr/q1vtouch_hal_shm.h"
#include "../q1wmr/q1vtouch_model.h"
#include "quest1_ctrl_pose.h"
#include "quest1_hmd_pose.h"
#include "wmr.h"
#include "wmr_mode.h"

#include <pthread.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

using namespace vr;

static void CLog(const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	VRDriverLog()->Log(buf);
}

q1_ctrl_poses *Quest1SharedPoses()
{
	static q1_ctrl_poses *const page = [] {
		const int fd = open(Q1_CTRL_POSE_PATH, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
		void *m = fd >= 0 && ftruncate(fd, sizeof(q1_ctrl_poses)) == 0
		              ? mmap(nullptr, sizeof(q1_ctrl_poses), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
		              : MAP_FAILED;
		if (fd >= 0)
			close(fd);
		if (m == MAP_FAILED)
			return (q1_ctrl_poses *)nullptr; // (vrcompositor then draws the controllers itself)
		q1_ctrl_poses *t = (q1_ctrl_poses *)m;
		__atomic_store_n(&t->version, Q1_CTRL_POSE_VERSION, __ATOMIC_RELEASE);
		return t;
	}();
	return page;
}

void Quest1SharePose(int hand, bool wmr, const DriverPose_t &p, bool drawable)
{
	q1_ctrl_poses *t = Quest1SharedPoses();
	static std::mutex one; // (each kind has its thread, and the page one writer a hand)
	std::lock_guard<std::mutex> l(one);
	if (!t || wmr != Quest1WmrReplaces(hand))
		return;
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	q1_ctrl_pose s{};
	s.at_ns = ts.tv_sec * 1000000000ll + ts.tv_nsec + (int64_t)(p.poseTimeOffset * 1e9);
	s.valid = q1_ctrl_drawable(p.poseIsValid, p.deviceIsConnected, !drawable);
	const HmdQuaternion_t &q = p.qRotation, &d = p.qDriverFromHeadRotation;
	const float qf[4] = {(float)q.w, (float)q.x, (float)q.y, (float)q.z}, df[4] = {(float)d.w, (float)d.x, (float)d.y, (float)d.z};
	memcpy(s.q, qf, sizeof(qf));
	memcpy(s.dq, df, sizeof(df));
	for (int i = 0; i < 3; i++) {
		s.pos[i] = (float)p.vecPosition[i];
		s.vel[i] = (float)p.vecVelocity[i];
		s.ang[i] = (float)p.vecAngularVelocity[i];
		s.dt[i] = (float)p.vecDriverFromHeadTranslation[i];
	}
	q1_ctrl_put(t, hand, &s);
}

namespace {

using namespace q1hand; // the rigid-transform helpers (hand_draw.h)

double MonoSeconds()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// --- OpenXR entry points ---------------------------------------------------------------------------------

#define CTRL_XR_FUNCS(X)                                                                                               \
	X(xrStringToPath)                                                                                              \
	X(xrPathToString)                                                                                              \
	X(xrCreateActionSet)                                                                                           \
	X(xrDestroyActionSet)                                                                                          \
	X(xrCreateAction)                                                                                              \
	X(xrSuggestInteractionProfileBindings)                                                                         \
	X(xrAttachSessionActionSets)                                                                                   \
	X(xrCreateActionSpace)                                                                                         \
	X(xrDestroySpace)                                                                                              \
	X(xrSyncActions)                                                                                               \
	X(xrGetActionStateBoolean)                                                                                     \
	X(xrGetActionStateFloat)                                                                                       \
	X(xrGetActionStateVector2f)                                                                                    \
	X(xrGetActionStatePose)                                                                                        \
	X(xrGetCurrentInteractionProfile)                                                                              \
	X(xrLocateSpace)                                                                                               \
	X(xrCreateReferenceSpace)                                                                                      \
	X(xrApplyHapticFeedback)                                                                                       \
	X(xrStopHapticFeedback)

#define CTRL_DECLARE(name) PFN_##name c##name = nullptr;
CTRL_XR_FUNCS(CTRL_DECLARE)

// --- actions ------------------------------------------------------------------------------------------------

enum Act
{
	ACT_SYSTEM,
	ACT_PRIMARY, // A (right) / X (left)
	ACT_PRIMARY_TOUCH,
	ACT_SECONDARY, // B / Y
	ACT_SECONDARY_TOUCH,
	ACT_TRIGGER,
	ACT_TRIGGER_TOUCH,
	ACT_SQUEEZE,
	ACT_STICK,
	ACT_STICK_CLICK,
	ACT_STICK_TOUCH,
	ACT_THUMBREST_TOUCH,
	ACT_GRIP_POSE,
	ACT_HAPTIC,
	ACT_COUNT
};

struct ActDesc
{
	const char *name;
	XrActionType type;
	const char *path[2]; // left, right
};

const ActDesc kActs[ACT_COUNT] = {
    {"system", XR_ACTION_TYPE_BOOLEAN_INPUT, {"/user/hand/left/input/menu/click", "/user/hand/right/input/system/click"}},
    {"primary", XR_ACTION_TYPE_BOOLEAN_INPUT, {"/user/hand/left/input/x/click", "/user/hand/right/input/a/click"}},
    {"primary_touch", XR_ACTION_TYPE_BOOLEAN_INPUT, {"/user/hand/left/input/x/touch", "/user/hand/right/input/a/touch"}},
    {"secondary", XR_ACTION_TYPE_BOOLEAN_INPUT, {"/user/hand/left/input/y/click", "/user/hand/right/input/b/click"}},
    {"secondary_touch", XR_ACTION_TYPE_BOOLEAN_INPUT,
     {"/user/hand/left/input/y/touch", "/user/hand/right/input/b/touch"}},
    {"trigger", XR_ACTION_TYPE_FLOAT_INPUT,
     {"/user/hand/left/input/trigger/value", "/user/hand/right/input/trigger/value"}},
    {"trigger_touch", XR_ACTION_TYPE_BOOLEAN_INPUT,
     {"/user/hand/left/input/trigger/touch", "/user/hand/right/input/trigger/touch"}},
    {"squeeze", XR_ACTION_TYPE_FLOAT_INPUT,
     {"/user/hand/left/input/squeeze/value", "/user/hand/right/input/squeeze/value"}},
    {"stick", XR_ACTION_TYPE_VECTOR2F_INPUT,
     {"/user/hand/left/input/thumbstick", "/user/hand/right/input/thumbstick"}},
    {"stick_click", XR_ACTION_TYPE_BOOLEAN_INPUT,
     {"/user/hand/left/input/thumbstick/click", "/user/hand/right/input/thumbstick/click"}},
    {"stick_touch", XR_ACTION_TYPE_BOOLEAN_INPUT,
     {"/user/hand/left/input/thumbstick/touch", "/user/hand/right/input/thumbstick/touch"}},
    {"thumbrest_touch", XR_ACTION_TYPE_BOOLEAN_INPUT,
     {"/user/hand/left/input/thumbrest/touch", "/user/hand/right/input/thumbrest/touch"}},
    {"grip_pose", XR_ACTION_TYPE_POSE_INPUT, {"/user/hand/left/input/grip/pose", "/user/hand/right/input/grip/pose"}},
    {"haptic", XR_ACTION_TYPE_VIBRATION_OUTPUT, {"/user/hand/left/output/haptic", "/user/hand/right/output/haptic"}},
};

// --- SteamVR input components -------------------------------------------------------------------------

enum Comp
{
	C_SYSTEM_CLICK,
	C_SYSTEM_TOUCH,
	C_PRIMARY_CLICK, // a (right), x (left)
	C_PRIMARY_TOUCH,
	C_SECONDARY_CLICK, // b (right), y (left)
	C_SECONDARY_TOUCH,
	C_TRIGGER_VALUE,
	C_TRIGGER_TOUCH,
	C_GRIP_VALUE,
	C_GRIP_TOUCH,
	C_STICK_X,
	C_STICK_Y,
	C_STICK_CLICK,
	C_STICK_TOUCH,
	C_THUMBREST_TOUCH,
	C_MENU_CLICK, // left only: the menu button while a Quest game has it (quest_game.h)
	C_COUNT
};

// The poses a Touch controller's render model defines relative to /pose/raw (SteamVR's oculus_quest_controller_left
// .json; the right model mirrors x), given by the driver as pose components (IVRDriverInput_004) so that while a
// tracked hand is the device the pointer can leave the controller's frame (2026-12-04, docs/hand-tracking.md 13).
enum PoseComp
{
	PC_TIP,       //!< the dashboard's laser (quest1_touch_vrcompositor_bindings.json)
	PC_AIM,       //!< OpenXR's aim pose
	PC_XGRIP,     //!< OpenXR's grip pose
	PC_HANDGRIP,
	PC_COUNT
};
const char *const kPoseCompPath[PC_COUNT] = {"/pose/tip", "/pose/openxr_aim", "/pose/openxr_grip", "/pose/handgrip"};

//! the render model's pose of component c, left controller (the right one mirrors x); the Quest 2's model has only
//! its tip elsewhere (controller_kind.h)
Xform ModelPose(int c, bool left, bool quest2 = false)
{
	static const struct
	{
		double rotX;
		Vec t;
	} k[PC_COUNT] = {{-39.4, {0.00629, -0.02522, 0.03469}},
	                 {-39.4, {0.007, -0.03894766, 0.00949694}},
	                 {20.6, {0.007, -0.00182941, 0.1019482}},
	                 {5.037, {0.0, 0.003, 0.097}}};
	if (c == PC_TIP) {
		const q1kind::Tip tip = q1kind::LeftTip(quest2);
		return {RotX(tip.rotX), {left ? tip.x : -tip.x, tip.y, tip.z}};
	}
	return {RotX(k[c].rotX), {left ? k[c].t.x : -k[c].t.x, k[c].t.y, k[c].t.z}};
}

HmdMatrix34_t ToMatrix(const Xform &x)
{
	const Quat &q = x.r;
	HmdMatrix34_t m;
	m.m[0][0] = (float)(1 - 2 * (q.y * q.y + q.z * q.z));
	m.m[0][1] = (float)(2 * (q.x * q.y - q.z * q.w));
	m.m[0][2] = (float)(2 * (q.x * q.z + q.y * q.w));
	m.m[1][0] = (float)(2 * (q.x * q.y + q.z * q.w));
	m.m[1][1] = (float)(1 - 2 * (q.x * q.x + q.z * q.z));
	m.m[1][2] = (float)(2 * (q.y * q.z - q.x * q.w));
	m.m[2][0] = (float)(2 * (q.x * q.z - q.y * q.w));
	m.m[2][1] = (float)(2 * (q.y * q.z + q.x * q.w));
	m.m[2][2] = (float)(1 - 2 * (q.x * q.x + q.y * q.y));
	m.m[0][3] = (float)x.t.x;
	m.m[1][3] = (float)x.t.y;
	m.m[2][3] = (float)x.t.z;
	return m;
}

//! a small text file's content, empty when it cannot be read
std::string ReadSmall(const char *path)
{
	std::string s;
	if (FILE *f = fopen(path, "r")) {
		char buf[512];
		size_t n = fread(buf, 1, sizeof(buf), f);
		s.assign(buf, n);
		fclose(f);
	}
	return s;
}

//! Update thread: q1trackd's file, null without q1trackd. A new file at each start of it (rename): looked at every second.
const q1track_shm *Tracked(double now)
{
	static const q1track_shm *shm = nullptr;
	static ino_t ino = 0;
	static double lookAt = 0;
	if (now >= lookAt) {
		lookAt = now + 1.0;
		struct stat st;
		if (shm && (stat(Q1TRACK_SHM_PATH, &st) != 0 || st.st_ino != ino)) {
			munmap((void *)shm, sizeof(*shm));
			shm = nullptr;
		}
		const int fd = shm ? -1 : open(Q1TRACK_SHM_PATH, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			if (fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(q1track_shm)) {
				void *m = mmap(nullptr, sizeof(q1track_shm), PROT_READ, MAP_SHARED, fd, 0);
				if (m != MAP_FAILED)
					shm = (const q1track_shm *)m, ino = st.st_ino;
			}
			close(fd);
		}
	}
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	if (!shm || shm->magic != Q1TRACK_MAGIC || shm->version != Q1TRACK_VERSION ||
	    ts.tv_sec * 1000000000ll + ts.tv_nsec - __atomic_load_n(&shm->update_ns, __ATOMIC_ACQUIRE) > 1000000000ll)
		return nullptr;
	return shm;
}
//! The LED model Meta's service tracks a hand's controller with now: 0 without one (and with a q1trackd of before 2026-12-23)
unsigned TrackedLedModel(int hand, double now)
{
	const q1track_shm *t = Tracked(now);
	return t ? __atomic_load_n(&t->controller[hand].type, __ATOMIC_ACQUIRE) : 0;
}

//! Whose controller it is: 1 the Touch controller we make up for Meta's tracking (q1vtouch_model.h), 0 a real one, -1 there is none
int TrackedOurs(int hand, double now)
{
	const q1track_shm *t = Tracked(now);
	return t ? q1vtouch_tracked(__atomic_load_n(&t->controller[hand].id, __ATOMIC_ACQUIRE)) : -1;
}

//! Update thread: what q1wmrhal says of the Touch controllers it makes up for Meta's tracking (q1vtouch_hal_shm.h), null when it never
//! said anything. The file stays the same over the HAL's restarts (looked for every second until it is there, then every 5 s).
const q1vthal_shm *HalSaid(double now)
{
	static const q1vthal_shm *map = nullptr;
	static ino_t ino = 0;
	static double lookAt = 0;
	static q1vthal_shm last;
	static bool have = false;
	if (now >= lookAt) {
		lookAt = now + (map ? 5.0 : 1.0);
		struct stat st;
		const int fd = open(Q1VTHAL_SHM_PATH, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			if (fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(q1vthal_shm) && (!map || st.st_ino != ino)) {
				void *m = mmap(nullptr, sizeof(q1vthal_shm), PROT_READ, MAP_SHARED, fd, 0);
				if (m != MAP_FAILED) {
					if (map)
						munmap((void *)map, sizeof(*map));
					map = (const q1vthal_shm *)m, ino = st.st_ino;
				}
			}
			close(fd);
		}
	}
	q1vthal_shm s;
	if (q1vthal_read(map, &s))
		last = s, have = true;
	return have ? &last : nullptr;
}

// --- the SteamVR device ---------------------------------------------------------------------------------

static bool MetaTracking(); // controllers_xr.cpp

static_assert((int)SKELETON_PARTIAL == VRSkeletalTracking_Partial && (int)SKELETON_FULL == VRSkeletalTracking_Full, "hand_device.h");

class TouchController : public ITrackedDeviceServerDriver
{
public:
	//! `freeHand`: the device of the tracked hand, a Touch controller to every game but with no model, battery or press of its own
	TouchController(bool left, bool freeHand) : left(left), freeHand(freeHand) {}
	virtual ~TouchController() = default;

	const char *Serial() const { return SerialOf(freeHand, left); }

	EVRInitError Activate(uint32_t objectId) override
	{
		id = objectId;
		container = VRProperties()->TrackedDeviceToPropertyContainer(id);
		CVRPropertyHelpers *p = VRProperties();
		p->SetStringProperty(container, Prop_SerialNumber_String, Serial());
		p->SetStringProperty(container, Prop_ManufacturerName_String, "Oculus");
		p->SetStringProperty(container, Prop_TrackingSystemName_String, "quest1");
		ModelProperties();
		p->SetStringProperty(container, Prop_RegisteredDeviceType_String,
		                     (std::string("quest1/") + Serial()).c_str());
		p->SetStringProperty(container, Prop_InputProfilePath_String, "{quest1}/input/quest1_touch_profile.json");
		p->SetStringProperty(container, Prop_ControllerType_String, "oculus_touch");
		p->SetInt32Property(container, Prop_ControllerRoleHint_Int32,
		                    left ? TrackedControllerRole_LeftHand : TrackedControllerRole_RightHand);
		p->SetBoolProperty(container, Prop_DeviceProvidesBatteryStatus_Bool, false);
		p->SetBoolProperty(container, Prop_DeviceCanPowerOff_Bool, false);
		// Said of every controller until 2026-12-27, from the time of the IMU alone: SteamVR's OpenXR then gives a game the orientation as tracked and
		// the position as not valid, and the games that look at it drew no controllers (Pistol Whip, Gorilla Tag, Phantom: docs/quest-games.md)
		p->SetBoolProperty(container, Prop_WillDriftInYaw_Bool, !MetaTracking());
		// legacy (pre-SteamVR Input) API
		p->SetInt32Property(container, Prop_Axis0Type_Int32, k_eControllerAxis_Joystick);
		p->SetInt32Property(container, Prop_Axis1Type_Int32, k_eControllerAxis_Trigger);
		p->SetInt32Property(container, Prop_Axis2Type_Int32, k_eControllerAxis_Trigger);
		p->SetUint64Property(container, Prop_SupportedButtons_Uint64,
		                     ButtonMaskFromId(k_EButton_System) | ButtonMaskFromId(k_EButton_ApplicationMenu) |
		                         ButtonMaskFromId(k_EButton_Grip) | ButtonMaskFromId(k_EButton_A) |
		                         ButtonMaskFromId(k_EButton_SteamVR_Touchpad) |
		                         ButtonMaskFromId(k_EButton_SteamVR_Trigger));

		IVRDriverInput *in = VRDriverInput();
		// The Touch profile's components: system (left Menu, right Oculus button), X/Y on the left, A/B on the right
		const char *ab = left ? "x" : "a", *by = left ? "y" : "b";
		char path[64];
		in->CreateBooleanComponent(container, "/input/system/click", &comp[C_SYSTEM_CLICK]);
		in->CreateBooleanComponent(container, "/input/system/touch", &comp[C_SYSTEM_TOUCH]);
		if (left) // SteamVR binds an OpenXR game's menu/click here (vrserver 2026-12-24: "Invalid input type button::click
			// for path (/user/hand/left/input/menu)" without it)
			in->CreateBooleanComponent(container, "/input/menu/click", &comp[C_MENU_CLICK]);
		snprintf(path, sizeof(path), "/input/%s/click", ab);
		in->CreateBooleanComponent(container, path, &comp[C_PRIMARY_CLICK]);
		snprintf(path, sizeof(path), "/input/%s/touch", ab);
		in->CreateBooleanComponent(container, path, &comp[C_PRIMARY_TOUCH]);
		snprintf(path, sizeof(path), "/input/%s/click", by);
		in->CreateBooleanComponent(container, path, &comp[C_SECONDARY_CLICK]);
		snprintf(path, sizeof(path), "/input/%s/touch", by);
		in->CreateBooleanComponent(container, path, &comp[C_SECONDARY_TOUCH]);
		in->CreateScalarComponent(container, "/input/trigger/value", &comp[C_TRIGGER_VALUE], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedOneSided);
		in->CreateBooleanComponent(container, "/input/trigger/touch", &comp[C_TRIGGER_TOUCH]);
		in->CreateScalarComponent(container, "/input/grip/value", &comp[C_GRIP_VALUE], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedOneSided);
		in->CreateBooleanComponent(container, "/input/grip/touch", &comp[C_GRIP_TOUCH]);
		in->CreateScalarComponent(container, "/input/joystick/x", &comp[C_STICK_X], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedTwoSided);
		// The free hand's stick only scrolls (hand_scroll.h), and a fast hand needs more than a stick's full deflection. vrserver cuts the values of
		// the two units there are to 0..1 and -1..1, and takes those of any other as they come (read in the PC's, 1796954977): where the headset's
		// cuts them all the same, a fast drag goes less far.
		EVRScalarUnits asItComes = VRScalarUnits_NormalizedTwoSided;
		const int noneOfThem = 2;
		static_assert(sizeof(asItComes) == sizeof(noneOfThem), "EVRScalarUnits");
		memcpy(&asItComes, &noneOfThem, sizeof(asItComes));
		in->CreateScalarComponent(container, "/input/joystick/y", &comp[C_STICK_Y], VRScalarType_Absolute,
		                          freeHand ? asItComes : VRScalarUnits_NormalizedTwoSided);
		in->CreateBooleanComponent(container, "/input/joystick/click", &comp[C_STICK_CLICK]);
		in->CreateBooleanComponent(container, "/input/joystick/touch", &comp[C_STICK_TOUCH]);
		in->CreateBooleanComponent(container, "/input/thumbrest/touch", &comp[C_THUMBREST_TOUCH]);
		in->CreateHapticComponent(container, "/output/haptic", &haptic);
		{ // SteamVR's hand skeleton (docs/hand-tracking.md): the controller's hand, or Meta's tracked hand
			vr::VRBoneTransform_t grip[q1hands::kBones];
			const float gripCurl[5] = {0.3f, 0.7f, 0.8f, 0.8f, 0.8f};
			if (q1hands::CurledBones(left ? 0 : 1, gripCurl, grip)) {
				EVRInputError e = in->CreateSkeletonComponent(
				    container, left ? "/input/skeleton/left" : "/input/skeleton/right",
				    left ? "/skeleton/hand/left" : "/skeleton/hand/right", "/pose/raw",
				    (EVRSkeletalTrackingLevel)LevelOf(freeHand), grip,
				    q1hands::kBones, &skel);
				if (e != VRInputError_None) {
					CLog("quest1: %s skeleton component failed (%d)\n", left ? "left" : "right", (int)e);
					skel = k_ulInvalidInputComponentHandle;
				}
			} else {
				CLog("quest1: %s hand skeleton resources not found, no skeleton\n", left ? "left" : "right");
			}
		}
		for (int c = 0; c < PC_COUNT; c++) {
			EVRInputError e = in->CreatePoseComponent(container, kPoseCompPath[c], &poseComp[c]);
			if (e != VRInputError_None) {
				CLog("quest1: %s pose component %s failed (%d)\n", left ? "left" : "right", kPoseCompPath[c], (int)e);
				poseComp[c] = k_ulInvalidInputComponentHandle;
			}
		}
		for (float &v : last)
			v = NAN; // send everything once
		activated = true;
		ControllerPointer();
		if (!freeHand)
			Quest1BatteryAttach(left ? Quest1Battery_Left : Quest1Battery_Right, container); // battery.cpp, via Monado
		CLog("quest1: %s %s activated (device %u)\n", left ? "left" : "right", freeHand ? "free hand" : "Touch controller", id.load());
		return VRInitError_None;
	}

	void Deactivate() override
	{
		if (!freeHand)
			Quest1BatteryAttach(left ? Quest1Battery_Left : Quest1Battery_Right, k_ulInvalidPropertyContainer);
		activated = false;
		id = k_unTrackedDeviceIndexInvalid;
	}
	void EnterStandby() override {}
	void *GetComponent(const char *) override { return nullptr; }
	void DebugRequest(const char *, char *response, uint32_t size) override
	{
		if (size)
			response[0] = 0;
	}
	DriverPose_t GetPose() override
	{
		std::lock_guard<std::mutex> lock(poseMutex);
		return lastPose;
	}

	//! Update thread: a component value; only changes reach vrserver.
	void Set(Comp c, float v)
	{
		if (forced[c])
			v = forcedValue[c];
		if (muted)
			v = 0;
		Send(c, v);
	}
	void Send(Comp c, float v)
	{
		if (!activated || last[c] == v)
			return;
		last[c] = v;
		if (c == C_SYSTEM_CLICK && v != 0)
			menuhold_wake(); // it opens the dashboard as it is let go
		if (c == C_TRIGGER_VALUE || c == C_GRIP_VALUE || c == C_STICK_X || c == C_STICK_Y)
			VRDriverInput()->UpdateScalarComponent(comp[c], v, 0);
		else
			VRDriverInput()->UpdateBooleanComponent(comp[c], v != 0, 0);
	}
	//! What SteamVR has of a control, a simulated press included
	float Sent(Comp c) const { return std::max(0.f, last[c]); }

	//! Update thread: the hand skeleton (31 bones, parent space), for both motion ranges
	void UpdateSkeleton(const vr::VRBoneTransform_t *bones)
	{
		if (!activated || skel == k_ulInvalidInputComponentHandle)
			return;
		VRDriverInput()->UpdateSkeletonComponent(skel, VRSkeletalMotionRange_WithController, bones, q1hands::kBones);
		VRDriverInput()->UpdateSkeletonComponent(skel, VRSkeletalMotionRange_WithoutController, bones, q1hands::kBones);
	}
	//! Update thread: the pointer (tip and OpenXR's aim) at `inRaw`, relative to /pose/raw, while a tracked hand is
	//! the device. The grip poses stay the render model's: the raw pose is then a controller held by the hand.
	void HandPointer(const Xform &inRaw)
	{
		if (!activated)
			return;
		HmdMatrix34_t m = ToMatrix(inRaw);
		for (int c : {PC_TIP, PC_AIM})
			if (poseComp[c] != k_ulInvalidInputComponentHandle)
				VRDriverInput()->UpdatePoseComponent(poseComp[c], &m, 0);
		pointerOnHand = true;
	}
	//! Update thread: every pose component back to the controller's own (its render model's)
	void ControllerPointer()
	{
		if (!activated)
			return;
		for (int c = 0; c < PC_COUNT; c++)
			if (poseComp[c] != k_ulInvalidInputComponentHandle) {
				HmdMatrix34_t m = ToMatrix(ModelPose(c, left, quest2));
				VRDriverInput()->UpdatePoseComponent(poseComp[c], &m, 0);
			}
		pointerOnHand = false;
	}
	//! The name and the render model of the controller the hand holds
	void ModelProperties()
	{
		CVRPropertyHelpers *p = VRProperties();
		p->SetStringProperty(container, Prop_ModelNumber_String, q1kind::ModelNumber(quest2, left));
		// QUEST1_CTRL_MODEL=none: no render model (performance tests); otherwise our copy of Oculus' own when
		// mkrendermodel.py made it: with the part "status" (statusmesh.py), and the Oculus logo on the Quest 1's button.
		const char *model = getenv("QUEST1_CTRL_MODEL");
		bool noModel = model && strcmp(model, "none") == 0;
		const std::string own = q1kind::OwnRenderModel(quest2, left);
		const bool ours = access(("/opt/quest1-steamvr/quest1/resources/rendermodels/" + own + "/" + own + ".json").c_str(), R_OK) == 0;
		modelName = noModel ? "" : ours ? "{quest1}" + own : q1kind::RenderModel(quest2, left);
		// (the free hand's goes a moment later, Publish)
		p->SetStringProperty(container, Prop_RenderModelName_String, modelName.c_str());
	}
	//! Update thread: the hand now holds a Quest 2 controller, or a Quest 1 one (the device and its serial stay)
	void SetQuest2(bool q2)
	{
		if (q2 == quest2)
			return;
		quest2 = q2;
		CLog("quest1: %s hand: Quest %d controller\n", left ? "left" : "right", q2 ? 2 : 1);
		if (!activated)
			return; // Activate reads it
		ModelProperties();
		if (!pointerOnHand)
			ControllerPointer();
	}
	//! Update thread: the hand's other device takes over: nothing pressed, not connected
	void Park()
	{
		if (!added || parked)
			return;
		parked = activated; // (SteamVR may still be adding it: again at the next update)
		for (int c = 0; c < C_COUNT; c++)
			Send((Comp)c, 0);
		DriverPose_t p{};
		p.qWorldFromDriverRotation.w = p.qDriverFromHeadRotation.w = p.qRotation.w = 1;
		p.result = TrackingResult_Running_OutOfRange;
		Give(p);
	}

	//! The device is given to SteamVR once it has been connected for a second (at once for a simulated press), not at
	//! start-up: one that never connects, or whose place a WMR controller takes, is no device in SteamVR at all (user,
	//! 2026-12-19: a Touch controller was shown on the WMR one).
	void Publish(const DriverPose_t &p, bool addNow = false)
	{
		if (!added) {
			const double now = MonoSeconds();
			if (!p.deviceIsConnected)
				connectedAt = 0;
			else if (connectedAt == 0)
				connectedAt = now;
			if (!p.deviceIsConnected || (!addNow && !freeHand && now - connectedAt < 1.0))
				return;
			added = true;
			if (!VRServerDriverHost()->TrackedDeviceAdded(Serial(), TrackedDeviceClass_Controller, this))
				CLog("quest1: TrackedDeviceAdded refused the %s controller\n", left ? "left" : "right");
		}
		parked = false;
		if (freeHand) { // no model: q1handviz draws it, and Encore knows it by that (encore/free_hands.h)
			const double now = MonoSeconds();
			if (model.Step(now, activated))
				VRProperties()->SetStringProperty(container, Prop_RenderModelName_String, "");
			if (!model.Seen(now)) {
				DriverPose_t unseen = p;
				unseen.poseIsValid = false;
				unseen.result = TrackingResult_Running_OutOfRange;
				Give(unseen);
				return;
			}
		}
		Quest1SharePose(left ? 0 : 1, false, p, !pointerOnHand); // (the connected device's alone: the page has one place a hand)
		Give(p);
	}
	void Give(const DriverPose_t &p)
	{
		{
			std::lock_guard<std::mutex> lock(poseMutex);
			lastPose = p;
		}
		// id read once: Deactivate (another thread) sets it invalid after clearing `activated` (2026-12-12 review)
		const uint32_t dev = id.load();
		if (activated && dev != k_unTrackedDeviceIndexInvalid)
			VRServerDriverHost()->TrackedDevicePoseUpdated(dev, p, sizeof(p));
	}

	const bool left, freeHand;
	std::atomic<bool> activated{false};
	bool muted = false; //!< a WMR controller has its place: nothing pressed, update thread only
	bool forced[C_COUNT] = {}; //!< debug: Comps held at forcedValue (simulated presses), update thread only
	float forcedValue[C_COUNT] = {};
	std::atomic<uint32_t> id{k_unTrackedDeviceIndexInvalid};
	PropertyContainerHandle_t container = k_ulInvalidPropertyContainer;
	VRInputComponentHandle_t haptic = k_ulInvalidInputComponentHandle;
	VRInputComponentHandle_t skel = k_ulInvalidInputComponentHandle;
	VRInputComponentHandle_t poseComp[PC_COUNT] = {k_ulInvalidInputComponentHandle, k_ulInvalidInputComponentHandle,
	                                               k_ulInvalidInputComponentHandle, k_ulInvalidInputComponentHandle};
	bool pointerOnHand = false; //!< update thread: tip and aim follow the tracked hand's pointer
	std::string modelName;
	std::atomic<bool> quest2{false}; //!< SetQuest2

private:
	VRInputComponentHandle_t comp[C_COUNT] = {};
	float last[C_COUNT];
	bool added = false; //!< update thread: SteamVR has it
	bool parked = false; //!< update thread: Park done
	double connectedAt = 0;
	ModelTakenAway model; //!< update thread, the free hand's
	std::mutex poseMutex;
	DriverPose_t lastPose{};
};

#include "controllers_xr.cpp"
#include "controllers_update.cpp"

void State::Loop()
{
	pthread_setname_np(pthread_self(), "quest1 ctrl");
	bool wasFocused = true;
	XrPath profile[2] = {XR_NULL_PATH, XR_NULL_PATH};
	// Every tick is ~5 Monado IPC calls on the connection the frame thread also uses: at 250 Hz
	// they starved it (SteamVR 40 -> 13 fps). SteamVR extrapolates poses with the velocities.
	int hz = 90;
	if (const char *e = getenv("QUEST1_CTRL_HZ"))
		hz = atoi(e) > 0 ? atoi(e) : hz;
	const auto period = std::chrono::microseconds(1000000 / hz);
	// Not worn (Monado keeps /tmp/quest1-unworn while the proximity sensor is uncovered): 10 ticks a second.
	// 2026-12-05, headset put down with the controllers off: at 90 Hz this thread took 7.8 % of a core, and its IPC
	// calls most of Monado's busiest thread (an IPC client thread, 12.5 %, nearly all socket syscalls). Put on, Monado
	// removes the file at once and the next tick, at most 0.1 s later, is back at full rate.
	const auto unwornPeriod = std::max(period, std::chrono::microseconds(100000));
	double knobsAt = 0, calibAt = 0, pressAt = 0, profileAt = 0, gameAt = 0;
	// The hands mode: woken by each new hand sample (2026-12-23, docs/hand-tracking.md "Woken by each sample"; looked for
	// at 90 Hz here and in q1handsd, a sample was ~11 ms older when used). Without q1handsd's file, or with nobody
	// counting in it, the loop runs at its own rate: every wait ends when the next update is due.
	const q1hands_wake *wake = nullptr;
	uint32_t samples = 0;
	double wakeTried = 0;
	HandPace pace;
	for (bool unworn = false; running;) {
		const bool hands = wantHands && systemHands && !unworn;
		if (hands && !wake && MonoSeconds() - wakeTried > 1) {
			wakeTried = MonoSeconds();
			if ((wake = q1hands_wake_map(Q1HANDS_WAKE_PATH, 0))) {
				samples = __atomic_load_n(&wake->samples, __ATOMIC_ACQUIRE);
				CLog("quest1: hands: woken by each sample (%s)\n", Q1HANDS_WAKE_PATH);
			}
		}
		if (hands && wake) {
			const bool woken = q1hands_wake_wait(&wake->samples, samples, (int64_t)(pace.due * 1e9));
			samples = __atomic_load_n(&wake->samples, __ATOMIC_ACQUIRE);
			pace.Ran(MonoSeconds(), woken);
		} else {
			// (a new pose just before the layer draws the controllers for a vsync: at 90 a second of its own, one picture in eight of 104 had
			// none, and the others poses of any age up to 11 ms: quest1_ctrl_pose.h)
			const int64_t at = MonoNs(), next = q1_ctrl_next(Quest1SharedPoses(), at, period.count() * 1000ll);
			std::this_thread::sleep_for(unworn ? std::chrono::nanoseconds(unwornPeriod) : std::chrono::nanoseconds(next - at));
		}
		unworn = access("/tmp/quest1-unworn", F_OK) == 0;
		worn = !unworn;
		double now = MonoSeconds();
		if (now >= gameAt) { // a file and a line of /proc, a few times a second
			gameAt = now + 0.3;
			char path[48];
			snprintf(path, sizeof(path), "/run/user/%u/encore-game", getuid());
			questGame = q1game::Runs(path);
		}
		if (now >= knobsAt) {
			knobsAt = now + 1.0;
			ReadKnobs();
		}
		if (now >= calibAt) {
			calibAt = now + 0.25;
			PollCalibration();
		}
		if (now >= pressAt) {
			pressAt = now + 1.0 / 16;
			PollPress();
		}

		XrActiveActionSet active{set, XR_NULL_PATH};
		XrActionsSyncInfo si{XR_TYPE_ACTIONS_SYNC_INFO};
		si.countActiveActionSets = 1;
		si.activeActionSets = &active;
		XrResult r = cxrSyncActions(xr.session, &si);
		bool focused = r == XR_SUCCESS;
		if (focused != wasFocused)
			CLog("quest1: controllers: input %s (xrSyncActions %d)\n", focused ? "focused" : "not focused", (int)r);
		wasFocused = focused;

		UpdateKinds(now);

		if (now >= profileAt) {
			profileAt = now + 3.0;
			// log the interaction profile Monado picked for each hand
			for (int h = 0; h < 2; h++) {
				XrInteractionProfileState ps{XR_TYPE_INTERACTION_PROFILE_STATE};
				if (XR_SUCCEEDED(cxrGetCurrentInteractionProfile(xr.session, hand[h], &ps)) &&
				    ps.interactionProfile != profile[h]) {
					profile[h] = ps.interactionProfile;
					char name[XR_MAX_PATH_LENGTH] = "(none)";
					uint32_t n = 0;
					if (profile[h] != XR_NULL_PATH)
						cxrPathToString(xr.instance, profile[h], sizeof(name), &n, name);
					CLog("quest1: %s hand interaction profile: %s\n", h ? "right" : "left", name);
				}
			}
		}
		XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
		bool headValid = XR_SUCCEEDED(cxrLocateSpace(view, xr.local, xr.now(), &head)) &&
		                 (head.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
		bool headTracked = headValid && (head.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT);
		for (int h = 0; h < 2; h++)
			UpdateHand(h, now, head.pose, headValid, headTracked);
		UpdateMode(now);
	}
}

} // namespace

bool Quest1Controllers::Init(const ControllerXr &xr)
{
	if (getenv("QUEST1_CONTROLLERS") && atoi(getenv("QUEST1_CONTROLLERS")) == 0) {
		CLog("quest1: controllers disabled (QUEST1_CONTROLLERS=0)\n");
		return false;
	}
	State *s = new State;
	s->xr = xr;
	if (const char *pitch = getenv("QUEST1_CTRL_PITCH"))
		s->pitchDeg = (float)atof(pitch);
#define CTRL_LOAD(name)                                                                                                \
	if (XR_FAILED(xr.getProcAddr(xr.instance, #name, (PFN_xrVoidFunction *)&c##name))) {                          \
		CLog("quest1: controllers: no %s\n", #name);                                                           \
		delete s;                                                                                              \
		return false;                                                                                          \
	}
	CTRL_XR_FUNCS(CTRL_LOAD)

	XrActionSetCreateInfo sci{XR_TYPE_ACTION_SET_CREATE_INFO};
	strcpy(sci.actionSetName, "steamvr_touch");
	strcpy(sci.localizedActionSetName, "SteamVR Touch controllers");
	if (!Check(cxrCreateActionSet(xr.instance, &sci, &s->set), "xrCreateActionSet")) {
		delete s;
		return false;
	}
	cxrStringToPath(xr.instance, "/user/hand/left", &s->hand[0]);
	cxrStringToPath(xr.instance, "/user/hand/right", &s->hand[1]);
	XrActionSuggestedBinding bindings[ACT_COUNT * 2];
	uint32_t nb = 0;
	for (int a = 0; a < ACT_COUNT; a++) {
		XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
		strcpy(ci.actionName, kActs[a].name);
		strcpy(ci.localizedActionName, kActs[a].name);
		ci.actionType = kActs[a].type;
		ci.countSubactionPaths = 2;
		ci.subactionPaths = s->hand;
		if (!Check(cxrCreateAction(s->set, &ci, &s->act[a]), kActs[a].name)) {
			cxrDestroyActionSet(s->set);
			delete s;
			return false;
		}
		for (int h = 0; h < 2; h++) {
			bindings[nb].action = s->act[a];
			cxrStringToPath(xr.instance, kActs[a].path[h], &bindings[nb].binding);
			nb++;
		}
	}
	XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
	cxrStringToPath(xr.instance, "/interaction_profiles/oculus/touch_controller", &sb.interactionProfile);
	sb.suggestedBindings = bindings;
	sb.countSuggestedBindings = nb;
	XrSessionActionSetsAttachInfo ai{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
	ai.countActionSets = 1;
	ai.actionSets = &s->set;
	if (!Check(cxrSuggestInteractionProfileBindings(xr.instance, &sb), "xrSuggestInteractionProfileBindings") ||
	    !Check(cxrAttachSessionActionSets(xr.session, &ai), "xrAttachSessionActionSets")) {
		cxrDestroyActionSet(s->set);
		delete s;
		return false;
	}
	for (int h = 0; h < 2; h++) {
		XrActionSpaceCreateInfo asci{XR_TYPE_ACTION_SPACE_CREATE_INFO};
		asci.action = s->act[ACT_GRIP_POSE];
		asci.subactionPath = s->hand[h];
		asci.poseInActionSpace.orientation.w = 1;
		if (!Check(cxrCreateActionSpace(xr.session, &asci, &s->grip[h]), "xrCreateActionSpace")) {
			cxrDestroyActionSet(s->set);
			delete s;
			return false;
		}
	}

	XrReferenceSpaceCreateInfo rsci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
	rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
	rsci.poseInReferenceSpace.orientation.w = 1;
	if (!Check(cxrCreateReferenceSpace(xr.session, &rsci, &s->view), "xrCreateReferenceSpace")) {
		cxrDestroyActionSet(s->set);
		delete s;
		return false;
	}
	s->LoadCalibration();

	for (int h = 0; h < 2; h++)
		s->dev[h] = new TouchController(h == 0, false), s->freeHand[h] = new TouchController(h == 0, true); // given to SteamVR once connected (Publish)
	s->running = true;
	s->thread = std::thread(&State::Loop, s);
	g_state = s;
	CLog("quest1: Touch controllers: OpenXR actions attached, aim pitch %.1f deg\n", (float)s->pitchDeg);
	return true;
}

void Quest1Controllers::Shutdown()
{
	State *s = g_state;
	if (!s)
		return;
	s->running = false;
	if (s->thread.joinable())
		s->thread.join();
	for (int h = 0; h < 2; h++)
		if (s->grip[h])
			cxrDestroySpace(s->grip[h]);
	if (s->view)
		cxrDestroySpace(s->view);
	if (s->set)
		cxrDestroyActionSet(s->set);
	// the devices belong to vrserver until the driver is unloaded
	for (int h = 0; h < 2; h++)
		delete s->dev[h], delete s->freeHand[h];
	g_state = nullptr;
	delete s;
}

void Quest1Controllers::OnEvent(const VREvent_t &e)
{
	State *s = g_state;
	if (s && e.eventType == VREvent_DashboardActivated)
		s->dashboard = true;
	else if (s && e.eventType == VREvent_DashboardDeactivated)
		s->dashboard = false;
	if (!s || e.eventType != VREvent_Input_HapticVibration)
		return;
	const VREvent_HapticVibration_t &hv = e.data.hapticVibration;
	for (int h = 0; h < 2; h++) {
		if (!s->dev[h] || hv.containerHandle != s->dev[h]->container)
			continue;
		// In hands mode this device is the controller lying put down (the free hand's pulses are for nobody): SteamVR's haptic pulses (the
		// dashboard's laser on hover) went to the controllers on the table (user, 2026-12-01)
		if (s->wantHands || s->hands[h].handActive)
			return;
		XrHapticActionInfo hai{XR_TYPE_HAPTIC_ACTION_INFO};
		hai.action = s->act[ACT_HAPTIC];
		hai.subactionPath = s->hand[h];
		if (hv.fAmplitude <= 0) {
			cxrStopHapticFeedback(s->xr.session, &hai);
			return;
		}
		XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};
		v.amplitude = hv.fAmplitude > 1 ? 1 : hv.fAmplitude;
		v.duration = hv.fDurationSeconds > 0 ? (XrDuration)(hv.fDurationSeconds * 1e9) : XR_MIN_HAPTIC_DURATION;
		v.frequency = hv.fFrequency > 0 ? hv.fFrequency : XR_FREQUENCY_UNSPECIFIED;
		cxrApplyHapticFeedback(s->xr.session, &hai, (XrHapticBaseHeader *)&v);
		if (s->debug)
			CLog("quest1: haptic %s %.3f s amp %.2f freq %.0f\n", h ? "R" : "L", hv.fDurationSeconds, hv.fAmplitude,
			     hv.fFrequency);
		return;
	}
}

//! Steam's "Identify" button on the Add controllers page (src/q1pairing): a short buzz on one controller.
void Quest1Controllers::Identify(int hand)
{
	State *s = g_state;
	if (!s || hand < 0 || hand > 1)
		return;
	XrHapticActionInfo hai{XR_TYPE_HAPTIC_ACTION_INFO};
	hai.action = s->act[ACT_HAPTIC];
	hai.subactionPath = s->hand[hand];
	XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};
	v.amplitude = 0.6f;
	v.duration = 400000000; // 0.4 s
	v.frequency = XR_FREQUENCY_UNSPECIFIED;
	cxrApplyHapticFeedback(s->xr.session, &hai, (XrHapticBaseHeader *)&v);
	CLog("quest1: identify buzz %s\n", hand ? "R" : "L");
}

//! From RunFrame: q1pairing leaves "left" or "right" in /run/q1pairing/identify to ask for an identify buzz.
void Quest1Controllers::PollRequests()
{
	static std::chrono::steady_clock::time_point next;
	const auto now = std::chrono::steady_clock::now();
	if (!g_state || now < next)
		return;
	next = now + std::chrono::milliseconds(200);
	const char *path = "/run/q1pairing/identify";
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char buf[16] = {};
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	unlink(path);
	if (n && !strncmp(buf, "left", 4))
		Identify(0);
	else if (n && !strncmp(buf, "right", 5))
		Identify(1);
}
