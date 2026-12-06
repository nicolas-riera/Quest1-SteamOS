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
#include "hands.h"
#include "handviz_shm.h"
#include "quest1_hmd_pose.h"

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

// --- small rigid-transform helpers ---------------------------------------------------------------------

namespace {

struct Quat
{
	double w = 1, x = 0, y = 0, z = 0;
};
struct Vec
{
	double x = 0, y = 0, z = 0;
};
struct Xform
{
	Quat r;
	Vec t;
};

Quat Mul(const Quat &a, const Quat &b)
{
	return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
	        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
Quat Conj(const Quat &q) { return {q.w, -q.x, -q.y, -q.z}; }
Vec Rotate(const Quat &q, const Vec &v)
{
	// v + 2w(u x v) + 2u x (u x v)
	Vec u{q.x, q.y, q.z};
	Vec c{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
	Vec cc{u.y * c.z - u.z * c.y, u.z * c.x - u.x * c.z, u.x * c.y - u.y * c.x};
	return {v.x + 2 * (q.w * c.x + cc.x), v.y + 2 * (q.w * c.y + cc.y), v.z + 2 * (q.w * c.z + cc.z)};
}
Quat RotX(double deg)
{
	double h = deg * M_PI / 360.0;
	return {cos(h), sin(h), 0, 0};
}
Xform Compose(const Xform &a, const Xform &b)
{
	Vec t = Rotate(a.r, b.t);
	return {Mul(a.r, b.r), {t.x + a.t.x, t.y + a.t.y, t.z + a.t.z}};
}
Xform Inverse(const Xform &a)
{
	Quat c = Conj(a.r);
	Vec t = Rotate(c, a.t);
	return {c, {-t.x, -t.y, -t.z}};
}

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

//! the render model's pose of component c, left controller (the right one mirrors x)
Xform ModelPose(int c, bool left)
{
	static const struct
	{
		double rotX;
		Vec t;
	} k[PC_COUNT] = {{-39.4, {0.00629, -0.02522, 0.03469}},
	                 {-39.4, {0.007, -0.03894766, 0.00949694}},
	                 {20.6, {0.007, -0.00182941, 0.1019482}},
	                 {5.037, {0.0, 0.003, 0.097}}};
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

// --- the SteamVR device ---------------------------------------------------------------------------------

class TouchController : public ITrackedDeviceServerDriver
{
public:
	explicit TouchController(bool left) : left(left) {}
	virtual ~TouchController() = default;

	const char *Serial() const { return left ? "QUEST1-Touch-Left" : "QUEST1-Touch-Right"; }

	EVRInitError Activate(uint32_t objectId) override
	{
		id = objectId;
		container = VRProperties()->TrackedDeviceToPropertyContainer(id);
		CVRPropertyHelpers *p = VRProperties();
		p->SetStringProperty(container, Prop_ModelNumber_String,
		                     left ? "Oculus Quest (Left Controller)" : "Oculus Quest (Right Controller)");
		p->SetStringProperty(container, Prop_SerialNumber_String, Serial());
		p->SetStringProperty(container, Prop_ManufacturerName_String, "Oculus");
		p->SetStringProperty(container, Prop_TrackingSystemName_String, "quest1");
		// QUEST1_CTRL_MODEL=none: no render model (performance tests); otherwise Oculus' own
		// The right one is our copy when mkrendermodel.py made it: SteamVR's has the menu button's glyph on the
		// Oculus button.
		const char *model = getenv("QUEST1_CTRL_MODEL");
		bool noModel = model && strcmp(model, "none") == 0;
		struct stat st;
		bool ours = !left && stat("/opt/quest1-steamvr/quest1/resources/rendermodels/quest1_controller_right/"
		                          "quest1_controller_right.json", &st) == 0;
		modelName = noModel ? "" : left ? "oculus_quest_controller_left"
		            : ours ? "{quest1}quest1_controller_right" : "oculus_quest_controller_right";
		handModel = false;
		p->SetStringProperty(container, Prop_RenderModelName_String, modelName.c_str());
		p->SetStringProperty(container, Prop_RegisteredDeviceType_String,
		                     left ? "quest1/QUEST1-Touch-Left" : "quest1/QUEST1-Touch-Right");
		p->SetStringProperty(container, Prop_InputProfilePath_String, "{quest1}/input/quest1_touch_profile.json");
		p->SetStringProperty(container, Prop_ControllerType_String, "oculus_touch");
		p->SetInt32Property(container, Prop_ControllerRoleHint_Int32,
		                    left ? TrackedControllerRole_LeftHand : TrackedControllerRole_RightHand);
		p->SetBoolProperty(container, Prop_DeviceProvidesBatteryStatus_Bool, false);
		p->SetBoolProperty(container, Prop_DeviceCanPowerOff_Bool, false);
		p->SetBoolProperty(container, Prop_WillDriftInYaw_Bool, true);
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
		in->CreateScalarComponent(container, "/input/joystick/y", &comp[C_STICK_Y], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedTwoSided);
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
				    left ? "/skeleton/hand/left" : "/skeleton/hand/right", "/pose/raw", VRSkeletalTracking_Full, grip,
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
		Quest1BatteryAttach(left ? Quest1Battery_Left : Quest1Battery_Right, container); // battery.cpp, via Monado
		CLog("quest1: %s Touch controller activated (device %u)\n", left ? "left" : "right", id);
		return VRInitError_None;
	}

	void Deactivate() override
	{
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
		if (!activated || last[c] == v)
			return;
		last[c] = v;
		if (c == C_TRIGGER_VALUE || c == C_GRIP_VALUE || c == C_STICK_X || c == C_STICK_Y)
			VRDriverInput()->UpdateScalarComponent(comp[c], v, 0);
		else
			VRDriverInput()->UpdateBooleanComponent(comp[c], v != 0, 0);
	}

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
				HmdMatrix34_t m = ToMatrix(ModelPose(c, left));
				VRDriverInput()->UpdatePoseComponent(poseComp[c], &m, 0);
			}
		pointerOnHand = false;
	}
	//! The render model: the controller's, or none while the tracked hand is the device (the hand has none)
	void SetHandModel(bool handOnly)
	{
		if (!activated || handOnly == handModel)
			return;
		handModel = handOnly;
		VRProperties()->SetStringProperty(container, Prop_RenderModelName_String, handOnly ? "" : modelName.c_str());
	}

	void Publish(const DriverPose_t &p)
	{
		{
			std::lock_guard<std::mutex> lock(poseMutex);
			lastPose = p;
		}
		if (activated)
			VRServerDriverHost()->TrackedDevicePoseUpdated(id, p, sizeof(p));
	}

	const bool left;
	std::atomic<bool> activated{false};
	bool forced[C_COUNT] = {}; //!< debug: Comps held at forcedValue (simulated presses), update thread only
	float forcedValue[C_COUNT] = {};
	uint32_t id = k_unTrackedDeviceIndexInvalid;
	PropertyContainerHandle_t container = k_ulInvalidPropertyContainer;
	VRInputComponentHandle_t haptic = k_ulInvalidInputComponentHandle;
	VRInputComponentHandle_t skel = k_ulInvalidInputComponentHandle;
	VRInputComponentHandle_t poseComp[PC_COUNT] = {k_ulInvalidInputComponentHandle, k_ulInvalidInputComponentHandle,
	                                               k_ulInvalidInputComponentHandle, k_ulInvalidInputComponentHandle};
	bool pointerOnHand = false; //!< update thread: tip and aim follow the tracked hand's pointer
	std::string modelName;
	bool handModel = false;

private:
	VRInputComponentHandle_t comp[C_COUNT] = {};
	float last[C_COUNT];
	std::mutex poseMutex;
	DriverPose_t lastPose{};
};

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
	Vec lastHandPos;
	double lastHandT = 0;
	Vec handVel;
	bool haveHandVel = false;
	Quat lastHandRot;  //!< the wrist's rotation at lastHandT (world)
	Vec handAngVel;    //!< world, rad/s
	Xform handDfh;     //!< the raw pose (a controller held by the hand) in the wrist's frame, per hand sample
	int64_t lastSampleNs = 0;
	OneEuro ptrPos, ptrDir; //!< the pointer's origin and direction, filtered per hand sample
	Vec ptrPosF, ptrDirF{0, 0, -1};
	// the controller itself, for the hands / controllers switch (State::UpdateMode)
	bool touched = false;     //!< a button, the trigger, the grip or the stick is pressed, pushed or touched
	const char *touchedWhat = "";
	bool ctrlAwake = false;   //!< it reports a pose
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
	//! (30-97 ms); at half the rate a fast turn lagged behind the hand, ~20 deg at 500 deg/s (user, 2026-12-06: up
	//! to ~46 deg off during fast moves, with the rate also in the wrong frame then)
	std::atomic<float> streamVelocities{1.0f};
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

/*
 * Hands or controllers (user, 2026-12-01: the switch must be sure the controllers are put down, and come back the
 * moment one is picked up). Meta's Quest 1 cameras serve one or the other (docs/hand-tracking.md), so this decides
 * and q1handsd switches the system:
 * - to hands when both controllers lie still (under kQuietAngular, or asleep) with nothing pressed, pushed or touched
 *   for kQuietS. Each controller's last tracked position is kept as where it was put down; until a hand is seen
 *   in front of the user and away from those places (not holding a controller), the controllers stay shown where
 *   they lie (UpdateHand).
 * - back to controllers as soon as one is touched (any capacitive sensor, button, trigger, grip or stick) or turns
 *   faster than kPickupAngular for two updates in a row. In hands mode the controllers sleep: both come from
 *   libossdk through q1handsd, a touch as the start of a use (controller_events), never a level.
 * - a try that ends without any hand having become a device is not made again before a controller moves (user,
 *   2026-12-02: holding a controller still, the mode went back and forth every second).
 */
// A controller lying on a table turns at 0.00-0.01 rad/s (Meta's tracking, awake); held still in a hand, ~0.05
// (worn, 2026-12-02: with 0.10 a controller held still went to hands mode). Asleep (Meta's tracking stops a still
// controller after a while): put down for sure.
constexpr double kQuietAngular = 0.03; // rad/s, every update of the window
constexpr double kQuietS = 2.0;        // awake
constexpr double kQuietAsleepS = 1.5;
constexpr double kPickupAngular = 0.5; // rad/s (~30 deg/s)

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
	auto toHands = [&](const char *why) {
		wantHands = true;
		wantChangedAt = now;
		manualHands = false;
		for (Hand &c : hands) {
			c.restPos = c.lastCtrlPos;
			c.haveRest = c.haveCtrlPos;
			c.everActive = false;
			c.moveTicks = 0;
			c.eventsBaseSet = false;
		}
		CLog("quest1: hands: %s (left %s, right %s): hands\n", why, hands[0].ctrlAwake ? "awake" : "asleep",
		     hands[1].ctrlAwake ? "awake" : "asleep");
	};
	auto toControllers = [&](int h, const char *why) {
		wantHands = false;
		manualHands = false;
		wantChangedAt = now;
		CLog("quest1: hands: %s%s: controllers\n", h < 0 ? "" : h ? "right controller " : "left controller ", why);
		// a try in which no hand became a device: none again before a controller moves (user, 2026-12-02: a
		// controller held still went back and forth every second)
		if (autoSwitch && !hands[0].everActive && !hands[1].everActive) {
			handsArmed = false;
			CLog("quest1: hands: no hand was taken: waiting for a controller to move before trying again\n");
		}
		for (Hand &x : hands) {
			x.handActive = false;
			x.quietSince = 0;
			x.seenTracked = false; // shown once the cameras track it again
		}
	};
	if (!autoSwitch) {
		// manual (2026-12-04, user): the quick menu's button switches either way; a press or a touch on a controller
		// also brings the controllers back (motion does not: a controller knocked on the table must not)
		if (!wantHands && request == 1) {
			toHands("asked from the quick menu");
			manualHands = true;
			handsCooldownUntil = now + 3.0;
		} else if (wantHands && request == 2) {
			toControllers(-1, "asked from the quick menu");
		} else if (wantHands) {
			for (int h = 0; h < 2; h++)
				if (hands[h].touched && now >= handsCooldownUntil) {
					toControllers(h, hands[h].touchedWhat);
					break;
				}
		}
		PublishWant(wantHands);
		PublishMode(wantHands ? "hands" : "controllers");
		return;
	}
	if (!wantHands) {
		bool quiet = true;
		for (int h = 0; h < 2; h++) {
			Hand &c = hands[h];
			bool q = !c.touched && (!c.ctrlAwake || c.angSpeed < kQuietAngular);
			if (!q)
				c.quietSince = 0;
			else if (!c.quietSince)
				c.quietSince = now;
			quiet = quiet && c.quietSince > 0 && now - c.quietSince > (c.ctrlAwake ? kQuietS : kQuietAsleepS);
			// a new motion, not the one that brought the controllers back (it goes on for a moment)
			if (!handsArmed && now - wantChangedAt > 1.5 && c.ctrlAwake && c.angSpeed > kPickupAngular) {
				handsArmed = true;
				CLog("quest1: hands: %s controller moved: the hands mode may be tried again\n", h ? "right" : "left");
			}
		}
		quiet = quiet && handsArmed;
		// say why not, now and then, when the controllers lie still but something counts as touched (a sensor that
		// reads its own case, the table)
		static double whyAt = 0;
		if (!quiet && now - whyAt > 30) {
			whyAt = now;
			CLog("quest1: hands: controllers in use: left %s %.2f rad/s%s%s, right %s %.2f rad/s%s%s\n",
			     hands[0].ctrlAwake ? "awake" : "asleep", hands[0].angSpeed, hands[0].touched ? ", touched: " : "",
			     hands[0].touchedWhat, hands[1].ctrlAwake ? "awake" : "asleep", hands[1].angSpeed,
			     hands[1].touched ? ", touched: " : "", hands[1].touchedWhat);
		}
		if (quiet && now - wantChangedAt > 1.0)
			toHands("controllers put down");
	} else {
		for (int h = 0; h < 2; h++) {
			Hand &c = hands[h];
			c.moveTicks = c.ctrlAwake && c.angSpeed > kPickupAngular ? c.moveTicks + 1 : 0;
			if (c.touched || c.moveTicks >= 2) {
				toControllers(h, c.touched ? c.touchedWhat : "picked up");
				break;
			}
		}
	}
	PublishWant(wantHands);
	PublishMode(wantHands ? "hands" : "controllers");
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
	                   (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
	hd.ctrlAwake = valid;
	hd.angSpeed = 0;
	if (valid && (vel.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT)) {
		const XrVector3f &w = vel.angularVelocity;
		hd.angSpeed = sqrt(w.x * w.x + w.y * w.y + w.z * w.z);
	}

	// Meta's hand tracking (hands.cpp, q1handsd). The head at the hand sample's time puts the hand into the OpenXR
	// local space, whatever that space's origin is.
	q1hands::Frame hf;
	const bool handRead = q1hands::Read(h, &hf);
	if (handRead && hf.valid)
		systemHands = hf.handsMode;
	const bool handSeen = handRead && hf.tracked && hf.headValid && headValid;
	const bool handsMode = wantHands; // what we asked for: the controllers lie still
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
		}
		if (hf.controllerAngVel > hd.angSpeed) {
			hd.ctrlAwake = true;
			hd.angSpeed = hf.controllerAngVel;
		}
	}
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
	// out at least) and away (12 cm) from where both controllers were put down: a hand still holding a controller
	// does not take over. It stays the device while tracked; lost for 0.3 s it must qualify again.
	if (handsMode && handSeen && !hd.handActive) {
		Quat qh{headAtHand.orientation.w, headAtHand.orientation.x, headAtHand.orientation.y, headAtHand.orientation.z};
		Vec rel = Rotate(Conj(qh), {palmC.x - headAtHand.position.x, palmC.y - headAtHand.position.y,
		                            palmC.z - headAtHand.position.z});
		double dist = sqrt(Dot(rel, rel));
		bool front = rel.z < -0.15 && dist > 0 && -rel.z / dist > cos(65 * M_PI / 180);
		bool away = true;
		for (const Hand &c : hands)
			if (c.haveRest) {
				Vec dv{palmC.x - c.restPos.x, palmC.y - c.restPos.y, palmC.z - c.restPos.z};
				away = away && Dot(dv, dv) > 0.12 * 0.12;
			}
		if (!(front && away)) {
			static double whyAt[2];
			if (now - whyAt[h] > 2) {
				whyAt[h] = now;
				CLog("quest1: hands: %s hand seen, not taken: %s (head frame %.2f %.2f %.2f m)\n", d->left ? "left" : "right",
				     !front ? "not in front of the user" : "where a controller was put down", rel.x, rel.y, rel.z);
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
			hd.lastSampleNs = 0;
			CLog("quest1: %s hand tracked: the hand is the device\n", d->left ? "left" : "right");
		}
	}
	if (handSeen && hd.handActive)
		hd.handSeenAt = now;
	if (hd.handActive && (!handsMode || now - hd.handSeenAt > 0.3)) {
		hd.handActive = false;
		hd.haveHandVel = false;
		hd.handVel = hd.handAngVel = Vec{};
		hd.lastHandT = 0;
		hd.pinchDown = false;
		hd.pinchKind = PK_NONE;
		CLog("quest1: %s hand lost\n", d->left ? "left" : "right");
	}
	const bool useHand = hd.handActive && handSeen;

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
	// each hand's own button (left Menu, right Oculus) is its "system": both are bound in our dashboard bindings
	float system = std::max(bSystem, gestureSystem);
	if (system > 0 && !hd.systemWasDown)
		hd.systemIgnored = now < hd.movingUntil && IgnoreSystemWhileMoving(now);
	hd.systemWasDown = system > 0;
	if (system == 0)
		hd.systemIgnored = false;
	else if (hd.systemIgnored)
		system = 0;
	d->Set(C_SYSTEM_CLICK, system);
	d->Set(C_PRIMARY_CLICK, bPrimary);
	d->Set(C_PRIMARY_TOUCH, tPrimary);
	d->Set(C_SECONDARY_CLICK, bSecondary);
	d->Set(C_SECONDARY_TOUCH, tSecondary);
	float trigger = std::max(trigger0, gestureTrigger);
	d->Set(C_TRIGGER_VALUE, trigger);
	d->Set(C_TRIGGER_TOUCH, std::max(tTrigger, gestureTrigger));
	d->Set(C_GRIP_VALUE, squeeze);
	d->Set(C_GRIP_TOUCH, squeeze > 0.05f ? 1.f : 0.f); // no capacitive sensor on the grip
	d->Set(C_STICK_X, stick.x);
	d->Set(C_STICK_Y, stick.y);
	d->Set(C_STICK_CLICK, bStick);
	d->Set(C_STICK_TOUCH, tStick);
	d->Set(C_THUMBREST_TOUCH, tThumbrest);

	// The tracked hand. The device (the raw pose) is a Touch controller held by the hand: its openxr_grip on the
	// hand's grip pose, so games that draw or hold things at the controller's poses put them in the hand. The driver
	// pose is the wrist and the raw pose's offset from it is fixed per sample; the skeleton's root is the wrist in the
	// raw frame. The pointer (the dashboard's laser, OpenXR's aim) is its own pose component. 2026-12-04: the raw pose
	// was the pointer itself (on the ray from the shoulder, rolled level), and SteamVR still placed the Touch render
	// model's components on it, so the virtual controller sat at the knuckles along the ray (docs/hand-tracking.md 13).
	// Everything but the pose itself is done once per hand sample (~30 a second; the loop runs at 90 Hz).
	if (useHand) {
		d->SetHandModel(true);
		Quat qs = Mul(qx, Quat{hf.rot[0], hf.rot[1], hf.rot[2], hf.rot[3]});
		Vec pw = Rotate(qx, {hf.pos[0], hf.pos[1], hf.pos[2]});
		pw = {pw.x + tx.x, pw.y + tx.y, pw.z + tx.z};
		if (hf.sampleNs != hd.lastSampleNs) {
			double dts = hd.lastSampleNs ? (hf.sampleNs - hd.lastSampleNs) * 1e-9 : 0;
			hd.lastSampleNs = hf.sampleNs;
			// The pointer: a ray from the shoulder through a point between the index knuckle and the thumb's base,
			// which stay put while the fingers pinch (it went through the fingertips' midpoint: every pinch moved it,
			// user 2026-12-01). Origin and direction are one-euro filtered per hand sample, nearly frozen from a
			// pinch's first sign to 0.25 s after it changed, so a click lands where the ray pointed.
			Vec pp = Rotate(qx, {hf.pointerPoint[0], hf.pointerPoint[1], hf.pointerPoint[2]});
			pp = {pp.x + tx.x, pp.y + tx.y, pp.z + tx.z};
			Quat qhead{headAtHand.orientation.w, headAtHand.orientation.x, headAtHand.orientation.y,
			           headAtHand.orientation.z};
			// the ray's pivot: the shoulder, a little low (worn, 2026-12-02: from 20 cm under the eyes the ray pointed
			// too low for a hand held at the chest)
			Vec shoulderOff = Rotate(YawOf(qhead), {d->left ? -0.16 : 0.16, -0.26, 0.05});
			Vec shoulder{headAtHand.position.x + shoulderOff.x, headAtHand.position.y + shoulderOff.y,
			             headAtHand.position.z + shoulderOff.z};
			Vec dir = Normalize({pp.x - shoulder.x, pp.y - shoulder.y, pp.z - shoulder.z});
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
			const Vec dirF = hd.ptrDirF;
			Vec zr{-dirF.x, -dirF.y, -dirF.z};
			Vec xr_ = Cross({0, 1, 0}, zr);
			if (Dot(xr_, xr_) < 1e-6)
				xr_ = {1, 0, 0};
			xr_ = Normalize(xr_);
			Vec yr = Cross(zr, xr_);
			d->HandPointer(Compose(Inverse(raw), Xform{FromBasis(xr_, yr, zr), hd.ptrPosF}));

			// the skeleton's root (the wrist) in the raw frame
			const Xform root = Inverse(hd.handDfh);
			vr::VRBoneTransform_t bones[q1hands::kBones];
			memcpy(bones, hf.bones, sizeof(bones));
			bones[0].position.v[0] = (float)root.t.x;
			bones[0].position.v[1] = (float)root.t.y;
			bones[0].position.v[2] = (float)root.t.z;
			bones[0].position.v[3] = 1.0f;
			bones[0].orientation.w = (float)root.r.w;
			bones[0].orientation.x = (float)root.r.x;
			bones[0].orientation.y = (float)root.r.y;
			bones[0].orientation.z = (float)root.r.z;
			d->UpdateSkeleton(bones);
			PublishViz(h, &hf, &hd, root.r, root.t);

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
			}
		}

		DriverPose_t p{};
		p.qWorldFromDriverRotation.w = 1;
		Quest1FrameApply(p);
		p.qRotation = {qs.w, qs.x, qs.y, qs.z};
		p.vecPosition[0] = pw.x;
		p.vecPosition[1] = pw.y;
		p.vecPosition[2] = pw.z;
		const Xform &dfh = hd.handDfh;
		p.qDriverFromHeadRotation = {dfh.r.w, dfh.r.x, dfh.r.y, dfh.r.z};
		p.vecDriverFromHeadTranslation[0] = dfh.t.x;
		p.vecDriverFromHeadTranslation[1] = dfh.t.y;
		p.vecDriverFromHeadTranslation[2] = dfh.t.z;
		const float vsc = VelocityScale();
		p.vecVelocity[0] = hd.handVel.x * vsc;
		p.vecVelocity[1] = hd.handVel.y * vsc;
		p.vecVelocity[2] = hd.handVel.z * vsc;
		const Vec wl = Rotate(Conj(qs), hd.handAngVel); // in the device's frame, as the controllers' below
		p.vecAngularVelocity[0] = wl.x * vsc;
		p.vecAngularVelocity[1] = wl.y * vsc;
		p.vecAngularVelocity[2] = wl.z * vsc;
		p.poseTimeOffset = -std::min(0.1, std::max(0.0, now - hf.sampleNs * 1e-9));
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
	if (handsMode) {
		// hands mode, this hand not the device: until a hand has been, the controller shows where it was put down
		// (its pose is only predicted from its IMU now); after, nothing, as Meta's OS
		d->SetHandModel(false);
		const bool frozen = hd.haveFrozen && !hd.everActive && !manualHands;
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
	d->SetHandModel(false);

	// pose
	DriverPose_t p{};
	p.qWorldFromDriverRotation.w = 1;
	Quest1FrameApply(p);
	p.qRotation.w = 1;
	p.qDriverFromHeadRotation.w = 1;
	if (valid) {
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
		if (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT) { // where it is put down, for the hands mode
			hd.lastCtrlPos = {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z};
			hd.haveCtrlPos = true;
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
			else if (loc.locationFlags & XR_SPACE_LOCATION_POSITION_TRACKED_BIT)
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
		// a simulated press on a sleeping controller: held still below and in front of the head
		p.vecPosition[0] = headPose.position.x + (h ? 0.2 : -0.2);
		p.vecPosition[1] = headPose.position.y - 0.3;
		p.vecPosition[2] = headPose.position.z - 0.4;
		p.poseIsValid = true;
		p.result = TrackingResult_Running_OK;
	} else {
		p.poseIsValid = false;
		p.result = TrackingResult_Running_OutOfRange;
		hd.seenTracked = false;
	}
	p.willDriftInYaw = !MetaTracking();
	// asleep controllers stop reporting: show them as off after a second without a pose
	p.deviceIsConnected = now - hd.lastValid < 1.0 || Simulated(h, now);
	if (valid != hd.wasValid)
		CLog("quest1: %s controller %s\n", d->left ? "left" : "right", valid ? "tracking" : "lost");
	hd.wasValid = valid;
	{ // the controller's hand: fingers curled by the trigger and grip, the thumb by what it touches
		bool thumb = tPrimary > 0 || tSecondary > 0 || tStick > 0 || tThumbrest > 0;
		const float target[5] = {thumb ? 0.5f : 0.0f, trigger, squeeze, squeeze, squeeze};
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
	d->Publish(p);
}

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
	double knobsAt = 0, calibAt = 0, pressAt = 0, profileAt = 0;
	for (bool unworn = false; running;) {
		std::this_thread::sleep_for(unworn ? unwornPeriod : period);
		unworn = access("/tmp/quest1-unworn", F_OK) == 0;
		double now = MonoSeconds();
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

	for (int h = 0; h < 2; h++) {
		s->dev[h] = new TouchController(h == 0);
		if (!VRServerDriverHost()->TrackedDeviceAdded(s->dev[h]->Serial(), TrackedDeviceClass_Controller, s->dev[h]))
			CLog("quest1: TrackedDeviceAdded refused the %s controller\n", h ? "right" : "left");
	}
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
	for (TouchController *d : s->dev)
		delete d;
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
		// In hands mode the device is the hand (or the controller lying put down): SteamVR's haptic pulses (the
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
