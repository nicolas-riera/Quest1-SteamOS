// Windows Mixed Reality motion controllers for driver_quest1 (docs/wmr-controllers.md).
//
// q1wmrd (src/q1wmr) reads the controllers over Bluetooth and writes, per hand, buttons, axes and an IMU orientation
// whose yaw is arbitrary. This file gives them to SteamVR:
// - the reference design and the Samsung Odyssey as "holographic_controller" (SteamVR's type for WMR controllers, which
//   games have bindings for), the HP G2 as "hpmotioncontroller"; render models made by mkwmrmodel.py
//   ({quest1}quest1_wmr_<kind>_<hand>), the grip pose being their origin;
// - the orientation: aim = yaw * imu * P_aim, grip = aim * P_aim_grip, with Monado's per-model offsets (thaytan's
//   dev-constellation-controller-tracking branch, wmr_controller_og.c / wmr_controller_hp.c, BSL-1.0). The reference
//   controller's P_aim_grip is the inverse of the immersive-web model's POINTING_POSE (35 degrees, 2.6 / 7.9 cm). yaw
//   puts the controller's heading on the head's when it connects and whenever the Windows button is held 1.2 s (as the
//   Touch controllers, controllers_update.cpp);
// - the position: from the LEDs in the cameras' CONTROLLER frames (OpticalLoop below, wmr_track.h), which also gives
//   the heading, carried between frame sets and for 300 ms without any by the IMU (wmr_fusion.h); then held where it
//   was seen last, as Windows does (no arm model: the user, 2026-12-18, did not want a guessed position); before any
//   optical fix, not tracked. At rest (StillDetector, wmr_fusion.h) it is only looked for where it was, not searched.
// Poses are in SteamVR's raw space (the HMD's, read with GetRawTrackedDevicePoses), so the driver-from-world
// transforms are identity.
// Haptics: SteamVR's vibration events go to q1wmrd through the shared memory (amplitude, duration, a counter).
// Battery: the controller's Battery Strength (0..255) sags while it works (189 at rest, 156 after 20 s of use): it is
// smoothed over ~1 minute and given to SteamVR every 10 s.

#include "wmr.h"

#include "../q1wmr/q1wmr_shm.h"
#include "../q1wmr/q1wmr_shm_map.h"
#include "camera.h"
#include "quest1_camera_ring.h"
#include "wmr_fusion.h"
#include "wmr_track.h"

#include <openvr_driver.h>

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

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

struct Q
{
	double w = 1, x = 0, y = 0, z = 0;
};
struct V
{
	double x = 0, y = 0, z = 0;
};
struct Pose
{
	Q r;
	V t;
};

Q Mul(const Q &a, const Q &b)
{
	return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
	        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
V Rot(const Q &q, const V &v)
{
	const double tx = 2 * (q.y * v.z - q.z * v.y), ty = 2 * (q.z * v.x - q.x * v.z), tz = 2 * (q.x * v.y - q.y * v.x);
	return {v.x + q.w * tx + (q.y * tz - q.z * ty), v.y + q.w * ty + (q.z * tx - q.x * tz),
	        v.z + q.w * tz + (q.x * ty - q.y * tx)};
}
Pose Compose(const Pose &a, const Pose &b) // b in a's frame
{
	V t = Rot(a.r, b.t);
	return {Mul(a.r, b.r), {a.t.x + t.x, a.t.y + t.y, a.t.z + t.z}};
}
Q YawQ(double yaw) { return {cos(yaw / 2), 0, sin(yaw / 2), 0}; }
//! the heading of a frame's -z, about the world's +y
double Heading(const Q &q)
{
	V f = Rot(q, {0, 0, -1});
	return atan2(-f.x, -f.z);
}

// Monado's (thaytan's branch) offsets: aim in the IMU frame, grip in the aim frame. [kind][hand]
const Pose kAim[4][2] = {
    {},
    {{{0.994056, 0, 0.108867, 0}, {-0.014322, 0.018838, 0}}, {{0.994056, 0, -0.108867, 0}, {0.014322, 0.018838, 0}}},
    {{{0.971366, -0.076448, -0.017649, 0.224258}, {-0.020508, 0.018774, 0}},
     {{0.971366, -0.076448, 0.017649, -0.224258}, {0.020508, 0.018774, 0}}},
    {{{1, 0, 0, 0}, {0, 0, 0}}, {{1, 0, 0, 0}, {0, 0, 0}}},
};
const Pose kAimGrip[4][2] = {
    {},
    {{{0.953717, 0.300706, 0, 0}, {0, -0.026310, 0.078693}}, {{0.953717, 0.300706, 0, 0}, {0, -0.026310, 0.078693}}},
    {{{0.953717, 0.300706, 0, 0}, {0, -0.079738, -0.035449}}, {{0.953717, 0.300706, 0, 0}, {0, -0.079738, -0.035449}}},
    {{{0.953717, 0.300705, 0, 0}, {0.000683, -0.015332, 0.068270}},
     {{0.953717, 0.300705, 0, 0}, {-0.000683, -0.015332, 0.068270}}},
};
const char *const kKindName[4] = {"", "reference", "odyssey", "g2"};

enum Comp
{
	C_SYSTEM,
	C_MENU,
	C_TRIGGER_VALUE,
	C_TRIGGER_CLICK,
	C_GRIP_CLICK,
	C_GRIP_VALUE, // G2
	C_STICK_X,
	C_STICK_Y,
	C_STICK_CLICK,
	C_PAD_X, // reference, Odyssey
	C_PAD_Y,
	C_PAD_TOUCH,
	C_PAD_CLICK,
	C_PRIMARY,   // G2: A / X
	C_SECONDARY, // G2: B / Y
	C_COUNT
};
bool IsScalar(int c)
{
	return c == C_TRIGGER_VALUE || c == C_GRIP_VALUE || c == C_STICK_X || c == C_STICK_Y || c == C_PAD_X || c == C_PAD_Y;
}

class WmrController : public ITrackedDeviceServerDriver
{
public:
	WmrController(int hand, uint32_t kind) : hand(hand), kind(kind)
	{
		serial = std::string("QUEST1-WMR-") + (hand ? "Right" : "Left");
	}
	virtual ~WmrController() = default;
	const char *Serial() const { return serial.c_str(); }

	EVRInitError Activate(uint32_t objectId) override
	{
		id = objectId;
		PropertyContainerHandle_t c = VRProperties()->TrackedDeviceToPropertyContainer(id);
		CVRPropertyHelpers *p = VRProperties();
		const bool g2 = kind == Q1WMR_KIND_G2;
		static const char *const model[4] = {"", "WindowsMR: 0x045E/0x065B", "WindowsMR: 0x045E/0x065D",
		                                     "WindowsMR: 0x045E/0x066A"};
		p->SetStringProperty(c, Prop_ModelNumber_String, model[kind]);
		p->SetStringProperty(c, Prop_SerialNumber_String, Serial());
		p->SetStringProperty(c, Prop_ManufacturerName_String, "WindowsMR");
		p->SetStringProperty(c, Prop_TrackingSystemName_String, "quest1");
		char rm[64];
		snprintf(rm, sizeof(rm), "{quest1}quest1_wmr_%s_%s", kKindName[kind], hand ? "right" : "left");
		p->SetStringProperty(c, Prop_RenderModelName_String, rm);
		p->SetStringProperty(c, Prop_RegisteredDeviceType_String, (std::string("quest1/") + Serial()).c_str());
		p->SetStringProperty(c, Prop_InputProfilePath_String,
		                     g2 ? "{quest1}/input/quest1_wmr_g2_profile.json" : "{quest1}/input/quest1_wmr_profile.json");
		p->SetStringProperty(c, Prop_ControllerType_String, g2 ? "hpmotioncontroller" : "holographic_controller");
		p->SetInt32Property(c, Prop_ControllerRoleHint_Int32,
		                    hand ? TrackedControllerRole_RightHand : TrackedControllerRole_LeftHand);
		p->SetBoolProperty(c, Prop_DeviceCanPowerOff_Bool, false);
		p->SetBoolProperty(c, Prop_WillDriftInYaw_Bool, true);
		IVRDriverInput *in = VRDriverInput();
		for (auto &h : comp)
			h = k_ulInvalidInputComponentHandle;
		in->CreateBooleanComponent(c, "/input/system/click", &comp[C_SYSTEM]);
		in->CreateBooleanComponent(c, "/input/application_menu/click", &comp[C_MENU]);
		in->CreateScalarComponent(c, "/input/trigger/value", &comp[C_TRIGGER_VALUE], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedOneSided);
		in->CreateBooleanComponent(c, "/input/trigger/click", &comp[C_TRIGGER_CLICK]);
		in->CreateBooleanComponent(c, "/input/grip/click", &comp[C_GRIP_CLICK]);
		if (g2)
			in->CreateScalarComponent(c, "/input/grip/value", &comp[C_GRIP_VALUE], VRScalarType_Absolute,
			                          VRScalarUnits_NormalizedOneSided);
		in->CreateScalarComponent(c, "/input/joystick/x", &comp[C_STICK_X], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedTwoSided);
		in->CreateScalarComponent(c, "/input/joystick/y", &comp[C_STICK_Y], VRScalarType_Absolute,
		                          VRScalarUnits_NormalizedTwoSided);
		in->CreateBooleanComponent(c, "/input/joystick/click", &comp[C_STICK_CLICK]);
		if (g2) {
			in->CreateBooleanComponent(c, hand ? "/input/a/click" : "/input/x/click", &comp[C_PRIMARY]);
			in->CreateBooleanComponent(c, hand ? "/input/b/click" : "/input/y/click", &comp[C_SECONDARY]);
		} else {
			in->CreateScalarComponent(c, "/input/trackpad/x", &comp[C_PAD_X], VRScalarType_Absolute,
			                          VRScalarUnits_NormalizedTwoSided);
			in->CreateScalarComponent(c, "/input/trackpad/y", &comp[C_PAD_Y], VRScalarType_Absolute,
			                          VRScalarUnits_NormalizedTwoSided);
			in->CreateBooleanComponent(c, "/input/trackpad/touch", &comp[C_PAD_TOUCH]);
			in->CreateBooleanComponent(c, "/input/trackpad/click", &comp[C_PAD_CLICK]);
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
		if (IsScalar(c))
			VRDriverInput()->UpdateScalarComponent(comp[c], v, 0);
		else
			VRDriverInput()->UpdateBooleanComponent(comp[c], v != 0, 0);
	}
	void Publish(const DriverPose_t &p)
	{
		{
			std::lock_guard<std::mutex> l(poseLock);
			pose = p;
		}
		const uint32_t dev = id.load();
		if (activated && dev != k_unTrackedDeviceIndexInvalid)
			VRServerDriverHost()->TrackedDevicePoseUpdated(dev, p, sizeof(p));
	}

	const int hand;
	const uint32_t kind;
	std::string serial;
	std::atomic<bool> activated{false};
	std::atomic<uint32_t> id{k_unTrackedDeviceIndexInvalid};
	double yaw = 0;          //!< update thread: the heading correction
	bool aligned = false;    //!< update thread: yaw set since the controller connected
	double homeSince = -1;   //!< update thread: when the Windows button went down
	bool homeAligned = false;
	double battery = -1;     //!< update thread: smoothed Battery Strength, 0..1
	double batteryAt = 0;    //!< update thread: when it was last given to SteamVR
	double batteryLast = 0;  //!< update thread: the last sample's time
	bool optical = false;    //!< update thread: placed by the cameras (else held, or not tracked yet)
	bool everOptical = false; //!< update thread: found by the cameras since it connected
	V lastOptAim;            //!< update thread: the aim position the cameras gave last
	V heldAim;               //!< update thread: where it was lost
	bool resting = false;    //!< update thread: at rest (logged when it changes)
	V corr;                  //!< update thread: shown minus computed position, fading (no jump when found again)
	V lastShown;
	double lastUpdate = 0;
	PropertyContainerHandle_t container = k_ulInvalidPropertyContainer;
	VRInputComponentHandle_t haptic = k_ulInvalidInputComponentHandle;

private:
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
q1wmr_shm *g_shm = nullptr;        //!< mapped by the update thread; written by OnEvent (haptics) too
std::mutex g_shmLock;
std::thread g_thread;
std::atomic<WmrController *> g_dev[2] = {{nullptr}, {nullptr}}; //!< set once by the update thread, read by OnEvent

// --- optical tracking (docs/wmr-controllers.md, "Optical tracking") ---------------------------------------------------

std::mutex g_headAtLock;
std::function<bool(int64_t, HmdMatrix34_t &)> g_headAt; //!< the head pose in the raw space at a CLOCK_MONOTONIC time

//! What the update thread shares with the optical thread per controller: its LEDs and the position filter
//! (wmr_fusion.h), fed with every IMU sample by the update thread, corrected at each fix by the optical thread.
struct HandState
{
	std::mutex m;
	bool connected = false;
	std::vector<q1opt::Led> leds;
	q1opt::HandFilter filt;
	q1opt::StillDetector still;
	q1opt::V3 lastFixP;   //!< the last fix the filter took, and its capture
	int64_t lastFixNs = 0;
	uint32_t imuCount = 0; //!< q1wmrd's count of the last sample taken
	bool imuStarted = false;
	//! the samples q1wmrd wrote since the last call (its ring holds the last ~280 ms), the LEDs when they change
	void Push(const q1wmr_controller &c, double heading)
	{
		std::lock_guard<std::mutex> l(m);
		connected = true;
		const uint32_t count = c.imu_count;
		uint32_t k = imuStarted ? imuCount : count;
		if (count - k > Q1WMR_IMU_RING)
			k = count - Q1WMR_IMU_RING;
		for (; k != count; k++) {
			const q1wmr_imu_sample &smp = c.imu[k % Q1WMR_IMU_RING];
			filt.Imu(smp.time_ns, q1opt::Quat{smp.q[0], smp.q[1], smp.q[2], smp.q[3]},
			         q1opt::V3(smp.lin_acc[0], smp.lin_acc[1], smp.lin_acc[2]), heading);
			still.Sample(smp.time_ns, q1opt::V3(smp.gyro[0], smp.gyro[1], smp.gyro[2]),
			             q1opt::V3(smp.lin_acc[0], smp.lin_acc[1], smp.lin_acc[2]));
		}
		imuCount = count, imuStarted = true;
		if (leds.size() != c.led_count) {
			leds.clear();
			for (uint32_t i = 0; i < c.led_count && i < Q1WMR_MAX_LEDS; i++) {
				q1opt::Led led;
				led.pos = q1opt::V3(c.led_pos[i][0], c.led_pos[i][1], c.led_pos[i][2]);
				led.normal = q1opt::V3(c.led_normal[i][0], c.led_normal[i][1], c.led_normal[i][2]).Unit();
				leds.push_back(led);
			}
		}
	}
	void Disconnect()
	{
		std::lock_guard<std::mutex> l(m);
		connected = false;
		filt.Reset();
		still.Reset();
		lastFixNs = 0;
		imuStarted = false;
	}
	//! the IMU's orientation at a capture, the filter's position there, and the LEDs
	bool At(int64_t t, q1opt::HandInput &out)
	{
		std::lock_guard<std::mutex> l(m);
		out = q1opt::HandInput();
		if (!connected || leds.size() < 4 || !filt.OrientationAt(t, out.imu))
			return false;
		q1opt::V3 v;
		out.havePred = t - filt.LastFix() < 500000000 && filt.At(t, out.predP, v, &out.predSigma);
		if (still.Resting()) {
			// at rest: where it was seen once it stopped (a fix after its last motion, or within the dead reckoning
			// before it), else nowhere known: then not searched for until it moves
			out.noSearch = true;
			if (!out.havePred && lastFixNs && lastFixNs >= still.LastMotion() - 300000000)
				out.havePred = true, out.predP = lastFixP, out.predSigma = 0.01;
		}
		out.leds = leds;
		out.connected = true;
		return true;
	}
} g_hand[2];

//! The Touch controllers' grips where Meta's tracking sees them (their LEDs flash in the same CONTROLLER frames)
struct TouchSeen
{
	std::mutex m;
	double p[2][3] = {};
	int64_t at[2] = {};
} g_touch;

//! The IMU carries the position this long after the last fix (test_wmr_fusion.cpp: 17 mm off after 200 ms of a fast
//! swing); then the controller is held where it was (Update).
const int64_t kDeadReckonNs = 300000000;

std::mutex g_fixLock;
q1opt::HandFix g_fix[2]; //!< the optical thread's last fixes, read by the update thread
std::thread g_optThread;

//! CLOCK_MONOTONIC nanoseconds
int64_t NowNs()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

//! camtap's ring of CONTROLLER frame sets (quest1_camera_ring.h), mapped read-only once it exists
class CtlFrames
{
public:
	~CtlFrames()
	{
		if (base)
			munmap((void *)base, len);
	}
	//! Asks camtap for the frames (the .want file, every second) and waits up to 100 ms for a new frame set.
	const q1cam_ring_slot *Next(const uint8_t *&pixels)
	{
		const int64_t t = NowNs();
		if (t - touched > 1000000000) {
			touched = t;
			int fd = open(Q1CAM_CTL_RING_PATH ".want", O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
			if (fd >= 0) {
				futimens(fd, nullptr);
				close(fd);
			}
		}
		if (!base && !Open())
			return nullptr;
		for (int i = 0; i < 25; i++) {
			const uint32_t wc = __atomic_load_n(&hdr()->write_count, __ATOMIC_ACQUIRE);
			if (wc != last) {
				last = wc;
				const uint32_t k = (wc - 1) % hdr()->slot_count;
				pixels = base + hdr()->header_size + (size_t)k * hdr()->slot_bytes;
				return &hdr()->slot[k];
			}
			usleep(4000);
		}
		return nullptr;
	}

private:
	const q1cam_ring_header *hdr() const { return (const q1cam_ring_header *)base; }
	bool Open()
	{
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
					base = (const uint8_t *)m, len = st.st_size, last = h->write_count;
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
	int64_t touched = 0;
};

//! Sets the LEDs' pulse q1wmrd asks each controller for (0: none), and their phase (LedPhase)
void SetLeds(int hand, uint32_t pulse, int adjUs = 0, int ditherUs = 0)
{
	std::lock_guard<std::mutex> l(g_shmLock);
	if (!g_shm)
		return;
	q1wmr_controller *c = &g_shm->hand[hand];
	__atomic_store_n(&c->led_phase_adj_us, adjUs, __ATOMIC_RELEASE);
	__atomic_store_n(&c->led_dither_us, ditherUs, __ATOMIC_RELEASE);
	__atomic_store_n(&c->led_pulse, pulse, __ATOMIC_RELEASE);
}

//! How q1wmrd timed the LEDs for the exposure captured at cap (its led_sent ring); false when it did not
bool LedsSentFor(int hand, int64_t cap, int &adjUs, int &ditherUs)
{
	std::lock_guard<std::mutex> l(g_shmLock);
	if (!g_shm)
		return false;
	const q1wmr_controller *c = &g_shm->hand[hand];
	const uint32_t n = __atomic_load_n(&c->led_sent_count, __ATOMIC_ACQUIRE);
	for (uint32_t i = 0; i < Q1WMR_LED_RING && i < n; i++) {
		const q1wmr_led_sent e = c->led_sent[(n - 1 - i) % Q1WMR_LED_RING];
		if (llabs(e.exposure_ns - cap) < 3000000) {
			adjUs = e.adj_us, ditherUs = e.dither_us;
			return true;
		}
	}
	return false;
}

void OpticalLoop()
{
	pthread_setname_np(pthread_self(), "quest1 wmropt");
	std::vector<q1opt::Camera> cams(4);
	bool camOk[4] = {};
	bool calibrated = false;
	double calibTried = -100;
	CtlFrames frames;
	q1opt::Tracker tracker;
	q1opt::LedPhase phase[2];
	int pulse[2] = {399, 399}, missed[2] = {};
	bool pulsing[2] = {};
	std::vector<q1opt::View> views;
	std::vector<q1opt::Blob> blobs;
	// statistics, logged every 30 s while a controller is connected
	int stFrames = 0, stBlobs = 0, stFound[2] = {}, stSearched[2] = {}, stFail = 0, stFailIn = 0, stFailExp = 0;
	int stRefused = 0, stAvoided = 0;
	double stFailRms = 0;
	double stMs = 0, stAt = Now();
	while (g_running) {
		const int conn = g_connected.load();
		for (int h = 0; h < 2; h++)
			if (!(conn & (1 << h)) && pulsing[h]) {
				SetLeds(h, 0);
				pulsing[h] = false;
				tracker.Forget(h);
				phase[h] = q1opt::LedPhase();
				std::lock_guard<std::mutex> l(g_fixLock);
				g_fix[h] = q1opt::HandFix();
			}
		if (!conn) {
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			continue;
		}
		if (!calibrated) {
			if (Now() - calibTried < 10) {
				std::this_thread::sleep_for(std::chrono::milliseconds(200));
				continue;
			}
			calibTried = Now();
			for (const Quest1CamCalib &c : Quest1CameraCalibration()) {
				if (c.id < 0 || c.id > 3)
					continue;
				q1opt::Camera &m = cams[c.id];
				m.f = c.f, m.cx = c.cx, m.cy = c.cy, m.w = c.w, m.h = c.h;
				memcpy(m.k, c.k, sizeof(m.k));
				memcpy(m.p, c.p, sizeof(m.p));
				for (int r = 0; r < 3; r++)
					for (int k = 0; k < 3; k++)
						m.R.m[r][k] = c.R[r][k];
				m.t = q1opt::V3(c.t[0], c.t[1], c.t[2]);
				camOk[c.id] = calibrated = true;
			}
			WLog("quest1: WMR optical tracking: %s\n", calibrated ? "cameras calibrated" : "no camera calibration");
			continue;
		}
		for (int h = 0; h < 2; h++)
			if (conn & (1 << h)) {
				SetLeds(h, (uint32_t)pulse[h], phase[h].Adj(), phase[h].ditherUs);
				pulsing[h] = true;
			}
		const uint8_t *px = nullptr;
		const q1cam_ring_slot *slot = frames.Next(px);
		if (!slot)
			continue;
		const int64_t t0 = NowNs();
		const uint32_t seq = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
		const int64_t cap = slot->capture_mono_ns;
		if ((seq & 1) || slot->frame_type != Q1CAM_FRAME_CONTROLLER || !cap)
			continue;
		HmdMatrix34_t head;
		bool haveHead = false;
		{
			std::lock_guard<std::mutex> l(g_headAtLock);
			haveHead = g_headAt && g_headAt(cap, head);
		}
		if (!haveHead)
			continue;
		q1opt::M3 hr;
		for (int r = 0; r < 3; r++)
			for (int k = 0; k < 3; k++)
				hr.m[r][k] = head.m[r][k];
		const q1opt::V3 ht(head.m[0][3], head.m[1][3], head.m[2][3]);
		views.clear();
		int nb = 0;
		for (uint32_t c = 0; c < slot->ncams && c < Q1CAM_MAX_CAMS; c++) {
			const q1cam_ring_cam &rc = slot->cam[c];
			if (!rc.present || rc.cam_id > 3 || !camOk[rc.cam_id] || rc.width != 640 || rc.height != 480)
				continue;
			const q1opt::Camera &cm = cams[rc.cam_id];
			q1opt::FindBlobs(px + rc.offset, 640, 480, (int)rc.stride, 64, 300, blobs);
			q1opt::View v;
			v.centre = ht + hr * cm.t;
			v.worldFromCam = hr * cm.R;
			v.cam = &cm;
			v.f = cm.f;
			v.blobs = blobs;
			for (const q1opt::Blob &b : blobs)
				v.rays.push_back(v.worldFromCam * cm.Unproject(b.x, b.y));
			nb += (int)blobs.size();
			views.push_back(std::move(v));
		}
		if (__atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE) != seq) // camtap wrote over it meanwhile
			continue;
		q1opt::HandInput in[2];
		for (int h = 0; h < 2; h++)
			if (conn & (1 << h))
				g_hand[h].At(cap, in[h]);
		// the Touch controllers Meta's tracking saw around the capture: their LEDs are in these frames too
		std::vector<q1opt::Avoid> avoid;
		{
			std::lock_guard<std::mutex> l(g_touch.m);
			for (int h = 0; h < 2; h++)
				if (g_touch.at[h] && llabs(g_touch.at[h] - cap) < 150000000)
					avoid.push_back(q1opt::Avoid{q1opt::V3(g_touch.p[h][0], g_touch.p[h][1], g_touch.p[h][2]), 0.15});
		}
		tracker.Step(views, in, cap, avoid);
		for (const q1opt::View &v : views)
			for (int o : v.owner)
				stAvoided += o == q1opt::Tracker::kAvoided;
		for (int h = 0; h < 2; h++) {
			if (!in[h].connected)
				continue;
			const q1opt::HandFix &f = tracker.Fix(h);
			bool now = f.valid && f.captureNs == cap;
			if (now) {
				// the position filter takes the fix at its capture (or refuses a jump it can't explain)
				const double sigma = std::max(0.0015, f.rmsPx * f.distance / 191 * 2 / sqrt(std::max(1, f.inliers - 2)));
				std::lock_guard<std::mutex> l(g_hand[h].m);
				if (!g_hand[h].filt.Correct(cap, f.pose.p, sigma))
					now = false, stRefused++;
				else
					g_hand[h].lastFixP = f.pose.p, g_hand[h].lastFixNs = cap;
			}
			// full brightness once it is missing for 5 frame sets (~170 ms), not at a single miss
			pulse[h] = now ? q1opt::NextPulse(pulse[h], true, f.peak) : ++missed[h] >= 5 ? 399 : pulse[h];
			if (now)
				missed[h] = 0;
			else if (tracker.LastTryTracked(h)) { // a tracked controller lost: why
				const q1opt::Result &r = tracker.LastTry(h);
				stFail++, stFailIn += r.inliers, stFailExp += r.expected, stFailRms += r.rmsPx;
			}
			int adj = 0, dither = 0;
			const bool known = LedsSentFor(h, cap, adj, dither);
			phase[h].Frame(cap, known, adj, dither, now, now ? f.brightness : 0);
			if (now) {
				stFound[h]++;
				stSearched[h] += f.searched;
				std::lock_guard<std::mutex> l(g_fixLock);
				g_fix[h] = f;
			}
		}
		stFrames++, stBlobs += nb, stMs += (NowNs() - t0) * 1e-6;
		if (Now() - stAt > 30) {
			WLog("quest1: WMR optical: %d frame sets, %.1f blobs each (%d kept out: Touch), found left %d (%d by a search), "
			     "right %d (%d), %.1f ms each, pulse %d %d, phase %+d %+d us%s%s, %d fixes refused by the IMU; %d tracked "
			     "frame sets missed (%.1f LEDs of %.1f, %.2f px)\n",
			     stFrames, stFrames ? (double)stBlobs / stFrames : 0.0, stAvoided, stFound[0], stSearched[0], stFound[1],
			     stSearched[1], stFrames ? stMs / stFrames : 0.0, pulse[0], pulse[1], phase[0].Centre(), phase[1].Centre(),
			     phase[0].Searching() ? " (left searching)" : "", phase[1].Searching() ? " (right searching)" : "",
			     stRefused, stFail, stFail ? (double)stFailIn / stFail : 0.0, stFail ? (double)stFailExp / stFail : 0.0,
			     stFail ? stFailRms / stFail : 0.0);
			stFrames = stBlobs = stFound[0] = stFound[1] = stSearched[0] = stSearched[1] = stFail = stFailIn = stFailExp = 0;
			stRefused = stAvoided = 0;
			stMs = stFailRms = 0, stAt = Now();
		}
	}
	for (int h = 0; h < 2; h++)
		if (pulsing[h])
			SetLeds(h, 0);
}

//! A consistent copy of one slot (seqlock); false while the writer is in it.
bool ReadSlot(const q1wmr_shm *shm, int hand, q1wmr_controller &out)
{
	const q1wmr_controller *s = &shm->hand[hand];
	for (int tries = 0; tries < 4; tries++) {
		const uint32_t a = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		if (a & 1)
			continue;
		memcpy(&out, (const void *)s, sizeof(out));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&s->seq, __ATOMIC_ACQUIRE) == a)
			return true;
	}
	return false;
}

void Update(WmrController *d, const q1wmr_controller &s, double now)
{
	const bool g2 = d->kind == Q1WMR_KIND_G2;
	const uint32_t b = s.buttons;
	d->Set(C_SYSTEM, (b & Q1WMR_BTN_HOME) ? 1 : 0);
	d->Set(C_MENU, (b & Q1WMR_BTN_MENU) ? 1 : 0);
	d->Set(C_TRIGGER_VALUE, s.trigger);
	d->Set(C_TRIGGER_CLICK, s.trigger > 0.9f ? 1 : 0);
	d->Set(C_GRIP_CLICK, (b & Q1WMR_BTN_SQUEEZE) || s.squeeze > 0.9f ? 1 : 0);
	if (g2)
		d->Set(C_GRIP_VALUE, s.squeeze);
	d->Set(C_STICK_X, s.stick[0]);
	d->Set(C_STICK_Y, s.stick[1]);
	d->Set(C_STICK_CLICK, (b & Q1WMR_BTN_STICK) ? 1 : 0);
	if (g2) {
		d->Set(C_PRIMARY, (b & Q1WMR_BTN_PRIMARY) ? 1 : 0);
		d->Set(C_SECONDARY, (b & Q1WMR_BTN_SECONDARY) ? 1 : 0);
	} else {
		const bool touch = b & Q1WMR_BTN_PAD_TOUCH;
		d->Set(C_PAD_X, touch ? s.pad[0] : 0);
		d->Set(C_PAD_Y, touch ? s.pad[1] : 0);
		d->Set(C_PAD_TOUCH, touch ? 1 : 0);
		d->Set(C_PAD_CLICK, (b & Q1WMR_BTN_PAD_CLICK) ? 1 : 0);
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

	DriverPose_t p{};
	p.qWorldFromDriverRotation.w = p.qDriverFromHeadRotation.w = 1;
	p.deviceIsConnected = true;
	// the head, for the heading
	TrackedDevicePose_t head{};
	VRServerDriverHost()->GetRawTrackedDevicePoses(0, &head, 1);
	if (!head.bPoseIsValid) {
		p.result = TrackingResult_Running_OutOfRange;
		d->Publish(p);
		return;
	}
	const HmdMatrix34_t &m = head.mDeviceToAbsoluteTracking;
	const double headYaw = atan2(-(-m.m[0][2]), -(-m.m[2][2])); // the head's -z column, flattened
	const Q imu{s.q[0], s.q[1], s.q[2], s.q[3]};
	const Pose &aimOff = kAim[d->kind][d->hand];
	const Q aim0 = Mul(imu, aimOff.r);
	// heading: on connection, and when the Windows button is held 1.2 s
	if (b & Q1WMR_BTN_HOME) {
		if (d->homeSince < 0)
			d->homeSince = now;
		if (!d->homeAligned && now - d->homeSince > 1.2) {
			d->aligned = false;
			d->homeAligned = true;
		}
	} else {
		d->homeSince = -1;
		d->homeAligned = false;
	}
	if (!d->aligned) {
		d->yaw = headYaw - Heading(aim0);
		d->aligned = true;
	}
	// the optical fix: the heading the LEDs give
	q1opt::HandFix fix;
	{
		std::lock_guard<std::mutex> l(g_fixLock);
		fix = g_fix[d->hand];
	}
	const int64_t nowNs = (int64_t)(now * 1e9);
	if (fix.valid && nowNs - fix.captureNs < 500000000) {
		const double dy = remainder(fix.heading - d->yaw, 2 * M_PI);
		// at once the first time, then smoothly (the IMU's heading drifts slowly, and a lost controller keeps its own)
		d->yaw += d->everOptical ? dy * 0.1 : dy;
	}
	// the position: the filter's (wmr_fusion.h: the last fixes carried by the IMU), for kDeadReckonNs after a fix
	q1opt::V3 fp, fv;
	bool optical = false, resting = false;
	{
		std::lock_guard<std::mutex> l(g_hand[d->hand].m);
		const int64_t last = g_hand[d->hand].filt.LastFix();
		optical = last && nowNs - last < kDeadReckonNs && g_hand[d->hand].filt.At(nowNs, fp, fv);
		resting = g_hand[d->hand].still.Resting();
	}
	if (optical != d->optical)
		WLog("quest1: WMR %s controller: %s\n", d->hand ? "right" : "left",
		     optical ? "found by the cameras" : d->everOptical ? "not seen by the cameras: held" : "not seen yet");
	if (resting != d->resting)
		WLog("quest1: WMR %s controller: %s\n", d->hand ? "right" : "left", resting ? "at rest" : "moving");
	d->resting = resting;
	const Q yq = YawQ(d->yaw);
	Pose aim{Mul(yq, aim0), {}};
	V vel{}, target;
	if (optical) {
		const Pose body{Mul(yq, imu), {fp.x, fp.y, fp.z}};
		target = Compose(body, aimOff).t;
		d->lastOptAim = target;
		vel = {fv.x, fv.y, fv.z};
	} else if (d->everOptical) {
		// lost or at rest: held where it was seen last, its orientation the IMU's (as Windows does). An arm model moved
		// it meanwhile, which the user did not want (2026-12-18)
		if (d->optical)
			d->heldAim = d->lastOptAim;
		target = d->heldAim;
	} else {
		// not seen yet: no position to give (not an arm model's guess)
		p.qRotation = {aim.r.w, aim.r.x, aim.r.y, aim.r.z};
		p.poseIsValid = false;
		p.result = TrackingResult_Running_OutOfRange;
		d->optical = false;
		d->lastUpdate = 0;
		d->Publish(p);
		return;
	}
	// found again (or first found): from where it was shown, the difference fading in ~0.1 s
	if (optical && !d->optical && d->lastUpdate > 0)
		d->corr = {d->lastShown.x - target.x, d->lastShown.y - target.y, d->lastShown.z - target.z};
	const double fade = d->lastUpdate > 0 ? exp(-std::max(0.0, now - d->lastUpdate) / 0.1) : 0;
	d->corr = {d->corr.x * fade, d->corr.y * fade, d->corr.z * fade};
	aim.t = {target.x + d->corr.x, target.y + d->corr.y, target.z + d->corr.z};
	d->lastShown = aim.t, d->lastUpdate = now;
	d->optical = optical;
	if (optical)
		d->everOptical = true;
	const Pose grip = Compose(aim, kAimGrip[d->kind][d->hand]);
	p.qRotation = {grip.r.w, grip.r.x, grip.r.y, grip.r.z};
	p.vecPosition[0] = grip.t.x;
	p.vecPosition[1] = grip.t.y;
	p.vecPosition[2] = grip.t.z;
	const V w = Rot(yq, {s.ang_vel[0], s.ang_vel[1], s.ang_vel[2]});
	p.vecAngularVelocity[0] = w.x;
	p.vecAngularVelocity[1] = w.y;
	p.vecAngularVelocity[2] = w.z;
	p.vecVelocity[0] = vel.x;
	p.vecVelocity[1] = vel.y;
	p.vecVelocity[2] = vel.z;
	p.poseIsValid = true;
	p.result = TrackingResult_Running_OK;
	p.willDriftInYaw = !(fix.valid && nowNs - fix.captureNs < 500000000);
	d->Publish(p);
}

void Loop()
{
	pthread_setname_np(pthread_self(), "quest1 wmr");
	q1wmr::ShmMap map; // q1wmr_shm_map.h: remapped when q1wmrd restarts (it recreates its file)
	double nextOpen = 0;
	bool any = false;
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
		for (int h = 0; h < 2; h++) {
			q1wmr_controller s;
			if (!ReadSlot(shm, h, s))
				continue;
			const bool live = s.connected && s.kind >= Q1WMR_KIND_REFERENCE && s.kind <= Q1WMR_KIND_G2 &&
			                  (int64_t)(now * 1e9) - s.time_ns < 1000000000;
			WmrController *d = g_dev[h];
			if (live && !d) {
				d = new WmrController(h, s.kind);
				if (!VRServerDriverHost()->TrackedDeviceAdded(d->Serial(), TrackedDeviceClass_Controller, d)) {
					WLog("quest1: TrackedDeviceAdded refused the WMR %s controller\n", h ? "right" : "left");
					delete d;
					continue;
				}
				g_dev[h] = d; // kept for the driver's life: vrserver holds the pointer
			}
			if (!d)
				continue;
			if (live)
				g_connected |= 1 << h;
			else
				g_connected &= ~(1 << h);
			if (live) {
				any = true;
				g_hand[h].Push(s, d->yaw);
				Update(d, s, now);
			} else if (d->aligned) {
				g_hand[h].Disconnect();
				d->aligned = false;
				d->optical = d->everOptical = false;
				d->lastUpdate = 0;
				d->corr = V{};
				DriverPose_t p{};
				p.qWorldFromDriverRotation.w = p.qDriverFromHeadRotation.w = p.qRotation.w = 1;
				p.deviceIsConnected = false;
				p.result = TrackingResult_Uninitialized;
				d->Publish(p);
				WLog("quest1: WMR %s controller disconnected\n", h ? "right" : "left");
			}
		}
	}
	{
		std::lock_guard<std::mutex> l(g_shmLock);
		g_shm = nullptr;
	}
	map.Close();
}

} // namespace

bool Quest1WmrConnected() { return g_connected.load() != 0; }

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

void Quest1WmrTouchSeen(int hand, const double pos[3])
{
	if (hand < 0 || hand > 1)
		return;
	std::lock_guard<std::mutex> l(g_touch.m);
	memcpy(g_touch.p[hand], pos, sizeof(g_touch.p[hand]));
	g_touch.at[hand] = NowNs();
}

void Quest1WmrSetHeadPoseAt(std::function<bool(int64_t monoNs, HmdMatrix34_t &raw)> headAt)
{
	std::lock_guard<std::mutex> l(g_headAtLock);
	g_headAt = std::move(headAt);
}
