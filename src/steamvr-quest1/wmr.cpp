// Windows Mixed Reality motion controllers for driver_quest1 (docs/wmr-controllers.md).
//
// q1wmrd (src/q1wmr) reads the controllers over Bluetooth and writes, per hand, buttons, axes and an IMU orientation
// whose yaw is arbitrary. This file gives them to SteamVR:
// - the reference design and the Samsung Odyssey as "holographic_controller" (SteamVR's type for WMR controllers, which
//   games have bindings for), the HP G2 as "hpmotioncontroller"; render models made by mkwmrmodel.py
//   ({quest1}quest1_wmr_<kind>_<hand>), the grip pose being their origin;
// - the pose: Meta's tracking service tracks the controller itself (src/q1track/q1wmrhal.c gives it the controller's LEDs
//   and IMU in a Touch controller's place), so it comes through the Touch controllers' path (controllers_update.cpp)
//   and behaves as a Touch controller's does, out of the cameras' sight included (user, 2026-12-19). Only the grip's
//   place on the controller is different (wmr_pose.h).
// LEDs: their brightness follows what the cameras see of them, as on Windows (wmr_leds.h): ~5 times a second the newest
// CONTROLLER frame set (camtap's ring), each controller's blobs found around where Meta's tracking puts it.
// Haptics: SteamVR's vibration events go to q1wmrd through the shared memory (amplitude, duration, a counter).
// Battery: the controller's Battery Strength (0..255) sags while it works (189 at rest, 156 after 20 s of use): it is
// smoothed over ~1 minute and given to SteamVR every 10 s.

#include "wmr.h"

#include "../q1wmr/q1wmr_shm.h"
#include "../q1wmr/q1wmr_shm_map.h"
#include "camera.h"
#include "quest1_camera_ring.h"
#include "wmr_acquire.h"
#include "wmr_leds.h"
#include "wmr_pose.h"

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
		p->SetBoolProperty(c, Prop_WillDriftInYaw_Bool, false);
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

//! Sets the LEDs' pulse q1wmrd asks each controller for (0: none)
void SetLeds(int hand, uint32_t pulse)
{
	std::lock_guard<std::mutex> l(g_shmLock);
	if (g_shm)
		__atomic_store_n(&g_shm->hand[hand].led_pulse, pulse, __ATOMIC_RELEASE);
}

//! Meta's tracking is not to look for this controller meanwhile: its LEDs dimmed, its IMU still given (wmr_acquire.h)
void SetHidden(int hand, bool hidden)
{
	std::lock_guard<std::mutex> l(g_shmLock);
	if (g_shm)
		__atomic_store_n(&g_shm->hand[hand].hidden, hidden ? 1u : 0u, __ATOMIC_RELEASE);
}

//! camtap's ring of CONTROLLER frame sets (quest1_camera_ring.h), mapped read-only; mapped again when camtap's
//! process (Meta's tracking service) made a new one
class CtlFrames
{
public:
	~CtlFrames() { Close(); }
	//! Asks camtap for the images (the .want file, every second); the newest frame set if it is new, else null
	const q1cam_ring_slot *Newest(const uint8_t *&pixels, double now)
	{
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
		if (!base && (now < openAt || !Open(now)))
			return nullptr;
		const uint32_t wc = __atomic_load_n(&hdr()->write_count, __ATOMIC_ACQUIRE);
		if (wc == last)
			return nullptr;
		last = wc;
		newAt = now;
		const uint32_t k = (wc - 1) % hdr()->slot_count;
		pixels = base + hdr()->header_size + (size_t)k * hdr()->slot_bytes;
		return &hdr()->slot[k];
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

//! Where each controller is from the head (OpenXR head frame, m), from the Touch controllers' update (Quest1WmrPlace)
struct HeadPlace
{
	bool known = false;
	double p[3] = {};
};
std::mutex g_placeLock;
HeadPlace g_place[2];
//! the centre of each controller's LED ring in the frame Meta's tracker follows (q1wmr_shm.h, ring_pos); g_placeLock
q1wmrpose::V g_ring[2];

//! The LEDs' brightness of both controllers (wmr_leds.h), measured on the newest CONTROLLER frame set
class LedLoop
{
public:
	//! the brightness to ask for; measures again every 0.2 s
	int Value(int hand) const { return bright[hand].Value(); }
	void Reset(int hand) { bright[hand].Reset(); }
	//! the controller Meta's tracking must not look for meanwhile (wmr_acquire.h), -1 for none
	int Hidden() const { return acquire.Hidden(); }
	void Step(double now, int live, int awake)
	{
		if (now < nextAt)
			return;
		nextAt = now + 0.2;
		HeadPlace place[2];
		{
			std::lock_guard<std::mutex> l(g_placeLock);
			place[0] = g_place[0], place[1] = g_place[1];
		}
		{
			const bool aw[2] = {(awake & 1) != 0, (awake & 2) != 0}, kn[2] = {place[0].known, place[1].known};
			double dist = -1;
			if (kn[0] && kn[1]) {
				const double dx = place[0].p[0] - place[1].p[0], dy = place[0].p[1] - place[1].p[1],
					     dz = place[0].p[2] - place[1].p[2];
				dist = std::sqrt(dx * dx + dy * dy + dz * dz);
			}
			const int before = acquire.Hidden(), hidden = acquire.Update(now, aw, kn, dist);
			if (hidden != before)
				WLog("quest1: WMR controllers: %s\n", hidden < 0 ? "both looked for"
				                                    : hidden ? "the right one hidden, the left one looked for alone"
				                                             : "the left one hidden, the right one looked for alone");
		}
		if (!calibrated) {
			if (now < calibAt)
				return;
			calibAt = now + 10;
			for (const Quest1CamCalib &c : Quest1CameraCalibration())
				if (c.id >= 0 && c.id < Q1CAM_MAX_CAMS) {
					q1wmrleds::Cam &m = cams[c.id];
					m.f = c.f, m.cx = c.cx, m.cy = c.cy, m.w = c.w, m.h = c.h, m.ok = true;
					memcpy(m.k, c.k, sizeof(m.k));
					memcpy(m.R, c.R, sizeof(m.R));
					memcpy(m.t, c.t, sizeof(m.t));
					calibrated = true;
				}
			WLog("quest1: WMR LEDs: %s\n", calibrated ? "brightness follows the cameras"
			                                            : "no camera calibration, brightness kept at its start");
			if (!calibrated)
				return;
		}
		const uint8_t *px = nullptr;
		const q1cam_ring_slot *slot = frames.Newest(px, now);
		if (!slot)
			return;
		const uint32_t seq = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
		if ((seq & 1) || slot->frame_type != Q1CAM_FRAME_CONTROLLER)
			return;
		std::vector<int> amps[2];
		bool images = false;
		for (uint32_t c = 0; c < slot->ncams && c < Q1CAM_MAX_CAMS; c++) {
			const q1cam_ring_cam &rc = slot->cam[c];
			if (!rc.present || rc.cam_id >= Q1CAM_MAX_CAMS || !cams[rc.cam_id].ok || rc.width != 640 || rc.height != 480)
				continue;
			images = true;
			const q1wmrleds::Cam &cam = cams[rc.cam_id];
			q1wmrleds::Place pl[2];
			for (int h = 0; h < 2; h++) {
				double depth = 0;
				if ((live & (1 << h)) && place[h].known && cam.Project(place[h].p, pl[h].px, pl[h].py, depth)) {
					pl[h].in = true;
					pl[h].radius = q1wmrleds::PlaceRadius(cam.f, depth);
				}
			}
			if (!pl[0].in && !pl[1].in && place[0].known && place[1].known)
				continue;
			const int n = q1wmrleds::FindBlobs(px + rc.offset, (int)rc.width, (int)rc.height, (int)rc.stride, blobs, kBlobs);
			for (int i = 0; i < n; i++) {
				const int h = q1wmrleds::Owner(blobs[i], pl);
				if (h >= 0)
					amps[h].push_back(blobs[i].amplitude);
			}
		}
		if (__atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE) != seq || !images)
			return; // rewritten while read, or camtap gives the times alone
		const int hidden = acquire.Hidden();
		for (int h = 0; h < 2; h++) {
			if (!(live & (1 << h)) || h == hidden) // hidden: kept for when it is back
				continue;
			const size_t n = amps[h].size();
			const double median = q1wmrleds::Median(amps[h]);
			// the other one awake and lost: its LEDs (sweeping, kLostLevels) may be in this one's place, and taken for this
			// one's they drove it down until it was lost in turn, then the other way round: one tracked at a time (21:37)
			const bool otherLost = (awake & (1 << (1 - h))) && !place[1 - h].known && 1 - h != hidden;
			std::vector<int> none;
			const int before = bright[h].Value();
			const int v = !place[h].known ? bright[h].Lost() : bright[h].Step(otherLost ? none : amps[h]);
			if (v != before && (abs(v - logged[h]) * 5 > logged[h] || now - loggedAt[h] > 30)) {
				WLog("quest1: WMR %s LEDs: brightness %d, median amplitude %.0f over %zu blobs\n", h ? "right" : "left",
				     v, median, n);
				logged[h] = v, loggedAt[h] = now;
			}
		}
	}

private:
	static constexpr int kBlobs = 256;
	q1wmrleds::Blob blobs[kBlobs];
	q1wmrleds::Cam cams[Q1CAM_MAX_CAMS];
	q1wmrleds::Brightness bright[2];
	q1wmracq::Acquire acquire;
	CtlFrames frames;
	bool calibrated = false;
	double calibAt = 0, nextAt = 0, loggedAt[2] = {-100, -100};
	int logged[2] = {q1wmrleds::kStart, q1wmrleds::kStart};
};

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

//! The buttons, the axes and the battery (the pose comes from the Touch controllers' update: Quest1WmrPose)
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

}

void Loop()
{
	pthread_setname_np(pthread_self(), "quest1 wmr");
	q1wmr::ShmMap map; // q1wmr_shm_map.h: remapped when q1wmrd restarts (it recreates its file)
	double nextOpen = 0;
	bool any = false, wasLive[2] = {};
	LedLoop leds;
	int liveMask = 0, awakeMask = 0;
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
				if (!wasLive[h])
					leds.Reset(h);
				// hidden: the lowest brightness (0 would stop q1wmrd's polling, the IMU slowed down and read as rest)
				SetLeds(h, leds.Hidden() == h ? 1u : (uint32_t)leds.Value(h)); // off when SteamVR stops
				SetHidden(h, leds.Hidden() == h);
				{
					std::lock_guard<std::mutex> l(g_placeLock);
					g_ring[h] = {s.ring_pos[0], s.ring_pos[1], s.ring_pos[2]};
				}
				Update(d, s, now);
			} else if (wasLive[h]) {
				SetLeds(h, 0);
				SetHidden(h, false);
				DriverPose_t p{};
				p.qWorldFromDriverRotation.w = p.qDriverFromHeadRotation.w = p.qRotation.w = 1;
				p.deviceIsConnected = false;
				p.result = TrackingResult_Uninitialized;
				d->Publish(p);
				WLog("quest1: WMR %s controller disconnected\n", h ? "right" : "left");
			}
			wasLive[h] = live;
			liveMask = live ? liveMask | (1 << h) : liveMask & ~(1 << h);
			awakeMask = live && !s.asleep ? awakeMask | (1 << h) : awakeMask & ~(1 << h);
		}
		if (liveMask)
			leds.Step(now, liveMask, awakeMask);
	}
	for (int h = 0; h < 2; h++)
		if (wasLive[h])
			SetLeds(h, 0);
	{
		std::lock_guard<std::mutex> l(g_shmLock);
		g_shm = nullptr;
	}
	map.Close();
}

} // namespace

bool Quest1WmrConnected() { return g_connected.load() != 0; }
bool Quest1WmrConnected(int hand) { return g_connected.load() & (1 << hand); }

void Quest1WmrPose(int hand, DriverPose_t p)
{
	WmrController *d = g_dev[hand];
	if (!d || !Quest1WmrConnected(hand))
		return;
	q1wmrpose::V ring;
	{
		std::lock_guard<std::mutex> l(g_placeLock);
		ring = g_ring[hand];
	}
	const q1wmrpose::Pose g = q1wmrpose::GripInMeta(d->kind, hand, ring);
	p.qDriverFromHeadRotation = {g.r.w, g.r.x, g.r.y, g.r.z};
	p.vecDriverFromHeadTranslation[0] = g.t.x;
	p.vecDriverFromHeadTranslation[1] = g.t.y;
	p.vecDriverFromHeadTranslation[2] = g.t.z;
	d->Publish(p);
}

void Quest1WmrRing(int hand, double out[3])
{
	out[0] = out[1] = out[2] = 0;
	if (hand < 0 || hand > 1)
		return;
	std::lock_guard<std::mutex> l(g_placeLock);
	const q1wmrpose::V t = q1wmrpose::RingInMeta(hand, g_ring[hand]).t;
	out[0] = t.x, out[1] = t.y, out[2] = t.z;
}

void Quest1WmrPlace(int hand, bool known, const double inHead[3])
{
	if (hand < 0 || hand > 1)
		return;
	std::lock_guard<std::mutex> l(g_placeLock);
	g_place[hand].known = known;
	if (known)
		memcpy(g_place[hand].p, inHead, sizeof(g_place[hand].p));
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
}

void Quest1Wmr::Shutdown()
{
	g_running = false;
	if (g_thread.joinable())
		g_thread.join();
}
