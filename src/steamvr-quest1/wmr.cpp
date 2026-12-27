// Windows Mixed Reality motion controllers for driver_quest1 (docs/wmr-controllers.md).
//
// q1wmrd (src/q1wmr) reads the controllers over Bluetooth and writes, per hand, buttons, axes and an IMU orientation
// whose yaw is arbitrary. This file gives them to SteamVR:
// - the reference design and the Samsung Odyssey as "holographic_controller" (SteamVR's type for WMR controllers, which
//   games have bindings for), the HP G2 as "hpmotioncontroller"; render models made by mkwmrmodel.py
//   ({quest1}quest1_wmr_<kind>_<hand>), the grip pose being their origin;
// - the pose: OpticalLoop finds each controller's LEDs in every CONTROLLER frame set (camtap's ring; wmr_blobs.h,
//   wmr_track.h: our own code on Microsoft's recipe, since 2026-12-20), and the update thread carries the pose from one
//   to the next, and for a moment without any, with the IMU (wmr_fusion.h). Lost for longer, the controller is held where
//   it was, its orientation still the IMU's, as Windows does. From 2026-12-19 Meta's tracking service did it, the WMR
//   controllers in the Touch controllers' place: it took one for the other, and the Touch controllers were lost with it.
// The PlayStation VR2 Sense ones (docs/controllers-psvr2.md) come the same way and are given as Touch controllers, whose
// buttons and touches they have.
// Poses are in the OpenXR local space, as the Touch controllers' (Quest1FrameApply puts them in SteamVR's raw one).
// LEDs: their brightness is set at every frame set from what the cameras see of them, as on Windows (wmr_leds.h).
// Haptics: SteamVR's vibration events go to q1wmrd through the shared memory (amplitude, duration, a counter).
// Battery: the controller's Battery Strength (0..255) sags while it works (189 at rest, 156 after 20 s of use): it is
// smoothed over ~1 minute and given to SteamVR every 10 s.

#include "wmr.h"

#include "../memguard/q1_menuhold.h"
#include "../q1wmr/q1wmr_shm.h"
#include "../q1wmr/q1wmr_shm_map.h"
#include "camera.h"
#include "chaperone_frame.h"
#include "controller_kind.h"
#include "controllers.h"
#include "hands.h"
#include "quest1_camera_ring.h"
#include "wmr_blobs.h"
#include "wmr_leds.h"
#include "wmr_pad.h"
#include "wmr_pose.h"
#include "wmr_touchleds.h"
#include "wmr_track.h"
#include "wmr_vtouch.h"

#include <openvr_driver.h>

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace vr;

namespace {

void WLog(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (VRDriverLog())
		VRDriverLog()->Log(buf);
}

const char *const kKindName[Q1WMR_KINDS] = {"", "reference", "odyssey", "g2", "sense"};

enum Comp
{
	C_SYSTEM,
	C_MENU,
	C_TRIGGER_VALUE,
	C_TRIGGER_CLICK,
	C_GRIP_CLICK,
	C_GRIP_VALUE, // the G2's; 0 or 1 on the others, for Steam Link VR (the Touch's grip is a value)
	C_STICK_X,
	C_STICK_Y,
	C_STICK_CLICK,
	C_PAD_X, // reference, Odyssey
	C_PAD_Y,
	C_PAD_TOUCH,
	C_PAD_CLICK,
	C_PRIMARY,   // G2: A / X
	C_SECONDARY, // G2: B / Y
	C_PAD_LOWER_CLICK, // reference, Odyssey: the trackpad as the Touch's A / X and B / Y, for Steam Link VR (wmr_pad.h)
	C_PAD_LOWER_TOUCH,
	C_PAD_UPPER_CLICK,
	C_PAD_UPPER_TOUCH,
	C_PRIMARY_TOUCH, // the Sense's
	C_SECONDARY_TOUCH,
	C_TRIGGER_TOUCH,
	C_GRIP_TOUCH,
	C_STICK_TOUCH,
	C_GRIP_SENSOR, // how close the fingers are to the grip button and to the trigger
	C_TRIGGER_SENSOR,
	C_COUNT
};
bool IsScalar(int c)
{
	return c == C_TRIGGER_VALUE || c == C_GRIP_VALUE || c == C_STICK_X || c == C_STICK_Y || c == C_PAD_X || c == C_PAD_Y ||
	       c == C_GRIP_SENSOR || c == C_TRIGGER_SENSOR;
}

class WmrController : public ITrackedDeviceServerDriver
{
public:
	WmrController(int hand, uint32_t kind) : hand(hand), kind(kind), role(hand)
	{
		// one device per hand and kind (wmr.cpp, Loop): the reference design's serial as before
		// (a Sense is no "QUEST1-WMR-": Steam Link VR's shim moves those from the grip to the Touch's frame, where it is already;
		// its hand was 10 cm too far forward on the PC, 2026-12-26)
		serial = std::string(kind == Q1WMR_KIND_SENSE ? "QUEST1-Sense-" : "QUEST1-WMR-") + (hand ? "Right" : "Left") +
		         (kind == Q1WMR_KIND_ODYSSEY ? "-Odyssey" : kind == Q1WMR_KIND_G2 ? "-G2" : "");
	}
	virtual ~WmrController() = default;
	const char *Serial() const { return serial.c_str(); }

	EVRInitError Activate(uint32_t objectId) override
	{
		id = objectId;
		PropertyContainerHandle_t c = VRProperties()->TrackedDeviceToPropertyContainer(id);
		CVRPropertyHelpers *p = VRProperties();
		const bool g2 = kind == Q1WMR_KIND_G2, sense = kind == Q1WMR_KIND_SENSE;
		const char *const model[Q1WMR_KINDS] = {"", "WindowsMR: 0x045E/0x065B", "WindowsMR: 0x045E/0x065D",
		                                      "WindowsMR: 0x045E/0x066A",
		                                      hand ? "PlayStation VR2 Sense (Right)" : "PlayStation VR2 Sense (Left)"};
		p->SetStringProperty(c, Prop_ModelNumber_String, model[kind]);
		p->SetStringProperty(c, Prop_SerialNumber_String, Serial());
		p->SetStringProperty(c, Prop_ManufacturerName_String, sense ? "Sony" : "WindowsMR");
		p->SetStringProperty(c, Prop_TrackingSystemName_String, "quest1");
		char rm[128];
		snprintf(rm, sizeof(rm), "{quest1}quest1_wmr_%s_%s", kKindName[kind], hand ? "right" : "left");
		if (sense) {
			const std::string own = q1kind::SenseRenderModel(!hand);
			const bool have = access(("/opt/quest1-steamvr/quest1/resources/rendermodels/" + own + "/" + own + ".json").c_str(), R_OK) == 0;
			snprintf(rm, sizeof(rm), "%s", have ? ("{quest1}" + own).c_str() : q1kind::RenderModel(q1kind::QUEST1, !hand));
		}
		p->SetStringProperty(c, Prop_RenderModelName_String, rm);
		p->SetStringProperty(c, Prop_RegisteredDeviceType_String, (std::string("quest1/") + Serial()).c_str());
		p->SetStringProperty(c, Prop_InputProfilePath_String,
		                     sense ? "{quest1}/input/quest1_sense_profile.json" // the Touch's and Options
		                     : g2  ? "{quest1}/input/quest1_wmr_g2_profile.json" : "{quest1}/input/quest1_wmr_profile.json");
		p->SetStringProperty(c, Prop_ControllerType_String,
		                     sense ? "oculus_touch" : g2 ? "hpmotioncontroller" : "holographic_controller");
		p->SetInt32Property(c, Prop_ControllerRoleHint_Int32, Role(role));
		p->SetBoolProperty(c, Prop_DeviceCanPowerOff_Bool, false);
		p->SetBoolProperty(c, Prop_WillDriftInYaw_Bool, false);
		IVRDriverInput *in = VRDriverInput();
		for (auto &h : comp)
			h = k_ulInvalidInputComponentHandle;
		in->CreateBooleanComponent(c, "/input/system/click", &comp[C_SYSTEM]);
		in->CreateBooleanComponent(c, !sense ? "/input/application_menu/click" : hand ? "/input/options/click" : "/input/menu/click", &comp[C_MENU]);
		in->CreateScalarComponent(c, "/input/trigger/value", &comp[C_TRIGGER_VALUE], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedOneSided);
		if (!sense) {
			in->CreateBooleanComponent(c, "/input/trigger/click", &comp[C_TRIGGER_CLICK]);
			in->CreateBooleanComponent(c, "/input/grip/click", &comp[C_GRIP_CLICK]);
		}
		// Steam Link VR reads the Touch's grip, a value: without it the reference controller's grip did nothing on the PC
		// (user, 2026-12-20)
		in->CreateScalarComponent(c, "/input/grip/value", &comp[C_GRIP_VALUE], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedOneSided);
		in->CreateScalarComponent(c, "/input/joystick/x", &comp[C_STICK_X], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedTwoSided);
		in->CreateScalarComponent(c, "/input/joystick/y", &comp[C_STICK_Y], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedTwoSided);
		in->CreateBooleanComponent(c, "/input/joystick/click", &comp[C_STICK_CLICK]);
		if (g2 || sense) {
			in->CreateBooleanComponent(c, hand ? "/input/a/click" : "/input/x/click", &comp[C_PRIMARY]);
			in->CreateBooleanComponent(c, hand ? "/input/b/click" : "/input/y/click", &comp[C_SECONDARY]);
			if (sense) {
				in->CreateBooleanComponent(c, hand ? "/input/a/touch" : "/input/x/touch", &comp[C_PRIMARY_TOUCH]);
				in->CreateBooleanComponent(c, hand ? "/input/b/touch" : "/input/y/touch", &comp[C_SECONDARY_TOUCH]);
				in->CreateBooleanComponent(c, "/input/trigger/touch", &comp[C_TRIGGER_TOUCH]);
				in->CreateBooleanComponent(c, "/input/grip/touch", &comp[C_GRIP_TOUCH]);
				in->CreateBooleanComponent(c, "/input/joystick/touch", &comp[C_STICK_TOUCH]);
				in->CreateScalarComponent(c, "/input/grip_sensor/value", &comp[C_GRIP_SENSOR], VRScalarType_Absolute,
				                          VRScalarUnits_NormalizedOneSided);
				in->CreateScalarComponent(c, "/input/trigger_sensor/value", &comp[C_TRIGGER_SENSOR], VRScalarType_Absolute,
				                          VRScalarUnits_NormalizedOneSided);
				// the hand, as the Touch controllers' (controllers.cpp): for the fingers
				const float held[5] = {0.3f, 0.7f, 0.8f, 0.8f, 0.8f};
				vr::VRBoneTransform_t bones[q1hands::kBones];
				if (!q1hands::HoldingBones(hand, held, bones) ||
				    in->CreateSkeletonComponent(c, hand ? "/input/skeleton/right" : "/input/skeleton/left",
				                                hand ? "/skeleton/hand/right" : "/skeleton/hand/left", "/pose/raw",
				                                VRSkeletalTracking_Partial, bones, q1hands::kBones, &skeleton) != VRInputError_None) {
					skeleton = k_ulInvalidInputComponentHandle;
					WLog("quest1: Sense %s controller: no hand skeleton\n", hand ? "right" : "left");
				}
			}
		} else {
			in->CreateScalarComponent(c, "/input/trackpad/x", &comp[C_PAD_X], VRScalarType_Absolute,
			                          VRScalarUnits_NormalizedTwoSided);
			in->CreateScalarComponent(c, "/input/trackpad/y", &comp[C_PAD_Y], VRScalarType_Absolute,
			                          VRScalarUnits_NormalizedTwoSided);
			in->CreateBooleanComponent(c, "/input/trackpad/touch", &comp[C_PAD_TOUCH]);
			in->CreateBooleanComponent(c, "/input/trackpad/click", &comp[C_PAD_CLICK]);
			// not in the input profile: only Steam Link VR reads them, by the Touch's paths (wmr_pad.h)
			in->CreateBooleanComponent(c, hand ? "/input/a/click" : "/input/x/click", &comp[C_PAD_LOWER_CLICK]);
			in->CreateBooleanComponent(c, hand ? "/input/a/touch" : "/input/x/touch", &comp[C_PAD_LOWER_TOUCH]);
			in->CreateBooleanComponent(c, hand ? "/input/b/click" : "/input/y/click", &comp[C_PAD_UPPER_CLICK]);
			in->CreateBooleanComponent(c, hand ? "/input/b/touch" : "/input/y/touch", &comp[C_PAD_UPPER_TOUCH]);
		}
		in->CreateHapticComponent(c, "/output/haptic", &haptic);
		p->SetBoolProperty(c, Prop_DeviceProvidesBatteryStatus_Bool, true);
		p->SetBoolProperty(c, Prop_DeviceIsCharging_Bool, false);
		container = c;
		for (float &v : last)
			v = NAN;
		activated = true;
		WLog("quest1: WMR %s controller (%s) activated (device %u)\n", hand ? "right" : "left", kKindName[kind], id.load());
		return VRInitError_None;
	}
	static int32_t Role(int h) { return h ? TrackedControllerRole_RightHand : TrackedControllerRole_LeftHand; }
	//! The hand SteamVR gives it: its own, but for wmr_mode.h's WmrTakesOtherHand (the update thread's)
	void SetRole(int h)
	{
		if (h == role || !activated)
			return;
		role = h;
		VRProperties()->SetInt32Property(container, Prop_ControllerRoleHint_Int32, Role(h));
		WLog("quest1: WMR %s controller: the %s hand in SteamVR\n", hand ? "right" : "left", h ? "right" : "left");
	}
	void Deactivate() override
	{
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
		std::lock_guard<std::mutex> l(poseLock);
		return pose;
	}

	void Set(int c, float v)
	{
		if (!activated || comp[c] == k_ulInvalidInputComponentHandle || last[c] == v)
			return;
		last[c] = v;
		if (c == C_SYSTEM && v != 0)
			menuhold_wake(); // it opens the dashboard as it is let go
		if (IsScalar(c))
			VRDriverInput()->UpdateScalarComponent(comp[c], v, 0);
		else
			VRDriverInput()->UpdateBooleanComponent(comp[c], v != 0, 0);
	}
	//! The hand's fingers (thumb, index, middle, ring, pinky; 0 straight, 1 closed), smoothed; an update a time
	void Fingers(const float target[5])
	{
		if (!activated || skeleton == k_ulInvalidInputComponentHandle)
			return;
		bool moved = false;
		for (int i = 0; i < 5; i++) {
			curl[i] += 0.5f * (target[i] - curl[i]);
			moved |= std::fabs(curl[i] - curlSent[i]) > 0.01f;
		}
		vr::VRBoneTransform_t bones[q1hands::kBones];
		if (!moved || !q1hands::HoldingBones(hand, curl, bones))
			return;
		memcpy(curlSent, curl, sizeof(curl));
		for (const auto range : {VRSkeletalMotionRange_WithController, VRSkeletalMotionRange_WithoutController})
			VRDriverInput()->UpdateSkeletonComponent(skeleton, range, bones, q1hands::kBones);
	}
	void Publish(const DriverPose_t &p)
	{
		{
			std::lock_guard<std::mutex> l(poseLock);
			pose = p;
		}
		Quest1SharePose(hand, true, p, true);
		const uint32_t dev = id.load();
		if (activated && dev != k_unTrackedDeviceIndexInvalid)
			VRServerDriverHost()->TrackedDevicePoseUpdated(dev, p, sizeof(p));
	}

	const int hand;
	const uint32_t kind;
	int role; //!< SteamVR's hand: 0 left, 1 right
	std::string serial;
	std::atomic<bool> activated{false};
	std::atomic<uint32_t> id{k_unTrackedDeviceIndexInvalid};
	double battery = -1;     //!< update thread: smoothed Battery Strength, 0..1
	double batteryAt = 0;    //!< update thread: when it was last given to SteamVR
	double batteryLast = 0;  //!< update thread: the last sample's time
	q1wmrpad::Halves pad;    //!< update thread: the trackpad's half, for Steam Link VR
	PropertyContainerHandle_t container = k_ulInvalidPropertyContainer;
	VRInputComponentHandle_t haptic = k_ulInvalidInputComponentHandle;

private:
	VRInputComponentHandle_t skeleton = k_ulInvalidInputComponentHandle;
	float curl[5] = {}, curlSent[5] = {-1, -1, -1, -1, -1}; //!< update thread's
	VRInputComponentHandle_t comp[C_COUNT];
	float last[C_COUNT];
	std::mutex poseLock;
	DriverPose_t pose{};
};

double Now()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

std::atomic<bool> g_running{false};
std::atomic<int> g_connected{0}; //!< bit per hand
std::atomic<bool> g_otherHand[2]; //!< Quest1WmrSetOtherHand
std::atomic<bool> g_ignored[2];   //!< Quest1WmrSetIgnored
//! counts the ends of g_ignored: the optical thread then starts that controller afresh (its last fix is old, its
//! brightness the lowest)
std::atomic<uint32_t> g_epoch[2];
//! the update thread's last reading of each controller, for Quest1WmrRead
struct
{
	std::mutex m;
	Quest1WmrIn in[2];
} g_in;
q1wmr_shm *g_shm = nullptr;        //!< mapped by the update thread; written by OnEvent (haptics) too
std::mutex g_shmLock;
std::thread g_thread, g_optThread;
//! each hand's device of the kind connected last (the update thread's; read by OnEvent), out of g_devs
std::atomic<WmrController *> g_dev[2] = {{nullptr}, {nullptr}};
//! One device per hand and kind, made when that kind first connects and kept for the driver's life (vrserver holds the
//! pointer). One per hand alone kept the first kind's render model and input profile: after wmrfake's G2 and Odyssey, the
//! user's reference controllers were shown as a G2 and an Odyssey (2026-12-20).
WmrController *g_devs[2][Q1WMR_KINDS] = {};

//! Sets the LEDs' pulse q1wmrd asks each controller for (0: none)
void SetLeds(int hand, uint32_t pulse)
{
	std::lock_guard<std::mutex> l(g_shmLock);
	if (g_shm)
		__atomic_store_n(&g_shm->hand[hand].led_pulse, pulse, __ATOMIC_RELEASE);
}

//! Sets when q1wmrd makes each controller flash, us from the exposure (0: its own phase; wmr_leds.h, Phase)
void SetPhase(int hand, int us)
{
	std::lock_guard<std::mutex> l(g_shmLock);
	if (g_shm)
		__atomic_store_n(&g_shm->led_phase_us[hand], (int16_t)std::max(-30000, std::min(0, us)), __ATOMIC_RELEASE);
}

//! camtap's ring of CONTROLLER frame sets (quest1_camera_ring.h), mapped read-only; mapped again when camtap's
//! process (Meta's tracking service) made a new one
class CtlFrames
{
public:
	~CtlFrames() { Close(); }
	//! Asks camtap for the images (the .want file, every second) and waits up to 100 ms for a new frame set, else null
	const q1cam_ring_slot *Next(const uint8_t *&pixels)
	{
		const double now = Now();
		if (now - touched > 1) {
			touched = now;
			int fd = open(Q1CAM_CTL_RING_PATH ".want", O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
			if (fd >= 0) {
				futimens(fd, nullptr);
				close(fd);
			}
		}
		if (base && now - newAt > 3)
			Close(); // nothing new for 3 s: the file may be a new one
		if (!base && (now < openAt || !Open(now))) {
			usleep(100000);
			return nullptr;
		}
		for (int i = 0; i < 50; i++) {
			const uint32_t wc = __atomic_load_n(&hdr()->write_count, __ATOMIC_ACQUIRE);
			if (wc != last) {
				last = wc;
				newAt = now;
				const uint32_t k = (wc - 1) % hdr()->slot_count;
				pixels = base + hdr()->header_size + (size_t)k * hdr()->slot_bytes;
				return &hdr()->slot[k];
			}
			usleep(2000);
		}
		return nullptr;
	}

private:
	const q1cam_ring_header *hdr() const { return (const q1cam_ring_header *)base; }
	void Close()
	{
		if (base)
			munmap((void *)base, len);
		base = nullptr;
	}
	bool Open(double now)
	{
		openAt = now + 1;
		int fd = open(Q1CAM_CTL_RING_PATH, O_RDONLY | O_CLOEXEC);
		struct stat st;
		if (fd < 0)
			return false;
		if (fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(q1cam_ring_header)) {
			void *m = mmap(nullptr, st.st_size, PROT_READ, MAP_SHARED, fd, 0);
			if (m != MAP_FAILED) {
				const q1cam_ring_header *h = (const q1cam_ring_header *)m;
				if (h->magic == Q1CAM_RING_MAGIC && h->slot_count &&
				    (off_t)q1cam_ring_file_size(h->slot_bytes) <= st.st_size) {
					base = (const uint8_t *)m, len = st.st_size, last = h->write_count, newAt = now;
				} else {
					munmap(m, st.st_size);
				}
			}
		}
		close(fd);
		return base != nullptr;
	}
	const uint8_t *base = nullptr;
	size_t len = 0;
	uint32_t last = 0;
	double touched = -10, newAt = 0, openAt = 0;
};

//! A consistent copy of one slot (seqlock); while the writer is in it, `last`: the caller's copy from the time before
//! (all zero: not connected). A read that fell in a write counted as no controller: the optical track started again, a lone
//! controller's pose stood still for half a second, Meta's stand-in was off for an update. Live() ends an old copy.
void ReadSlot(const q1wmr_shm *shm, int hand, q1wmr_controller &out, q1wmr_controller &last)
{
	const q1wmr_controller *s = &shm->hand[hand];
	for (int tries = 0; tries < 4; tries++) {
		const uint32_t a = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		if (a & 1)
			continue;
		memcpy(&out, (const void *)s, sizeof(out));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&s->seq, __ATOMIC_ACQUIRE) == a) {
			last = out;
			return;
		}
	}
	out = last;
}

std::mutex g_headAtLock;
std::function<bool(int64_t, HmdMatrix34_t &)> g_headAt; //!< the head pose in the raw space at a CLOCK_MONOTONIC time

//! The stand-ins (wmr_vtouch.h): when the CONTROLLER frame sets are captured (the optical thread), each hand's place
//! taken from its Touch controller (the controllers' update: Quest1WmrSetReplaces), and Meta's pose of it
struct StandIns
{
	std::mutex m;
	q1vt::Captures caps;
	q1opt::Pose meta[2];
	bool metaValid[2] = {}, metaTracked[2] = {};
	double metaAt[2] = {-10, -10};
	int seen[2] = {}, valid[2] = {}, tracked[2] = {}; //!< Meta's poses of each, since the last log line
} g_standIn;
std::atomic<bool> g_replaces[2];

//! Meta's pose of a hand's stand-in, while recent (0.1 s) and its position valid; tracked: by its cameras
//! Meta's last pose of hand h's stand-in, how old it is (s), and whether Meta has it (valid) and sees it (tracked). It
//! comes with the Touch controllers' update: ~200 a second while the headset is worn, 10 while not (/tmp/quest1-unworn).
bool StandInMeta(int h, q1opt::Pose &p, bool &tracked, double &age)
{
	std::lock_guard<std::mutex> l(g_standIn.m);
	tracked = g_standIn.metaTracked[h];
	p = g_standIn.meta[h];
	age = Now() - g_standIn.metaAt[h];
	return g_standIn.metaValid[h];
}

//! The Touch controllers where Meta's tracking sees them (their LEDs flash in the same CONTROLLER frames)
struct TouchSeen
{
	std::mutex m;
	q1touch::History hist[2];
	double at[2] = {-10, -10};
} g_touch;

#ifndef Q1TOUCH_LIST_PATH // the sandbox has its own
#define Q1TOUCH_LIST_PATH "/run/q1track/controllers"
#define Q1TOUCH_CAL_DIR "/data/vendor/misc/sensors/controllercal"
#endif

//! Each hand's real Touch controller's LED model (wmr_touchleds.h), read again when the controller changes: its LEDs are kept out
//! of the WMR tracker's blobs. The optical thread's.
class TouchModels
{
public:
	//! the model's LEDs in the pose's frame as frame f has it; empty when not known
	std::vector<q1opt::Led> Leds(int h, q1touch::Frame f)
	{
		Refresh();
		return leds[h][f];
	}

private:
	static std::string Read(const char *path)
	{
		std::string s;
		if (FILE *f = fopen(path, "rb")) {
			char buf[4096];
			size_t n;
			while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && s.size() < 65536)
				s.append(buf, n);
			fclose(f);
		}
		return s;
	}
	void Refresh()
	{
		const double now = Now();
		if (now - readAt < 5)
			return;
		readAt = now;
		const std::string list = Read(Q1TOUCH_LIST_PATH);
		for (int h = 0; h < 2; h++) {
			const uint64_t want = q1touch::HandId(list, h);
			if (want == id[h])
				continue;
			id[h] = want;
			q1touch::Model m;
			char path[160];
			snprintf(path, sizeof(path), Q1TOUCH_CAL_DIR "/%016llx", (unsigned long long)want);
			const bool ok = want && q1touch::Parse(Read(path), m);
			for (int f = 0; f < q1touch::kFrames; f++)
				leds[h][f] = ok ? q1touch::Leds(m, (q1touch::Frame)f) : std::vector<q1opt::Led>();
			WLog("quest1: WMR tracking: %s Touch controller's model: %s, %zu LEDs\n", h ? "right" : "left",
			     !want ? "no controller" : ok ? "read" : "not readable, its place kept out", m.pos.size());
		}
	}
	double readAt = -10;
	uint64_t id[2] = {};
	std::vector<q1opt::Led> leds[2][q1touch::kFrames];
};

//! The optical thread's fixes, for the update thread's own copy of each filter: a search can take 20 ms, and the poses
//! must go on meanwhile
struct Fixes
{
	struct Fix
	{
		int64_t t;
		q1opt::Result r;
		bool fresh;
	};
	std::mutex m;
	std::vector<Fix> fix[2];
} g_fixes;

int64_t NowNs()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

//! q1wmrd's IMU samples of one controller, each given once to a filter
class ImuFeed
{
public:
	void Push(const q1wmr_controller &c, q1opt::HandFilter &f)
	{
		uint32_t k = started && c.imu_count - count <= Q1WMR_IMU_RING ? count : c.imu_count - std::min<uint32_t>(c.imu_count, Q1WMR_IMU_RING);
		for (; k != c.imu_count; k++) {
			const q1wmr_imu_sample &s = c.imu[k % Q1WMR_IMU_RING];
			q1opt::ImuSample i;
			i.t = s.time_ns;
			i.q = {s.q[0], s.q[1], s.q[2], s.q[3]};
			i.acc = q1opt::V3(s.lin_acc[0], s.lin_acc[1], s.lin_acc[2]);
			i.gyro = q1opt::V3(s.gyro[0], s.gyro[1], s.gyro[2]);
			f.Imu(i);
		}
		count = k, started = true;
	}
	void Reset() { started = false; }

private:
	uint32_t count = 0;
	bool started = false;
};

bool Live(const q1wmr_controller &s, int64_t nowNs)
{
	return s.connected && s.kind >= Q1WMR_KIND_REFERENCE && s.kind < Q1WMR_KINDS && nowNs - s.time_ns < 1000000000;
}

//! The head at a capture, in the OpenXR local space
bool HeadAt(int64_t t, q1opt::M3 &r, q1opt::V3 &p)
{
	HmdMatrix34_t m;
	{
		std::lock_guard<std::mutex> l(g_headAtLock);
		if (!g_headAt || !g_headAt(t, m))
			return false;
	}
	for (int i = 0; i < 3; i++)
		for (int k = 0; k < 3; k++)
			r.m[i][k] = m.m[i][k];
	// raw = worldFromDriver * local
	DriverPose_t f{};
	f.qWorldFromDriverRotation.w = 1;
	Quest1FrameApply(f);
	const double q[4] = {f.qWorldFromDriverRotation.w, f.qWorldFromDriverRotation.x, f.qWorldFromDriverRotation.y,
	                     f.qWorldFromDriverRotation.z};
	const q1opt::M3 back = q1opt::FromQuat(q).T();
	const double *t0 = f.vecWorldFromDriverTranslation;
	r = back * r;
	p = back * q1opt::V3(m.m[0][3] - t0[0], m.m[1][3] - t0[1], m.m[2][3] - t0[2]);
	return true;
}

bool LoadCameras(q1opt::Camera cams[Q1CAM_MAX_CAMS], bool ok[Q1CAM_MAX_CAMS])
{
	bool any = false;
	for (const Quest1CamCalib &c : Quest1CameraCalibration()) {
		if (c.id < 0 || c.id >= Q1CAM_MAX_CAMS)
			continue;
		q1opt::Camera &m = cams[c.id];
		m.f = c.f, m.cx = c.cx, m.cy = c.cy, m.w = c.w, m.h = c.h;
		memcpy(m.k, c.k, sizeof(m.k));
		memcpy(m.p, c.p, sizeof(m.p));
		for (int i = 0; i < 3; i++)
			for (int k = 0; k < 3; k++)
				m.R.m[i][k] = c.R[i][k];
		m.t = q1opt::V3(c.t[0], c.t[1], c.t[2]);
		ok[c.id] = any = true;
	}
	return any;
}

//! The packet that lit the frame set captured at t (q1wmr_shm.h, led_sent): its brightness and phase, null when not known
const q1wmr_led_sent *LitBy(const q1wmr_controller &c, int64_t t)
{
	for (uint32_t i = 0; i < Q1WMR_LED_RING && i < c.led_sent_count; i++) {
		const q1wmr_led_sent &p = c.led_sent[(c.led_sent_count - 1 - i) % Q1WMR_LED_RING];
		if (llabs(p.exposure_ns - t) < 8000000)
			return &p;
	}
	return nullptr;
}

//! The brightness of the LEDs in the frame set captured at t, 0 when not known
int LitWith(const q1wmr_controller &c, int64_t t)
{
	const q1wmr_led_sent *p = LitBy(c, t);
	return p ? (int)p->pulse : 0;
}

// The two WMR threads in SteamVR's real-time class, at its bottom (the frame's path is at 50, Meta's tracking at 48 and up,
// Monado above): as normal threads, any load on CPUs 4-7 starved them. Worn, as soon as the headset lagged (a stream
// starting, Steam's pages) the controllers "just die" (user, 2026-12-20); in wmr_sandbox on the headset with 8 busy loops on
// CPUs 4-7 every check failed, the controllers 15-27 cm off and the LEDs at full brightness. The optical thread is the lower
// of the two: it can take 30 ms on a search, and the poses' thread must not wait on it. SCHED_RR, so that the two hand the
// CPU to each other. Normal threads (nice 5 / 0) if vrserver may not (no CAP_SYS_NICE): as before.
constexpr int kOpticalRt = 1, kPosesRt = 2;
static void Realtime(const char *who, int prio)
{
	sched_param sp{};
	sp.sched_priority = prio;
	const int e = pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
	if (e) {
		setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), prio == kOpticalRt ? 5 : 0);
		WLog("quest1: %s thread SCHED_RR %d: %s, left a normal thread\n", who, prio, strerror(e));
	}
}

//! a copy of one hand's slot as q1wmrd has it now, through the update thread's mapping
bool ReadHand(int hand, q1wmr_controller &out);

void OpticalLoop()
{
	pthread_setname_np(pthread_self(), "quest1 wmropt");
	bool rest = false;
	// off Meta's tracking CPUs (0-3) and behind the rest: on them, looking through a daylight room's noise, it held the
	// head's tracking up (2026-12-20)
	cpu_set_t cpus;
	CPU_ZERO(&cpus);
	for (int i = 4; i < 8; i++)
		CPU_SET(i, &cpus);
	pthread_setaffinity_np(pthread_self(), sizeof(cpus), &cpus);
	Realtime("quest1 wmropt", kOpticalRt);
	q1opt::Camera cams[Q1CAM_MAX_CAMS];
	bool camOk[Q1CAM_MAX_CAMS] = {}, calibrated = false;
	double calibAt = 0;
	CtlFrames frames;
	q1blobs::Finder finder;
	std::vector<q1blobs::Blob> blobs;
	std::vector<q1opt::View> views;
	q1opt::Tracker tracker;
	TouchModels touchModels;
	const double kTouchFacing = q1opt::Params().facing;
	constexpr double kTouchPx = 4; // Meta's pose at the capture, interpolated: a few pixels
	q1wmrleds::Brightness bright[2];
	q1wmrleds::Phase phase[2];
	ImuFeed feed[2];
	bool was[2] = {};
	uint32_t epoch[2] = {g_epoch[0].load(), g_epoch[1].load()};
	q1wmr_controller c[2];
	// logged every 10 s while a controller is awake
	struct Stats
	{
		int sets = 0, blobs = 0, late = 0, noHead = 0, awake[2] = {}, how[2][4] = {}, leds[2] = {}, looking[2] = {};
		// the Touch controllers': frame sets with one there, its LEDs a camera could see and those on a blob, per frame of
		// its model, and the frame sets in which each frame was the one kept out
		int touchSets[2] = {}, touchSeen[2][q1touch::kFrames] = {}, touchHit[2][q1touch::kFrames] = {},
		    touchKept[2][q1touch::kFrames] = {};
		double ms = 0, worst = 0, px[2] = {}, light[2] = {};
	} st;
	double statAt = Now();
	while (g_running) {
		if (!g_connected.load()) {
			for (int h = 0; h < 2; h++)
				if (was[h])
					tracker.Forget(h), feed[h].Reset(), was[h] = false;
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			continue;
		}
		if (!calibrated) {
			if (Now() >= calibAt) {
				calibAt = Now() + 10;
				calibrated = LoadCameras(cams, camOk);
				WLog("quest1: WMR tracking: %s\n", calibrated ? "cameras calibrated" : "no camera calibration");
			}
			if (!calibrated) {
				std::this_thread::sleep_for(std::chrono::milliseconds(200));
				continue;
			}
		}
		const uint8_t *px = nullptr;
		const q1cam_ring_slot *slot = frames.Next(px);
		if (!slot)
			continue;
		const uint32_t seq = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
		const int64_t cap = slot->capture_mono_ns;
		if ((seq & 1) || slot->frame_type != Q1CAM_FRAME_CONTROLLER || !cap)
			continue;
		{
			std::lock_guard<std::mutex> l(g_standIn.m);
			g_standIn.caps.Seen(cap);
		}
		const double t0 = Now();
		views.clear();
		const bool bigSpots = tracker.tuning[0].bigSpots || tracker.tuning[1].bigSpots;
		for (uint32_t i = 0; i < slot->ncams && i < Q1CAM_MAX_CAMS; i++) {
			const q1cam_ring_cam &rc = slot->cam[i];
			if (!rc.present || rc.cam_id >= Q1CAM_MAX_CAMS || !camOk[rc.cam_id] || rc.width != 640 || rc.height != 480)
				continue;
			finder.Find(px + rc.offset, 640, 480, (int)rc.stride, blobs, bigSpots ? q1blobs::Limits{600, 36} : q1blobs::Limits());
			q1opt::View v;
			v.cam = &cams[rc.cam_id];
			v.f = v.cam->f;
			for (const q1blobs::Blob &b : blobs) {
				v.rays.push_back(v.cam->Unproject(b.x, b.y)); // in the camera; in the world below
				v.amplitude.push_back(b.amplitude);
			}
			st.blobs += (int)blobs.size();
			views.push_back(std::move(v));
		}
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE) != seq || views.empty())
			continue; // rewritten while read, or camtap gives the times alone
		// the controllers' IMU up to the capture: their samples come 9 to 18 ms late over Bluetooth
		bool live[2] = {}, awake[2] = {};
		for (int tries = 0;; tries++) {
			bool wait = false;
			for (int h = 0; h < 2; h++) {
				live[h] = ReadHand(h, c[h]) && Live(c[h], NowNs());
				awake[h] = live[h] && !c[h].asleep && !g_ignored[h];
				wait = wait || (awake[h] && c[h].time_ns < cap);
			}
			if (!wait || tries >= 12)
				break;
			usleep(1000);
		}
		for (int h = 0; h < 2; h++) {
			if (epoch[h] != g_epoch[h].load()) // in use again after a time put aside: started afresh
				epoch[h] = g_epoch[h].load(), was[h] = false;
			if (live[h] != was[h]) {
				const bool sense = c[h].kind == Q1WMR_KIND_SENSE;
				tracker.Forget(h), feed[h].Reset(), bright[h].Reset(), SetPhase(h, 0);
				tracker.tuning[h] = sense ? q1opt::SenseTuning() : q1opt::Tuning();
				tracker.tuning[h].Set(tracker.filter[h]);
				phase[h] = sense ? q1wmrleds::Phase(q1wmrleds::Phase::kRange, 0) : q1wmrleds::Phase(); // one flash a cycle
				if (live[h]) {
					std::vector<q1opt::Led> leds;
					for (uint32_t i = 0; i < c[h].led_count && i < Q1WMR_MAX_LEDS; i++) {
						q1opt::Led l;
						l.pos = q1opt::V3(c[h].led_pos[i][0], c[h].led_pos[i][1], c[h].led_pos[i][2]);
						l.normal = q1opt::V3(c[h].led_normal[i][0], c[h].led_normal[i][1], c[h].led_normal[i][2]).Unit();
						leds.push_back(l);
					}
					q1opt::SetRing(leds, q1opt::V3(c[h].ring_pos[0], c[h].ring_pos[1], c[h].ring_pos[2]));
					tracker.leds[h] = std::move(leds);
				}
				was[h] = live[h];
			}
			if (live[h])
				feed[h].Push(c[h], tracker.filter[h]);
		}
		q1opt::M3 hr;
		q1opt::V3 hp;
		if (!HeadAt(cap, hr, hp)) {
			st.noHead++;
			continue;
		}
		for (q1opt::View &v : views) {
			v.worldFromCam = hr * v.cam->R, v.centre = hp + hr * v.cam->t;
			for (q1opt::V3 &r : v.rays)
				r = v.worldFromCam * r;
		}
		// The Touch controllers' LEDs: kept out where their model puts them, at Meta's pose at the capture. Which of the
		// model's frames is the pose's is chosen by the pictures (the one whose LEDs land on blobs). Without a model or a
		// fit, a WMR pose there needs more LEDs (Avoid).
		std::vector<q1opt::Avoid> avoid;
		for (int h = 0; h < 2; h++) {
			q1opt::Pose tp;
			bool have;
			{
				std::lock_guard<std::mutex> l(g_touch.m);
				have = Now() - g_touch.at[h] < 0.15 && g_touch.hist[h].At(cap, tp);
			}
			if (!have)
				continue;
			q1opt::Avoid a;
			a.p = tp.p;
			int seen[q1touch::kFrames] = {}, hit[q1touch::kFrames] = {}, best = -1;
			std::vector<q1opt::Led> models[q1touch::kFrames];
			for (int f = 0; f < q1touch::kFrames; f++)
				models[f] = touchModels.Leds(h, (q1touch::Frame)f);
			for (int f = 0; f < q1touch::kFrames; f++) {
				const std::vector<q1opt::Led> &l = models[f];
				if (l.empty())
					continue;
				q1touch::Mark(tp, l, views, kTouchPx, kTouchFacing, false, seen[f], hit[f]);
				st.touchSeen[h][f] += seen[f], st.touchHit[h][f] += hit[f];
				if (best < 0 || hit[f] * seen[best] > hit[best] * seen[f])
					best = f;
			}
			if (best >= 0 && seen[best] >= 3 && 2 * hit[best] >= seen[best]) {
				int s, k;
				q1touch::Mark(tp, models[best], views, kTouchPx, kTouchFacing, true, s, k);
				a.searchLeds = a.trackLeds = 0; // its LEDs are out: only a ring inside it is refused
				st.touchKept[h][best]++;
			}
			st.touchSets[h]++;
			avoid.push_back(a);
		}
		q1opt::Sighting seen[2];
		// after a long search, none at the next frame set: a controller out of sight must not hold a CPU (with one in a
		// daylight room, 58 % of a core and a frame set in ten late, 2026-12-20), and the other one's track stays on time
		const double s0 = Now();
		tracker.Step(views, awake, cap, avoid, rest ? 0 : 2, seen);
		rest = Now() - s0 > 0.010;
		for (int h = 0; h < 2; h++) {
			if (!awake[h])
				continue;
			const q1opt::Sighting &s = seen[h];
			if (s.how != q1opt::Sighting::kNone) {
				std::lock_guard<std::mutex> l(g_fixes.m);
				if (g_fixes.fix[h].size() < 8)
					g_fixes.fix[h].push_back({cap, s.fix, s.how != q1opt::Sighting::kTracked});
			}
			if (!g_ignored[h]) // put aside during this search: its LEDs were just set to their lowest, once
				SetLeds(h, (uint32_t)(s.how == q1opt::Sighting::kNone ? bright[h].Missed() : bright[h].Seen(s.amplitude, LitWith(c[h], cap))));
			{ // the flash on the exposure, from how much of it this one got
				const q1wmr_led_sent *by = LitBy(c[h], cap);
				const bool found = s.how != q1opt::Sighting::kNone;
				SetPhase(h, phase[h].Step(by ? by->offset_us : 0, found, found && by && by->pulse ? s.amplitude / (double)by->pulse : 0));
				st.looking[h] += phase[h].Looking();
			}
			st.awake[h]++, st.how[h][s.how]++;
			st.leds[h] += s.fix.inliers, st.px[h] += s.fix.rmsPx;
			// the light it gives, brought to 1 m and brightness 100 (about 100 when its LEDs flash on the exposure, 1
			// when beside it: q1wmr_ledsync.h, TimeSync)
			if (const int lit = s.how == q1opt::Sighting::kNone ? 0 : LitWith(c[h], cap))
				st.light[h] += s.amplitude * 100.0 / lit * (s.fix.pose.p - hp).Dot(s.fix.pose.p - hp);
		}
		const double ms = (Now() - t0) * 1e3;
		st.sets++, st.ms += ms, st.worst = std::max(st.worst, ms), st.late += ms > 33;
		if (Now() - statAt > 10) {
			if (st.awake[0] || st.awake[1]) {
				char side[2][192];
				for (int h = 0; h < 2; h++) {
					const int *w = st.how[h], found = w[1] + w[2] + w[3];
					snprintf(side[h], sizeof(side[h]),
					         "%s %d of %d (%d by a search, %.1f LEDs, %.2f px), brightness %d, light %.0f, flash at %.1f ms (%d looking)",
					         h ? "right" : "left", found, st.awake[h], w[2] + w[3], found ? (double)st.leds[h] / found : 0.0,
					         found ? st.px[h] / found : 0.0, bright[h].Value(), found ? st.light[h] / found : 0.0,
					         phase[h].Kept() / 1000.0, st.looking[h]);
				}
				WLog("quest1: WMR tracking: %d frame sets, %.1f blobs, %.1f ms (worst %.0f, %d late, %d without the head); %s; %s\n",
				     st.sets, (double)st.blobs / std::max(1, st.sets), st.ms / std::max(1, st.sets), st.worst, st.late, st.noHead,
				     side[0], side[1]);
				for (int h = 0; h < 2; h++) {
					if (!st.touchSets[h])
						continue;
					char fr[q1touch::kFrames][48];
					for (int f = 0; f < q1touch::kFrames; f++)
						snprintf(fr[f], sizeof(fr[f]), "%.1f seen, %.0f %% on a blob, kept %d", st.touchSeen[h][f] / (double)st.touchSets[h],
						         st.touchSeen[h][f] ? 100.0 * st.touchHit[h][f] / st.touchSeen[h][f] : 0.0, st.touchKept[h][f]);
					WLog("quest1: WMR tracking: %s Touch controller in %d frame sets; its LEDs as is: %s; from the IMU: %s; y and z "
					     "negated: %s; both: %s\n", h ? "right" : "left", st.touchSets[h], fr[0], fr[1], fr[2], fr[3]);
				}
			}
			st = Stats();
			statAt = Now();
		}
	}
}

//! What is pressed on it, for the hands / controllers switch and the hotswap (Quest1WmrIn)
void Pressed(int hand, const q1wmr_controller &s, Quest1WmrIn &in)
{
	const uint32_t b = s.buttons;
	const bool sense = s.kind == Q1WMR_KIND_SENSE, g2 = s.kind == Q1WMR_KIND_G2 || sense; // face buttons, no trackpad
	in.button = (b & (Q1WMR_BTN_HOME | Q1WMR_BTN_MENU | Q1WMR_BTN_STICK | Q1WMR_BTN_SQUEEZE)) || s.trigger >= 0.5f ||
	            (s.squeeze >= 0.5f && !sense) || (g2 ? (b & (Q1WMR_BTN_PRIMARY | Q1WMR_BTN_SECONDARY)) != 0 : (b & Q1WMR_BTN_PAD_CLICK) != 0);
	in.what = (b & Q1WMR_BTN_HOME) ? (sense ? "PS button" : "Windows button") : (b & Q1WMR_BTN_MENU) ? "menu button"
	          : s.trigger > 0.05f ? "trigger" : (b & Q1WMR_BTN_SQUEEZE) || (s.squeeze > 0.05f && !sense) ? "grip"
	          : (b & Q1WMR_BTN_STICK) || s.stick[0] * s.stick[0] + s.stick[1] * s.stick[1] > 0.06f ? "thumbstick"
	          : g2 && (b & Q1WMR_BTN_PRIMARY) ? (hand ? "A" : "X") : g2 && (b & Q1WMR_BTN_SECONDARY) ? (hand ? "B" : "Y")
	          : !g2 && (b & (Q1WMR_BTN_PAD_CLICK | Q1WMR_BTN_PAD_TOUCH)) ? "trackpad" : nullptr;
}

//! The buttons, the axes and the battery; with hold, every input released (a controller just taken again: the press that
//! took it is not the game's)
void Update(WmrController *d, const q1wmr_controller &s, double now, bool hold)
{
	const bool sense = d->kind == Q1WMR_KIND_SENSE, g2 = d->kind == Q1WMR_KIND_G2 || sense;
	const uint32_t b = hold ? 0 : s.buttons;
	if (hold) {
		for (int c = 0; c < C_COUNT; c++)
			d->Set(c, 0);
		d->pad.Update(false, 0);
	} else {
	d->Set(C_SYSTEM, (b & Q1WMR_BTN_HOME) ? 1 : 0);
	d->Set(C_MENU, (b & Q1WMR_BTN_MENU) ? 1 : 0);
	d->Set(C_TRIGGER_VALUE, s.trigger);
	d->Set(C_TRIGGER_CLICK, s.trigger > 0.9f ? 1 : 0);
	const bool grip = (b & Q1WMR_BTN_SQUEEZE) || (s.squeeze > 0.9f && !sense); // (the Sense's fingers close: held, not gripped)
	d->Set(C_GRIP_CLICK, grip ? 1 : 0);
	d->Set(C_GRIP_VALUE, g2 && !sense ? s.squeeze : grip ? 1 : 0);
	d->Set(C_STICK_X, s.stick[0]);
	d->Set(C_STICK_Y, s.stick[1]);
	d->Set(C_STICK_CLICK, (b & Q1WMR_BTN_STICK) ? 1 : 0);
	if (g2) {
		d->Set(C_PRIMARY, (b & Q1WMR_BTN_PRIMARY) ? 1 : 0);
		d->Set(C_SECONDARY, (b & Q1WMR_BTN_SECONDARY) ? 1 : 0);
		d->Set(C_PRIMARY_TOUCH, (b & Q1WMR_BTN_PRIMARY_TOUCH) ? 1 : 0);
		d->Set(C_SECONDARY_TOUCH, (b & Q1WMR_BTN_SECONDARY_TOUCH) ? 1 : 0);
		d->Set(C_TRIGGER_TOUCH, (b & Q1WMR_BTN_TRIGGER_TOUCH) ? 1 : 0);
		d->Set(C_GRIP_TOUCH, (b & Q1WMR_BTN_SQUEEZE_TOUCH) ? 1 : 0);
		d->Set(C_STICK_TOUCH, (b & Q1WMR_BTN_STICK_TOUCH) ? 1 : 0);
		if (sense) {
			d->Set(C_GRIP_SENSOR, s.squeeze);
			d->Set(C_TRIGGER_SENSOR, s.pad[0]);
			const uint32_t thumb = Q1WMR_BTN_PRIMARY_TOUCH | Q1WMR_BTN_SECONDARY_TOUCH | Q1WMR_BTN_STICK_TOUCH;
			const float grip = b & Q1WMR_BTN_SQUEEZE ? 1.0f : 0.9f * s.squeeze;
			const float fingers[5] = {b & thumb ? 0.6f : 0.0f, std::max(0.5f * s.pad[0], 0.5f * (s.trigger > 0) + 0.5f * s.trigger), grip, grip, grip};
			d->Fingers(fingers);
		}
	} else {
		const bool touch = b & Q1WMR_BTN_PAD_TOUCH;
		d->Set(C_PAD_X, touch ? s.pad[0] : 0);
		d->Set(C_PAD_Y, touch ? s.pad[1] : 0);
		d->Set(C_PAD_TOUCH, touch ? 1 : 0);
		const bool click = b & Q1WMR_BTN_PAD_CLICK;
		d->Set(C_PAD_CLICK, click ? 1 : 0);
		d->pad.Update(touch || click, s.pad[1]);
		using H = q1wmrpad::Halves;
		d->Set(C_PAD_LOWER_TOUCH, d->pad.Touched(H::LOWER) ? 1 : 0);
		d->Set(C_PAD_LOWER_CLICK, d->pad.Clicked(H::LOWER, click) ? 1 : 0);
		d->Set(C_PAD_UPPER_TOUCH, d->pad.Touched(H::UPPER) ? 1 : 0);
		d->Set(C_PAD_UPPER_CLICK, d->pad.Clicked(H::UPPER, click) ? 1 : 0);
	}
	}

	// battery: an exponential average over ~60 s, given to SteamVR every 10 s
	if (s.battery > 0) {
		const double v = s.battery / 255.0;
		if (d->battery < 0)
			d->battery = v;
		else
			d->battery += (v - d->battery) * std::min(1.0, (now - d->batteryLast) / 60.0);
		d->batteryLast = now;
		if (now - d->batteryAt > 10 && d->container != k_ulInvalidPropertyContainer) {
			d->batteryAt = now;
			VRProperties()->SetFloatProperty(d->container, Prop_DeviceBatteryPercentage_Float, (float)d->battery);
		}
	}

}

bool ReadHand(int hand, q1wmr_controller &out)
{
	static q1wmr_controller last[2]; // the optical thread's
	std::lock_guard<std::mutex> l(g_shmLock);
	if (g_shm)
		ReadSlot(g_shm, hand, out, last[hand]);
	return g_shm != nullptr;
}

//! One controller's pose as given to SteamVR, the update thread's
class Shown
{
public:
	//! its last sure position since it connected (OpenXR local space)
	bool Place(q1opt::V3 &p) const
	{
		if (placed)
			p = place;
		return placed;
	}
	void Reset()
	{
		filter.Reset(), feed.Reset(), link.Reset();
		placed = false, metaSeenAt = 0;
		shown.Reset();
	}
	//! the body's pose at t while sure of it (the stand-in's LEDs are drawn there for that capture)
	bool At(int64_t t, q1opt::Pose &out) const
	{
		q1opt::Estimate e;
		if (!filter.Predict(t, e) || e.posSigma >= kSureM)
			return false;
		out = e.pose;
		return true;
	}
	void Update(WmrController *d, const q1wmr_controller &s)
	{
		feed.Push(s, filter);
		{
			std::lock_guard<std::mutex> l(g_fixes.m);
			for (const Fixes::Fix &f : g_fixes.fix[d->hand])
				filter.Correct(f.t, f.r, f.fresh);
			g_fixes.fix[d->hand].clear();
		}
		DriverPose_t p{};
		p.qWorldFromDriverRotation.w = p.qRotation.w = p.qDriverFromHeadRotation.w = 1;
		p.deviceIsConnected = true;
		const double now = Now();
		if (s.kind != kind) {
			kind = s.kind;
			tuning = kind == Q1WMR_KIND_SENSE ? q1opt::SenseTuning() : q1opt::Tuning();
			tuning.Set(filter);
		}
		q1opt::Estimate e;
		const bool known = filter.Predict(NowNs(), e);
		// The IMU carries it while it is sure of it (about 0.4 s in motion). Then, given to Meta's tracking as its hand's
		// Touch controller (wmr_vtouch.h), it is where Meta's tracker has it: Meta's own prediction of a controller out
		// of sight (user, 2026-12-20). Without (Meta's tracking has another controller for that hand, or none yet), it
		// is held where it was, its orientation still the IMU's, as Windows does. (From 2026-12-20 evening to that night
		// it was kept with the head by a model of ours, wmr_lost.h: not Meta's, the user refused it.)
		const bool sure = known && e.posSigma < tuning.shownSigma;
		q1opt::Pose meta;
		bool metaTracked = false;
		double metaAge;
		const bool metaHas = StandInMeta(d->hand, meta, metaTracked, metaAge);
		// Learnt from Meta's fresh poses only: ours is now's, an older one of Meta's is off by the motion since. Forgotten
		// when Meta's tracker lets it go or says nothing for 1 s (it is no stand-in now), not at a late pose: 2026-12-20,
		// unworn (10 poses a second) a reset at 0.1 s left it unlearnt each time the controller went out of sight.
		if ((!metaHas || metaAge > 1.0) && link.Samples())
			link.Reset();
		const bool metaValid = metaHas && metaAge < 0.25;
		if (metaValid && metaTracked)
			metaSeenAt = now;
		if (sure && e.posSigma < kSureM && metaTracked && metaAge < 0.02) {
			link.Learn(e.pose, meta), off.push_back(link.Off(e.pose, meta)), raw.push_back((meta.p - e.pose.p).Norm());
			Quest1WmrIn other;
			if (Quest1WmrRead(!d->hand, other) && other.havePlace) // is it on the other hand's controller?
				rawOther.push_back((meta.p - q1opt::V3(other.place[0], other.place[1], other.place[2])).Norm());
		}
		const int source = shown.Of(sure, metaValid && link.Known(), s.asleep, filter.Still());
		const bool byMeta = source == q1vt::Shown::kMeta, ours = source == q1vt::Shown::kOurs;
		if (!ours && !placed && !byMeta) { // not placed yet since it connected: no place to give
			p.result = TrackingResult_Running_OutOfRange;
			d->Publish(p);
			return;
		}
		if (known) // out of sight too: the IMU's turn from the last fix on, never Meta's (wmr_vtouch.h, Link)
			rot = e.pose.R;
		static const char *const kSource[3] = {"followed", "out of sight, carried on by Meta's tracker", "out of sight, held"};
		const q1opt::V3 from = ours ? e.pose.p : byMeta ? link.Place(meta, rot) : shown.Ever() ? shown.At() : place;
		// how far the new source has it from where it was shown, and how fresh Meta's sight of it is (2026-12-21)
		// and, after Meta's, how far it took it (2026-12-23: down, as the controller went to sleep)
		if (shown.Ever() && source != shown.By()) {
			WLog("quest1: WMR %s controller: %s, %.0f mm from where it was shown (Meta's tracker saw it %.1f s ago)%s\n",
			     d->hand ? "right" : "left", kSource[source], (shown.At() - from).Norm() * 1e3,
			     metaSeenAt > 0 ? now - metaSeenAt : -1.0,
			     shown.By() == q1vt::Shown::kMeta ? Moved(shown.At() - lostAt).c_str() : "");
			lostAt = shown.At();
		}
		else if (!shown.Ever())
			WLog("quest1: WMR %s controller: %s\n", d->hand ? "right" : "left", kSource[source]);
		const q1opt::V3 at = shown.Step(source, from, now); // from where it was lost, while Meta's tracker carries it
		placed = true;
		byMetaS += byMeta ? now - lastStep : 0;
		if (!ours && !byMeta) // out of sight, or at rest, and not carried on by Meta's tracker: why
			(metaValid ? noLinkS : metaLostS) += now - lastStep;
		lastStep = now;
		if (sure)
			place = e.pose.p, velocity = e.velocity;
		if (now - statAt > 10) {
			if (!off.empty() || byMetaS > 0 || metaLostS + noLinkS > 0) {
				std::sort(off.begin(), off.end());
				std::sort(raw.begin(), raw.end());
				std::sort(rawOther.begin(), rawOther.end());
				int seen, valid, tracked;
				{
					std::lock_guard<std::mutex> l(g_standIn.m);
					seen = g_standIn.seen[d->hand], valid = g_standIn.valid[d->hand], tracked = g_standIn.tracked[d->hand];
					g_standIn.seen[d->hand] = g_standIn.valid[d->hand] = g_standIn.tracked[d->hand] = 0;
				}
				// raw: before the link, so also when it is not learnt (Meta's pose more than 15 cm away: on something else)
				WLog("quest1: WMR %s controller as a Touch one for Meta's tracking: %zu poses of both, Meta's %.1f mm from ours "
				     "(median, 90 %% %.1f; %.1f before the link, %.1f from the other hand's), its frame %.1f mm and %.1f deg off "
				     "the drawn one; %.1f s carried on by Meta's tracker, %.1f s not (%.1f s Meta's pose invalid, %.1f s no link); "
				     "Meta's poses %d, %d valid, %d tracked\n",
				     d->hand ? "right" : "left", off.size(), off.empty() ? 0.0 : off[off.size() / 2] * 1e3,
				     off.empty() ? 0.0 : off[off.size() * 9 / 10] * 1e3, raw.empty() ? 0.0 : raw[raw.size() / 2] * 1e3,
				     rawOther.empty() ? 0.0 : rawOther[rawOther.size() / 2] * 1e3, link.TranslationM() * 1e3,
				     link.RotationDeg(), byMetaS, metaLostS + noLinkS, metaLostS, noLinkS, seen, valid, tracked);
			}
			off.clear(), raw.clear(), rawOther.clear(), byMetaS = metaLostS = noLinkS = 0, statAt = now;
		}
		Quest1FrameApply(p);
		const q1opt::Quat q = ToQuat(rot);
		p.qRotation = {q.w, q.x, q.y, q.z};
		p.vecPosition[0] = at.x, p.vecPosition[1] = at.y, p.vecPosition[2] = at.z;
		const q1wmrpose::Pose g = q1wmrpose::GripInBody(d->kind, d->hand, {s.ring_pos[0], s.ring_pos[1], s.ring_pos[2]});
		p.qDriverFromHeadRotation = {g.r.w, g.r.x, g.r.y, g.r.z};
		p.vecDriverFromHeadTranslation[0] = g.t.x;
		p.vecDriverFromHeadTranslation[1] = g.t.y;
		p.vecDriverFromHeadTranslation[2] = g.t.z;
		// SteamVR predicts with them: the turn in the device's own frame, half of both as for the Touch controllers
		// (controllers_xr.cpp, velocities)
		if (known) {
			const double w[3] = {e.gyro.x, e.gyro.y, e.gyro.z}, v[3] = {e.velocity.x, e.velocity.y, e.velocity.z};
			for (int i = 0; i < 3; i++) {
				p.vecAngularVelocity[i] = kVelocities * w[i];
				p.vecVelocity[i] = ours ? kVelocities * v[i] : 0; // Meta's pose is now's: no velocity of ours on it
			}
		}
		p.poseIsValid = true;
		p.result = TrackingResult_Running_OK;
		d->Publish(p);
	}

private:
	static std::string Moved(const q1opt::V3 &d)
	{
		char b[80];
		snprintf(b, sizeof(b), "; carried on by %.0f mm, %.0f mm up", d.Norm() * 1e3, d.y * 1e3);
		return b;
	}
	static constexpr double kSureM = 0.06, kVelocities = 0.5;
	static q1opt::Quat ToQuat(const q1opt::M3 &r)
	{
		const q1opt::V3 v = q1opt::Log(r);
		const double a = v.Norm(), s = a > 1e-9 ? sin(a / 2) / a : 0.5;
		return {cos(a / 2), v.x * s, v.y * s, v.z * s};
	}
	q1opt::HandFilter filter;
	ImuFeed feed;
	q1opt::M3 rot;
	q1opt::V3 place, velocity;
	q1opt::V3 lostAt; //!< where it was shown at the last change of source
	q1vt::Shown shown;
	q1vt::Link link;
	uint32_t kind = 0;
	q1opt::Tuning tuning; //!< its kind's
	std::vector<double> off; //!< Meta's pose from ours, through the link, since the last log line
	std::vector<double> raw; //!< the same, before the link
	std::vector<double> rawOther; //!< Meta's pose from the other hand's controller
	bool placed = false;
	double lastStep = 0, byMetaS = 0, metaLostS = 0, noLinkS = 0, statAt = 0;
	double metaSeenAt = 0; //!< the last time Meta's tracker had the stand-in in sight (tracked)
};

//! The driver's side of q1vtouch_shm.h (wmr_vtouch.h), written by the poses' thread at each update
class StandInWriter
{
public:
	~StandInWriter()
	{
		if (!m)
			return;
		Begin();
		m->on[0] = m->on[1] = 0;
		End();
		munmap(m, sizeof(*m));
	}
	//! on: each hand's WMR controller is our Touch controller for Meta's tracking (q1vtouch_model.h), its LEDs drawn for the captures
	//! to come
	void Write(const bool on[2], Shown shown[2])
	{
		if (!m && !Open())
			return;
		const double now = Now();
		if (!calibrated && now >= calibAt) {
			calibAt = now + 10;
			calibrated = LoadCameras(cams, camOk);
		}
		int64_t times[3];
		int n;
		{
			std::lock_guard<std::mutex> l(g_standIn.m);
			n = g_standIn.caps.Coming(NowNs() - 30000000, times); // the last one may still wait in camtap
		}
		q1vtouch_set sets[3];
		int made = 0;
		for (int k = 0; k < n && calibrated && (on[0] || on[1]); k++) {
			q1vtouch_set &set = sets[made];
			memset(&set, 0, sizeof(set));
			set.capture_ns = times[k];
			q1opt::M3 hr;
			q1opt::V3 hp;
			if (!HeadAt(times[k], hr, hp))
				continue;
			std::vector<q1opt::View> views;
			int camIndex[Q1CAM_MAX_CAMS];
			for (int c = 0; c < Q1CAM_MAX_CAMS && c < Q1VTOUCH_CAMS; c++) {
				if (!camOk[c])
					continue;
				q1opt::View v;
				v.cam = &cams[c], v.f = cams[c].f, v.worldFromCam = hr * cams[c].R, v.centre = hp + hr * cams[c].t;
				camIndex[views.size()] = c;
				views.push_back(v);
			}
			for (int h = 0; h < 2; h++) {
				q1opt::Pose P;
				if (on[h] && shown[h].At(times[k], P))
					q1vt::Draw(P, leds[h], views, camIndex, kFacing, set);
			}
			made++;
		}
		Begin();
		m->on[0] = on[0], m->on[1] = on[1];
		for (int k = 0; k < made; k++) { // in place of the one of that capture, else of the oldest
			int slot = 0;
			for (int i = 0; i < Q1VTOUCH_SETS; i++) {
				if (llabs(m->set[i].capture_ns - sets[k].capture_ns) < Q1VTOUCH_MATCH_NS) {
					slot = i;
					break;
				}
				if (m->set[i].capture_ns < m->set[slot].capture_ns)
					slot = i;
			}
			m->set[slot] = sets[k];
			m->set_count++;
		}
		End();
	}

private:
	const double kFacing = cos(Q1VTOUCH_DRAWN_DEG * M_PI / 180); // until 2026-12-23 within 70 degrees, for a real one's model
	bool Open()
	{
		const double now = Now();
		if (now < openAt)
			return false;
		openAt = now + 5;
		const int fd = open(Q1VTOUCH_SHM_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		if (fd < 0)
			return false;
		fchmod(fd, 0644); // read by Meta's processes, another user
		if (ftruncate(fd, sizeof(q1vtouch_shm))) {
			close(fd);
			return false;
		}
		void *p = mmap(nullptr, sizeof(q1vtouch_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		close(fd);
		if (p == MAP_FAILED)
			return false;
		m = (q1vtouch_shm *)p;
		Begin();
		memset((char *)m + offsetof(q1vtouch_shm, writer_pid), 0, sizeof(*m) - offsetof(q1vtouch_shm, writer_pid));
		m->writer_pid = (uint32_t)getpid();
		m->version = Q1VTOUCH_VERSION;
		End();
		__atomic_store_n(&m->magic, Q1VTOUCH_MAGIC, __ATOMIC_RELEASE);
		return true;
	}
	void Begin()
	{
		__atomic_store_n(&m->seq, m->seq | 1, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_RELEASE); // before the writes that follow: a store alone does not hold them back
	}
	void End()
	{
		m->update_ns = NowNs();
		__atomic_store_n(&m->seq, (m->seq | 1) + 1, __ATOMIC_SEQ_CST);
	}
	const std::vector<q1opt::Led> leds[2] = {q1touch::VtouchLeds(0), q1touch::VtouchLeds(1)}; //!< as Meta's tracker has them
	q1vtouch_shm *m = nullptr;
	double openAt = 0, calibAt = 0;
	bool calibrated = false;
	q1opt::Camera cams[Q1CAM_MAX_CAMS];
	bool camOk[Q1CAM_MAX_CAMS] = {};
};

void Loop()
{
	pthread_setname_np(pthread_self(), "quest1 wmr");
	Realtime("quest1 wmr", kPosesRt);
	q1wmr::ShmMap map; // q1wmr_shm_map.h: remapped when q1wmrd restarts (it recreates its file)
	double nextOpen = 0;
	bool any = false, wasLive[2] = {}, wasIgnored[2] = {}, hold[2] = {};
	static Shown shown[2];
	static q1wmr_controller read[2]; // ReadSlot's
	uint32_t imuSeen[2] = {};
	double speed[2] = {};
	static q1hand::Motion motion[2]; // every IMU sample, for the hands / controllers switch
	Quest1WmrIn last[2]; // what Quest1WmrRead gives, kept through a time put aside (its place where it was put down)
	StandInWriter standIn;
	while (g_running) {
		// 90 Hz while a controller is connected, 2 Hz otherwise (the file is only looked at)
		std::this_thread::sleep_for(std::chrono::milliseconds(any ? 11 : 500));
		const double now = Now();
		if (map.Get() && !any && now >= nextOpen && map.Replaced(Q1WMR_SHM_PATH)) {
			{
				std::lock_guard<std::mutex> l(g_shmLock);
				g_shm = nullptr;
			}
			map.Close();
			WLog("quest1: q1wmrd restarted, mapping its new file\n");
		}
		if (!map.Get()) {
			if (now < nextOpen)
				continue;
			nextOpen = now + 5;
			if (!map.Open(Q1WMR_SHM_PATH))
				continue;
			std::lock_guard<std::mutex> l(g_shmLock);
			g_shm = map.Get();
		} else if (!any && now >= nextOpen) {
			nextOpen = now + 2;
		}
		q1wmr_shm *shm = map.Get();
		any = false;
		bool standInOn[2] = {};
		for (int h = 0; h < 2; h++) {
			q1wmr_controller s;
			ReadSlot(shm, h, s, read[h]);
			const bool live = Live(s, NowNs());
			WmrController *d = g_dev[h];
			if (live && (!d || d->kind != s.kind)) {
				WmrController *n = g_devs[h][s.kind];
				if (!n) {
					n = new WmrController(h, s.kind);
					if (!VRServerDriverHost()->TrackedDeviceAdded(n->Serial(), TrackedDeviceClass_Controller, n)) {
						WLog("quest1: TrackedDeviceAdded refused the WMR %s controller\n", h ? "right" : "left");
						delete n;
						continue;
					}
					g_devs[h][s.kind] = n;
				}
				if (d) { // another kind in that hand: the last one's device goes, this one comes as a new connection
					DriverPose_t p{};
					p.qWorldFromDriverRotation.w = p.qDriverFromHeadRotation.w = p.qRotation.w = 1;
					p.deviceIsConnected = false;
					p.result = TrackingResult_Uninitialized;
					d->Publish(p);
					WLog("quest1: WMR %s controller: a %s one now\n", h ? "right" : "left", kKindName[s.kind]);
					wasLive[h] = false;
				}
				g_dev[h] = d = n;
			}
			if (!d)
				continue;
			if (live)
				g_connected |= 1 << h;
			else
				g_connected &= ~(1 << h);
			if (live) {
				any = true;
				const bool ignored = g_ignored[h];
				if (!wasLive[h] || ignored != wasIgnored[h]) {
					// then the optical thread's while in use; none when SteamVR stops
					SetLeds(h, ignored ? q1wmrleds::kMin : q1wmrleds::kStart);
					shown[h].Reset();
					hold[h] = !ignored; // the press that turned it on or took it again is not the game's
					if (wasLive[h] && !ignored)
						g_epoch[h]++;
					if (!wasLive[h])
						last[h] = Quest1WmrIn(), imuSeen[h] = s.imu_count, speed[h] = 0, motion[h].Reset();
					else
						WLog("quest1: WMR %s controller %s\n", h ? "right" : "left",
						     ignored ? "put aside: not in SteamVR, its LEDs at their lowest" : "in use again");
					if (ignored) {
						DriverPose_t p{};
						p.qWorldFromDriverRotation.w = p.qDriverFromHeadRotation.w = p.qRotation.w = 1;
						p.deviceIsConnected = false;
						p.result = TrackingResult_Uninitialized;
						d->Publish(p);
					}
				}
				wasIgnored[h] = ignored;
				Quest1WmrIn in = last[h];
				in.connected = true;
				in.asleep = s.asleep != 0;
				Pressed(h, s, in);
				{ // the IMU's turn rate: the mean of the samples since the last update (none while at rest: the last)
					uint32_t k = s.imu_count - imuSeen[h] > Q1WMR_IMU_RING ? s.imu_count - Q1WMR_IMU_RING : imuSeen[h];
					double sum = 0;
					int n = 0;
					for (; k != s.imu_count; k++, n++) {
						const q1wmr_imu_sample &m = s.imu[k % Q1WMR_IMU_RING];
						const float *g = m.gyro;
						sum += sqrt((double)g[0] * g[0] + (double)g[1] * g[1] + (double)g[2] * g[2]);
						// the world's up in the controller's axes (q: w, x, y, z, controller to world)
						const double w = m.q[0], x = m.q[1], y = m.q[2], z = m.q[3];
						const double rate[3] = {g[0], g[1], g[2]},
						             up[3] = {2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)};
						motion[h].Add(m.time_ns * 1e-9, rate, up);
					}
					imuSeen[h] = s.imu_count;
					if (n)
						speed[h] = sum / n;
					in.angSpeed = s.asleep ? 0 : speed[h];
					in.still = motion[h].At(NowNs() * 1e-9);
				}
				if (hold[h] && !in.what)
					hold[h] = false;
				if (!ignored) {
					d->SetRole(g_otherHand[h] ? !h : h);
					Update(d, s, now, hold[h]);
					shown[h].Update(d, s);
					q1opt::V3 at;
					if (shown[h].Place(at))
						in.havePlace = true, in.place[0] = at.x, in.place[1] = at.y, in.place[2] = at.z;
				} else {
					Update(d, s, now, true); // the battery
				}
				last[h] = in;
				// a Touch controller for Meta's tracking while it has its hand (wmr_vtouch.h)
				standInOn[h] = !ignored && g_replaces[h];
				std::lock_guard<std::mutex> l(g_in.m);
				g_in.in[h] = in;
			} else if (wasLive[h]) {
				{
					std::lock_guard<std::mutex> l(g_in.m);
					g_in.in[h] = Quest1WmrIn();
				}
				SetLeds(h, 0);
				DriverPose_t p{};
				p.qWorldFromDriverRotation.w = p.qDriverFromHeadRotation.w = p.qRotation.w = 1;
				p.deviceIsConnected = false;
				p.result = TrackingResult_Uninitialized;
				d->Publish(p);
				WLog("quest1: WMR %s controller disconnected\n", h ? "right" : "left");
			}
			wasLive[h] = live;
		}
		standIn.Write(standInOn, shown);
	}
	for (int h = 0; h < 2; h++) {
		if (wasLive[h])
			SetLeds(h, 0);
		SetPhase(h, 0); // q1wmrd's own until the next driver finds it again
	}
	{
		std::lock_guard<std::mutex> l(g_shmLock);
		g_shm = nullptr;
	}
	map.Close();
}

} // namespace

bool Quest1WmrConnected() { return g_connected.load() != 0; }
bool Quest1WmrConnected(int hand) { return (g_connected.load() >> hand) & 1; }
void Quest1WmrSetOtherHand(int hand, bool other) { g_otherHand[hand] = other; }
void Quest1WmrSetIgnored(int hand, bool ignored) { g_ignored[hand] = ignored; }
bool Quest1WmrRead(int hand, Quest1WmrIn &out)
{
	std::lock_guard<std::mutex> l(g_in.m);
	out = g_in.in[hand];
	return out.connected;
}
void Quest1WmrStandInSeen(int hand, const double pos[3], const double q[4], bool valid, bool tracked)
{
	if (hand < 0 || hand > 1)
		return;
	std::lock_guard<std::mutex> l(g_standIn.m);
	g_standIn.meta[hand].p = q1opt::V3(pos[0], pos[1], pos[2]);
	g_standIn.meta[hand].R = q1opt::FromQuat(q);
	g_standIn.metaValid[hand] = valid, g_standIn.metaTracked[hand] = tracked;
	g_standIn.metaAt[hand] = Now();
	g_standIn.seen[hand]++, g_standIn.valid[hand] += valid, g_standIn.tracked[hand] += tracked;
}

void Quest1WmrSetReplaces(int hand, bool replaces)
{
	g_replaces[hand] = replaces;
	std::lock_guard<std::mutex> l(g_shmLock);
	if (g_shm)
		__atomic_store_n(&g_shm->hand[hand].touch_off, replaces ? 1u : 0u, __ATOMIC_RELEASE);
}

bool Quest1WmrReplaces(int hand) { return g_replaces[hand]; }

void Quest1WmrSetHeadPoseAt(std::function<bool(int64_t monoNs, HmdMatrix34_t &raw)> headAt)
{
	std::lock_guard<std::mutex> l(g_headAtLock);
	g_headAt = std::move(headAt);
}

void Quest1WmrTouchSeen(int hand, const double pos[3], const double q[4])
{
	if (hand < 0 || hand > 1)
		return;
	q1touch::History::Sample s;
	s.t = NowNs(), s.p = q1opt::V3(pos[0], pos[1], pos[2]);
	memcpy(s.q, q, sizeof(s.q));
	std::lock_guard<std::mutex> l(g_touch.m);
	g_touch.hist[hand].Add(s);
	g_touch.at[hand] = Now();
}

void Quest1Wmr::OnEvent(const VREvent_t &e)
{
	if (e.eventType != VREvent_Input_HapticVibration)
		return;
	const VREvent_HapticVibration_t &v = e.data.hapticVibration;
	for (int h = 0; h < 2; h++) {
		WmrController *d = g_dev[h];
		if (!d || !d->activated || v.componentHandle != d->haptic)
			continue;
		std::lock_guard<std::mutex> l(g_shmLock);
		if (!g_shm)
			return;
		q1wmr_controller *s = &g_shm->hand[h];
		// SteamVR's short pulses (legacy TriggerHapticPulse: a few ms, or 0) would not be felt: 20 ms at least
		s->haptic_amplitude = v.fAmplitude;
		s->haptic_seconds = v.fAmplitude > 0 ? std::max(v.fDurationSeconds, 0.02f) : 0;
		__atomic_fetch_add(&s->haptic_seq, 1, __ATOMIC_RELEASE);
		return;
	}
}

void Quest1Wmr::Init()
{
	if (g_running)
		return;
	g_running = true;
	g_thread = std::thread(Loop);
	g_optThread = std::thread(OpticalLoop);
}

void Quest1Wmr::Shutdown()
{
	g_running = false;
	if (g_optThread.joinable())
		g_optThread.join();
	if (g_thread.joinable())
		g_thread.join();
}
