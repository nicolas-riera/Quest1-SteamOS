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
// - the position: until optical tracking, the Touch controllers' arm model (elbow beside and below the head, turning
//   with its heading, forearm 30 cm along the aim).
// Poses are in SteamVR's raw space (the HMD's, read with GetRawTrackedDevicePoses), so the driver-from-world
// transforms are identity.
// Haptics: SteamVR's vibration events go to q1wmrd through the shared memory (amplitude, duration, a counter).
// Battery: the controller's Battery Strength (0..255) sags while it works (189 at rest, 156 after 20 s of use): it is
// smoothed over ~1 minute and given to SteamVR every 10 s.

#include "wmr.h"

#include "../q1wmr/q1wmr_shm.h"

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
	// the head, for the heading and the arm model
	TrackedDevicePose_t head{};
	VRServerDriverHost()->GetRawTrackedDevicePoses(0, &head, 1);
	if (!head.bPoseIsValid) {
		p.result = TrackingResult_Running_OutOfRange;
		d->Publish(p);
		return;
	}
	const HmdMatrix34_t &m = head.mDeviceToAbsoluteTracking;
	const V hp{m.m[0][3], m.m[1][3], m.m[2][3]};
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
	const Q yq = YawQ(d->yaw);
	Pose aim{Mul(yq, aim0), {}};
	// position: elbow beside and below the head (turning with its heading), forearm along the aim
	const Q headYawQ = YawQ(headYaw);
	const V elbow = Rot(headYawQ, {d->hand ? 0.17 : -0.17, -0.45, -0.05});
	const V forearm = Rot(aim.r, {0, 0, -0.30});
	aim.t = {hp.x + elbow.x + forearm.x, hp.y + elbow.y + forearm.y, hp.z + elbow.z + forearm.z};
	const Pose grip = Compose(aim, kAimGrip[d->kind][d->hand]);
	p.qRotation = {grip.r.w, grip.r.x, grip.r.y, grip.r.z};
	p.vecPosition[0] = grip.t.x;
	p.vecPosition[1] = grip.t.y;
	p.vecPosition[2] = grip.t.z;
	const V w = Rot(yq, {s.ang_vel[0], s.ang_vel[1], s.ang_vel[2]});
	p.vecAngularVelocity[0] = w.x;
	p.vecAngularVelocity[1] = w.y;
	p.vecAngularVelocity[2] = w.z;
	p.poseIsValid = true;
	p.result = TrackingResult_Running_OK;
	p.willDriftInYaw = true;
	d->Publish(p);
}

void Loop()
{
	pthread_setname_np(pthread_self(), "quest1 wmr");
	q1wmr_shm *shm = nullptr;
	double nextOpen = 0;
	bool any = false;
	while (g_running) {
		// 90 Hz while a controller is connected, 2 Hz otherwise (the file is only looked at)
		std::this_thread::sleep_for(std::chrono::milliseconds(any ? 11 : 500));
		const double now = Now();
		if (!shm) {
			if (now < nextOpen)
				continue;
			nextOpen = now + 5;
			int fd = open(Q1WMR_SHM_PATH, O_RDWR | O_CLOEXEC);
			if (fd < 0)
				continue;
			struct stat st;
			void *mm = fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(q1wmr_shm)
			               ? mmap(nullptr, sizeof(q1wmr_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
			               : MAP_FAILED;
			close(fd);
			if (mm == MAP_FAILED)
				continue;
			shm = (q1wmr_shm *)mm;
			if (shm->magic != Q1WMR_SHM_MAGIC || shm->version != Q1WMR_SHM_VERSION) {
				munmap((void *)shm, sizeof(q1wmr_shm));
				shm = nullptr;
				continue;
			}
			std::lock_guard<std::mutex> l(g_shmLock);
			g_shm = shm;
		}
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
				Update(d, s, now);
			} else if (d->aligned) {
				d->aligned = false;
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
	if (shm)
		munmap((void *)shm, sizeof(q1wmr_shm));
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
}

void Quest1Wmr::Shutdown()
{
	g_running = false;
	if (g_thread.joinable())
		g_thread.join();
}
