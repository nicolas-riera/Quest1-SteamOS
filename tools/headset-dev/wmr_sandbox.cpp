// wmr_sandbox.cpp: driver_quest1's WMR part (src/steamvr-quest1/wmr.cpp, as it is) between a simulated SteamVR, a simulated
// q1wmrd and a simulated camtap, in real time on the PC: two controllers move in front of the four cameras, their LEDs
// drawn into 640 x 480 pictures as bright as the driver asks, their IMU samples coming 9 to 18 ms late. Says how far the
// poses given to SteamVR are from the truth. Nothing of the headset is needed but the cameras' places (made up here, close
// to the Quest's). docs/wmr-controllers.md, "Our own tracker".
//
// Build (Linux): g++ -std=c++17 -O2 -I$OPENVR/headers -I$OPENXR/include -o wmr_sandbox wmr_sandbox.cpp -lpthread
// Run: wmr_sandbox [SECONDS] [SPEED] [HIDDEN SHARE OF THE RING 0..1] [LAMPS] [ROOM.pgm|-] [close|touch]; ROOM: a real
// CONTROLLER frame set (1280 x 960, the four cameras, taken at 400 us without the controllers lit) as the background, to check
// in a lit room. close: the two controllers' rings 13 to 25 cm apart (hands together); touch: the right hand holds a Touch
// controller there instead, its LEDs flashing in the same frames and its place given as Meta's tracking gives it (user,
// 2026-12-20: the tracking dropped with the controllers very close, a WMR and a Touch above all); touchonly: the same with
// the left WMR controller never in sight, so that none of the Touch controller's LEDs may be taken for it; standin: both
// are Touch controllers of our own for Meta's tracking (q1vtouch_model.h, wmr_vtouch.h), no real one listed and no calibration
// there, the sandbox playing Meta's tracker: it checks the LEDs drawn for each capture against the truth, gives the driver the truth as Meta's pose, and the left one, out of sight,
// must follow it.
// Exits 1 when a controller is not followed.
#include "../../src/steamvr-quest1/quest1_camera_ring.h"
#undef Q1CAM_CTL_RING_PATH
#define Q1CAM_CTL_RING_PATH "/dev/shm/wmr-sandbox-ctl"
#define Q1WMR_SHM_PATH "/dev/shm/wmr-sandbox-wmr"
#define Q1TOUCH_LIST_PATH "/dev/shm/wmr-sandbox-controllers"
#define Q1VTOUCH_SHM_PATH "/dev/shm/wmr-sandbox-vtouch"
#define Q1TOUCH_CAL_DIR "/dev/shm"

#include "../../src/steamvr-quest1/wmr.cpp"

#include <random>

using q1opt::M3;
using q1opt::V3;

// --- the world --------------------------------------------------------------------------------------------------------

static double g_speed = 1, g_hide = 0.3;
//! standin: how often Meta's pose comes (s): the controllers' update's, 5 ms worn, 100 ms unworn (standin10)
static double g_metaPeriod = 0.005;
static int g_mode = 0; //!< 0 apart, 1 close, 2 the right one a Touch controller close to the left one, 3 that, the left unseen,
                       //!< 4 both of them Touch controllers of our own for Meta's tracking
static bool touchMode() { return g_mode == 2 || g_mode == 3; }
//! standin: the Touch model drawn on each body (in its frame: q1touch kAsIs), Meta's frame of it off by the IMU's place
static const V3 kMetaImu(0.0056, -0.0071, 0.0198);
static std::vector<double> g_drawnPx; //!< the drawn spots from the truth's, pixels (CameraLoop only)
static std::vector<int> g_seenLeds; //!< the LEDs of a stand-in in the camera that sees most of them
static int g_expected = 0, g_missing = 0;
static int g_drawnSets = 0, g_framesWithStandIn = 0;
static M3 Turn(double x, double y, double z) { return q1opt::Exp(V3(x, y, z)); }
static V3 HeadP(double t) { return V3(0.04 * sin(t), 1.6 + 0.02 * sin(1.3 * t), 0.03 * cos(0.8 * t)); }
static M3 HeadR(double t) { return Turn(0.1 * sin(0.7 * t), 0.3 * sin(0.5 * t), 0); }
static q1opt::Pose Truth(int h, double t) // the body (IMU) in the room
{
	const double s = h ? 1 : -1, w = 2 * g_speed;
	q1opt::Pose P;
	const double out = g_mode ? 0.065 + 0.03 * (1 + sin(w * 0.9 * t + h)) : 0.02 + 0.12 * (1 + sin(w * 0.9 * t + h));
	const double up = g_mode ? -0.14 + 0.03 * sin(w * 1.3 * t + 1.7 * h) + 0.05 * sin(w * 0.5 * t) : -0.14 + 0.10 * sin(w * 1.3 * t + 1.7 * h);
	P.p = HeadP(0) + V3(s * out, up, -0.42 + (g_mode ? 0.03 : 0.08) * sin(w * 0.7 * t + (g_mode ? 0 : h)));
	P.R = Turn(0, 0.5 * sin(w * 0.8 * t + h), 0) * Turn(0.6 + 0.4 * sin(w * 1.1 * t + 2 * h), 0, 0) *
	      Turn(0, 0, 0.5 * sin(w * 0.6 * t + h));
	return P;
}
//! a ring like the reference controller's: 18 LEDs on its outer face, 14 on the inner one
static std::vector<q1opt::Led> Ring(int h)
{
	std::mt19937 g(5);
	std::uniform_real_distribution<double> u(-1, 1);
	std::vector<q1opt::Led> v;
	const V3 c(h ? 0.01 : -0.01, 0.022, -0.111);
	for (int i = 0; i < 32; i++) {
		const bool in = i >= 18;
		const double a = in ? (i - 18) * 2 * M_PI / 14 + 0.1 * u(g) : i * 2 * M_PI / 18 + 0.12 * u(g);
		const double z = (in ? 0.006 : 0.008) * u(g), r = (in ? 0.0478 - 0.44 * z : 0.055 - 0.5 * z), s = h ? 1 : -1;
		q1opt::Led l;
		l.pos = c + V3(s * r * cos(a), r * sin(a), z);
		l.normal = (in ? V3(-s * cos(a), -sin(a), -0.45) : V3(s * cos(a), sin(a), 0.45)).Unit();
		v.push_back(l);
	}
	return v;
}
static const V3 kRing[2] = {V3(-0.01, 0.022, -0.111), V3(0.01, 0.022, -0.111)};

static std::vector<Quest1CamCalib> Cameras()
{
	std::vector<Quest1CamCalib> v;
	for (int i = 0; i < 4; i++) { // 0/2 the bottom corners looking down and out, 1/3 the top ones
		const bool right = i >= 2, top = i & 1;
		// OpenCV axes (z forward, y down) in the head's (z back, y up), then turned out
		M3 flip;
		flip.m[1][1] = flip.m[2][2] = -1;
		const M3 R = Turn(0, (right ? -1 : 1) * 0.55, 0) * Turn(top ? 0.35 : -0.6, 0, 0) * flip;
		Quest1CamCalib c;
		c.id = i, c.f = 191, c.cx = 319.5, c.cy = 239.5;
		const double k[6] = {0.29, 0, -0.15, 0.09, -0.02, 0};
		memcpy(c.k, k, sizeof(k));
		for (int r = 0; r < 3; r++)
			for (int q = 0; q < 3; q++)
				c.R[r][q] = R.m[r][q];
		c.t[0] = right ? 0.07 : -0.07, c.t[1] = top ? 0.03 : -0.03, c.t[2] = -0.06;
		v.push_back(c);
	}
	return v;
}
std::vector<Quest1CamCalib> Quest1CameraCalibration() { return Cameras(); }
void Quest1SharePose(int, bool, const DriverPose_t &, bool) {} // (no layer here)
void Quest1FrameApply(DriverPose_t &p) // the raw space is the local one turned and moved
{
	p.qWorldFromDriverRotation = {cos(0.4), 0, sin(0.4), 0};
	p.vecWorldFromDriverTranslation[0] = 0.3, p.vecWorldFromDriverTranslation[1] = -0.1, p.vecWorldFromDriverTranslation[2] = 1.0;
}

// --- SteamVR ----------------------------------------------------------------------------------------------------------

struct Got
{
	double t;
	DriverPose_t p;
};
static std::mutex g_gotLock;
static std::vector<Got> g_got[2];

static std::atomic<int> g_followed{0}; //!< "left controller: followed" lines (touchonly: it must never be)
class Print : public IVRDriverLog
{
	void Log(const char *m) override
	{
		if (strstr(m, "WMR left controller: followed"))
			g_followed++;
		fputs(m, stdout);
	}
} g_log;
class Properties : public IVRProperties
{
	ETrackedPropertyError ReadPropertyBatch(PropertyContainerHandle_t, PropertyRead_t *, uint32_t) override { return TrackedProp_Success; }
	ETrackedPropertyError WritePropertyBatch(PropertyContainerHandle_t, PropertyWrite_t *, uint32_t) override { return TrackedProp_Success; }
	const char *GetPropErrorNameFromEnum(ETrackedPropertyError) override { return ""; }
	PropertyContainerHandle_t TrackedDeviceToPropertyContainer(TrackedDeviceIndex_t i) override { return i + 1; }
} g_props;
class Inputs : public IVRDriverInput
{
	VRInputComponentHandle_t n = 0;
	EVRInputError CreateBooleanComponent(PropertyContainerHandle_t, const char *, VRInputComponentHandle_t *h) override { *h = ++n; return VRInputError_None; }
	EVRInputError UpdateBooleanComponent(VRInputComponentHandle_t, bool, double) override { return VRInputError_None; }
	EVRInputError CreateScalarComponent(PropertyContainerHandle_t, const char *, VRInputComponentHandle_t *h, EVRScalarType, EVRScalarUnits) override { *h = ++n; return VRInputError_None; }
	EVRInputError UpdateScalarComponent(VRInputComponentHandle_t, float, double) override { return VRInputError_None; }
	EVRInputError CreateHapticComponent(PropertyContainerHandle_t, const char *, VRInputComponentHandle_t *h) override { *h = ++n; return VRInputError_None; }
	EVRInputError CreateSkeletonComponent(PropertyContainerHandle_t, const char *, const char *, const char *, EVRSkeletalTrackingLevel, const VRBoneTransform_t *, uint32_t, VRInputComponentHandle_t *) override { return VRInputError_None; }
	EVRInputError UpdateSkeletonComponent(VRInputComponentHandle_t, EVRSkeletalMotionRange, const VRBoneTransform_t *, uint32_t) override { return VRInputError_None; }
	EVRInputError CreatePoseComponent(PropertyContainerHandle_t, const char *, VRInputComponentHandle_t *) override { return VRInputError_None; }
	EVRInputError UpdatePoseComponent(VRInputComponentHandle_t, const HmdMatrix34_t *, double) override { return VRInputError_None; }
	EVRInputError CreateEyeTrackingComponent(PropertyContainerHandle_t, const char *, VRInputComponentHandle_t *) override { return VRInputError_None; }
	EVRInputError UpdateEyeTrackingComponent(VRInputComponentHandle_t, const VREyeTrackingData_t *, double) override { return VRInputError_None; }
} g_input;
class Host : public IVRServerDriverHost
{
	ITrackedDeviceServerDriver *dev[2] = {};
	uint32_t n = 0;
	bool TrackedDeviceAdded(const char *serial, ETrackedDeviceClass, ITrackedDeviceServerDriver *d) override
	{
		hand[n] = strstr(serial, "Right") ? 1 : 0;
		d->Activate(n++);
		return true;
	}
	void TrackedDevicePoseUpdated(uint32_t i, const DriverPose_t &p, uint32_t) override
	{
		std::lock_guard<std::mutex> l(g_gotLock);
		g_got[hand[i]].push_back({Now(), p});
	}
	void VsyncEvent(double) override {}
	void VendorSpecificEvent(uint32_t, EVREventType, const VREvent_Data_t &, double) override {}
	bool IsExiting() override { return false; }
	bool PollNextEvent(VREvent_t *, uint32_t) override { return false; }
	void GetRawTrackedDevicePoses(float, TrackedDevicePose_t *, uint32_t) override {}
	void RequestRestart(const char *, const char *, const char *, const char *) override {}
	uint32_t GetFrameTimings(Compositor_FrameTiming *, uint32_t) override { return 0; }
	void SetDisplayEyeToHead(uint32_t, const HmdMatrix34_t &, const HmdMatrix34_t &) override {}
	void SetDisplayProjectionRaw(uint32_t, const HmdRect2_t &, const HmdRect2_t &) override {}
	void SetRecommendedRenderTargetSize(uint32_t, uint32_t, uint32_t) override {}
	int hand[2] = {};
} g_host;
class Context : public IVRDriverContext
{
	void *GetGenericInterface(const char *name, EVRInitError *e) override
	{
		if (e)
			*e = VRInitError_None;
		const std::string s = name;
		return s == IVRServerDriverHost_Version ? (void *)static_cast<IVRServerDriverHost *>(&g_host)
		       : s == IVRProperties_Version     ? (void *)static_cast<IVRProperties *>(&g_props)
		       : s == IVRDriverLog_Version      ? (void *)static_cast<IVRDriverLog *>(&g_log)
		       : s == IVRDriverInput_Version    ? (void *)static_cast<IVRDriverInput *>(&g_input)
		                                        : nullptr;
	}
	DriverHandle_t GetDriverHandle() override { return 1; }
} g_context;

// --- q1wmrd and camtap --------------------------------------------------------------------------------------------------

template <class T> static T *Share(const char *path, size_t len)
{
	unlink(path);
	int fd = open(path, O_RDWR | O_CREAT, 0666);
	if (fd < 0 || ftruncate(fd, (off_t)len))
		exit(2);
	void *m = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	return (T *)m;
}
//! the driver's stand-in file (q1vtouch_shm.h), mapped read-only once it is there
static const q1vtouch_shm *StandInFile()
{
	static const q1vtouch_shm *m = nullptr;
	if (m)
		return m;
	const int fd = open(Q1VTOUCH_SHM_PATH, O_RDONLY);
	struct stat st;
	if (fd < 0)
		return nullptr;
	if (fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(q1vtouch_shm)) {
		void *p = mmap(nullptr, sizeof(q1vtouch_shm), PROT_READ, MAP_SHARED, fd, 0);
		if (p != MAP_FAILED)
			m = (const q1vtouch_shm *)p;
	}
	close(fd);
	return m;
}
static std::atomic<bool> g_stop{false};
static std::atomic<int> g_away{0}; //!< bit per hand: out of the cameras' sight (its LEDs not drawn)

// The simulated controllers and cameras stand for hardware and q1wmrd (SCHED_FIFO 20): real-time here too, so that a load
// test on the headset (busy loops on CPUs 4-7) loads the driver's threads, not the simulation.
static void SimRealtime()
{
	sched_param sp{};
	sp.sched_priority = 20;
	pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
}

static void ImuLoop(q1wmr_shm *shm, double t0)
{
	SimRealtime();
	std::mt19937 g(1);
	std::normal_distribution<double> N;
	std::uniform_real_distribution<double> U;
	double yaw[2] = {2.1, -1.3}, next[2] = {t0, t0};
	const M3 tilt[2] = {Turn(0.02, 0, -0.015), Turn(-0.01, 0, 0.02)}; // the IMU's up against the tracking's
	struct Late
	{
		double due;
		q1wmr_imu_sample s;
	};
	std::vector<Late> q[2];
	while (!g_stop) {
		const double now = Now();
		for (int h = 0; h < 2; h++) {
			for (; next[h] < now; next[h] += 0.005) {
				const double t = next[h] - t0, e = 1e-3;
				const q1opt::Pose A = Truth(h, t - e), B = Truth(h, t), C = Truth(h, t + e);
				const V3 w = q1opt::Log(A.R.T() * C.R) * (1 / (2 * e));
				yaw[h] += 0.003 * w.Norm() * 0.005;
				const M3 toImu = (q1opt::RotY(yaw[h]) * tilt[h]).T();
				const V3 r = q1opt::Log(toImu * B.R), a = toImu * ((C.p - B.p * 2 + A.p) * (1 / (e * e)));
				const double th = r.Norm();
				const V3 k = r.Unit();
				q1wmr_imu_sample s{};
				s.time_ns = (int64_t)(next[h] * 1e9);
				s.q[0] = (float)cos(th / 2), s.q[1] = (float)(k.x * sin(th / 2)), s.q[2] = (float)(k.y * sin(th / 2)), s.q[3] = (float)(k.z * sin(th / 2));
				s.lin_acc[0] = (float)(a.x + 0.1 * N(g)), s.lin_acc[1] = (float)(a.y + 0.1 * N(g)), s.lin_acc[2] = (float)(a.z + 0.1 * N(g));
				s.gyro[0] = (float)(w.x + 0.01 * N(g)), s.gyro[1] = (float)(w.y + 0.01 * N(g)), s.gyro[2] = (float)(w.z + 0.01 * N(g));
				q[h].push_back({std::max(q[h].empty() ? 0 : q[h].back().due, next[h] + 0.009 + 0.009 * U(g) * U(g)), s});
			}
			static double metaNext[2];
			if (g_mode == 4 && now >= metaNext[h]) { // Meta's tracker's pose of it now, as the controllers' update gives it: the truth, in its frame
				// the controllers' loop sleeps its period, then works: measured unworn, 97 poses in 10 s
				metaNext[h] = now + g_metaPeriod * (g_metaPeriod > 0.05 ? 1.0 + 0.06 * U(g) : 1.0);
				const q1opt::Pose B = Truth(h, now - t0);
				const V3 at = B.p + B.R * kMetaImu, v = q1opt::Log(B.R);
				const double a = v.Norm(), k = a > 1e-9 ? sin(a / 2) / a : 0.5, qq[4] = {cos(a / 2), v.x * k, v.y * k, v.z * k};
				const double pos[3] = {at.x, at.y, at.z};
				Quest1WmrStandInSeen(h, pos, qq, true, !(g_away & (1 << h)));
			}
			q1wmr_controller *c = &shm->hand[h];
			__atomic_store_n(&c->seq, c->seq + 1, __ATOMIC_SEQ_CST);
			while (!q[h].empty() && q[h].front().due <= now) {
				const q1wmr_imu_sample &s = q[h].front().s;
				c->imu[c->imu_count % Q1WMR_IMU_RING] = s;
				__atomic_store_n(&c->imu_count, c->imu_count + 1, __ATOMIC_RELEASE);
				c->time_ns = s.time_ns;
				q[h].erase(q[h].begin());
			}
			__atomic_store_n(&c->seq, c->seq + 1, __ATOMIC_SEQ_CST);
		}
		usleep(1000);
	}
}

static const char *g_room = nullptr;
static double g_level[2] = {}; //!< the brightness last drawn
//! The flash's phase that puts it on the exposure, us: q1wmrd's reading of each controller's clock is that far off
//! (wmr_leds.h, Phase). The right one starts 1 ms off, both jump by 3.3 ms later, as they did worn (2026-12-20).
static std::atomic<int> g_truth[2] = {{-16645}, {-15645}};
//! How much of a 3 ms flash a 0.4 ms exposure gets, its phase e us from the middle: a hundredth beside it (worn, not
//! found at all at brightness 150 to 399, 2026-12-20)
static double Covered(int e)
{
	double best = 0;
	for (const int k : {-11096, 0, 11096}) { // the train's three flashes
		const int a = std::abs(e + k);
		best = std::max(best, a <= 1300 ? 1 : a >= 1700 ? 0.01 : 1 - (a - 1300) / 400.0 * 0.99);
	}
	return best;
}
static double g_cover[2] = {1, 1};

static void CameraLoop(q1wmr_shm *shm, double t0, int lamps)
{
	SimRealtime();
	const size_t slotBytes = 4 * 640 * 480;
	q1cam_ring_header *r = Share<q1cam_ring_header>(Q1CAM_CTL_RING_PATH, q1cam_ring_file_size((uint32_t)slotBytes));
	r->version = Q1CAM_RING_VERSION, r->header_size = sizeof(*r), r->slot_count = Q1CAM_RING_SLOTS, r->slot_bytes = (uint32_t)slotBytes;
	__atomic_store_n(&r->magic, Q1CAM_RING_MAGIC, __ATOMIC_RELEASE);
	const std::vector<Quest1CamCalib> cal = Cameras();
	q1opt::Camera cams[4];
	bool ok[4];
	LoadCameras(cams, ok);
	std::vector<q1opt::Led> leds[2] = {Ring(0), Ring(1)};
	for (int h = 0; h < 2; h++)
		q1opt::SetRing(leds[h], kRing[h]);
	// a Touch controller's ring, in the frame of the pose Meta's tracking gives; its calibration as the sensors HAL keeps
	// it (wmr_touchleds.h), the IMU off the pose's origin so that the frames the driver tries differ
	std::vector<q1opt::Led> touch;
	FILE *calf = touchMode() ? fopen("/dev/shm/00000000000000a1", "w") : nullptr;
	if (calf)
		fprintf(calf, "\x01\x02{\"TrackedObject\":{\"ImuPosition\":[0.0056,-0.0071,0.0198],\"ModelPoints\":{");
	for (int i = 0; i < 22; i++) {
		const double a = i * 2 * M_PI / 22;
		q1opt::Led l;
		l.pos = V3(0.06 * cos(a), 0.03 + 0.06 * sin(a), -0.03 + 0.01 * (i % 2));
		l.normal = V3(cos(a), sin(a), 0.3).Unit();
		touch.push_back(l);
		if (calf)
			fprintf(calf, "%s\"Point%d\":[%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,70.0,50.0,0.0]", i ? "," : "", i, l.pos.x, l.pos.y, l.pos.z,
			        l.normal.x, l.normal.y, l.normal.z);
	}
	if (calf) {
		fprintf(calf, "}}}");
		fclose(calf);
	}
	if (FILE *f = touchMode() ? fopen(Q1TOUCH_LIST_PATH, "w") : nullptr) {
		fprintf(f, "00000000000000a1 2 1\n");
		fclose(f);
	}
	// standin: each hand's model as Meta's tracker reads it, from the calibration q1wmrhal gives
	std::vector<q1opt::Led> told[2];
	for (int h = 0; h < 2; h++) {
		std::string cal(8192, 0);
		cal.resize(q1vtouch_calibration(h, &cal[0], cal.size()));
		q1touch::Model m;
		if (!q1touch::Parse(cal, m))
			exit(2);
		told[h] = q1touch::Leds(m, q1touch::kAsIs);
	}
	std::mt19937 g(2);
	std::normal_distribution<double> N;
	std::uniform_real_distribution<double> U;
	std::vector<V3> lamp;
	for (int i = 0; i < lamps; i++)
		lamp.push_back(V3(2 * N(g), 1.6 + 0.5 * N(g), -2.5));
	std::vector<uint8_t> noise(slotBytes + 4096);
	for (uint8_t &p : noise)
		p = (uint8_t)std::max(0.0, 4 + 1.5 * N(g));
	std::vector<uint8_t> room;
	if (g_room) {
		std::vector<uint8_t> all(1280 * 960);
		FILE *f = fopen(g_room, "rb");
		if (!f || fseek(f, -(long)all.size(), SEEK_END) || fread(all.data(), 1, all.size(), f) != all.size())
			exit(2);
		fclose(f);
		room.resize(slotBytes);
		for (int c = 0; c < 4; c++)
			for (int y = 0; y < 480; y++)
				memcpy(&room[((size_t)c * 480 + y) * 640], &all[((size_t)(c / 2) * 480 + y) * 1280 + (c % 2) * 640], 640);
	}
	uint32_t asked[2][3] = {};
	int phase[2][3] = {};
	double covered[2] = {};
	int n = 0;
	for (double t = t0 + 0.2; !g_stop; t += 1 / 30.0, n++) {
		const double wait = t + 0.008 - Now(); // the set is there ~8 ms after its capture
		if (wait > 0)
			usleep((useconds_t)(wait * 1e6));
		const uint32_t k = r->write_count % r->slot_count;
		q1cam_ring_slot *s = &r->slot[k];
		uint8_t *px = (uint8_t *)r + r->header_size + (size_t)k * slotBytes;
		__atomic_store_n(&s->seq, s->seq | 1, __ATOMIC_SEQ_CST);
		memcpy(px, g_room ? room.data() : noise.data() + (n * 977) % 4096, slotBytes);
		const M3 hr = HeadR(t - t0);
		const V3 hp = HeadP(t - t0);
		const q1opt::Pose P[2] = {Truth(0, t - t0), Truth(1, t - t0)};
		for (int h = 0; h < 2; h++) {
			g_level[h] = asked[h][2]; // asked for two frame sets ago
			const int used = phase[h][2] ? phase[h][2] : -16645; // 0: q1wmrd's own
			g_cover[h] = Covered(used - g_truth[h]);
			const uint32_t c = shm->hand[h].led_sent_count;
			shm->hand[h].led_sent[c % Q1WMR_LED_RING] = {(int64_t)(t * 1e9), used, asked[h][2]};
			__atomic_store_n(&shm->hand[h].led_sent_count, c + 1, __ATOMIC_RELEASE);
			asked[h][2] = asked[h][1], asked[h][1] = asked[h][0];
			asked[h][0] = __atomic_load_n(&shm->hand[h].led_pulse, __ATOMIC_ACQUIRE);
			phase[h][2] = phase[h][1], phase[h][1] = phase[h][0];
			phase[h][0] = __atomic_load_n(&shm->led_phase_us[h], __ATOMIC_ACQUIRE);
			if (n % 20 == 0)
				covered[h] = U(g) * 2 * M_PI; // the hand elsewhere
		}
		for (int i = 0; i < 4; i++) {
			const q1opt::Camera &cm = cams[i];
			uint8_t *im = px + (size_t)i * 640 * 480;
			const V3 eye = hp + hr * cm.t;
			const M3 w = hr * cm.R;
			auto spot = [&](double x, double y, double peak, double size) {
				for (int v = std::max(0, (int)y - 6); v <= std::min(479, (int)y + 7); v++)
					for (int u = std::max(0, (int)x - 6); u <= std::min(639, (int)x + 7); u++) {
						const double d2 = (u - x) * (u - x) + (v - y) * (v - y);
						im[v * 640 + u] = (uint8_t)std::min(255.0, im[v * 640 + u] + peak * exp(-d2 / (2 * size * size)));
					}
			};
			double x, y;
			if (touchMode()) // the Touch controller: 22 LEDs round its ring, as bright as Meta keeps them
				for (const q1opt::Led &l : touch) {
					V3 at, dir;
					const double c = q1opt::Seen(P[1], l, eye, at, dir);
					if (c < 0.2 || !cm.Project(w.T() * dir, x, y))
						continue;
					const double d = (at - eye).Norm();
					spot(x, y, 160 * (0.4 + 0.6 * c) / (d * d), std::max(0.9, 0.35 / d * 0.8));
				}
			for (int h = 0; h < (touchMode() ? 1 : 2); h++)
				for (const q1opt::Led &l : leds[h]) {
					V3 at, dir;
					const double c = q1opt::Seen(P[h], l, eye, at, dir);
					const V3 q = l.pos - kRing[h];
					if ((g_away & (1 << h)) || c < 0.2 || fabs(remainder(atan2(q.y, q.x) - covered[h], 2 * M_PI)) < g_hide * M_PI ||
					    !cm.Project(w.T() * dir, x, y))
						continue;
					const double d = (at - eye).Norm();
					spot(x, y, 1.6 * g_level[h] * g_cover[h] * (0.4 + 0.6 * c) / (d * d), std::max(0.9, 0.35 / d * 0.8)); // 160 DN at 1 m and 100
				}
			for (const V3 &l : lamp)
				if (cm.Project(w.T() * (l - eye).Unit(), x, y))
					spot(x, y, 150, 1.2);
			s->cam[i] = {1, (uint32_t)i, 640, 480, 640, (uint32_t)(i * 640 * 480), 0.0004f, 4};
		}
		if (g_mode == 4) { // Meta's tracker: the drawn LEDs of this capture against the truth, and its pose of each
			Quest1WmrSetReplaces(0, true), Quest1WmrSetReplaces(1, true);
			q1vtouch_shm vt;
			bool have = false;
			if (const q1vtouch_shm *m = StandInFile()) {
				const uint32_t a = __atomic_load_n(&m->seq, __ATOMIC_ACQUIRE);
				memcpy(&vt, (const void *)m, sizeof(vt));
				have = !(a & 1) && __atomic_load_n(&m->seq, __ATOMIC_ACQUIRE) == a;
			}
			const q1vtouch_set *set = have ? q1vtouch_find(&vt, (int64_t)(t * 1e9)) : nullptr;
			if (set && (vt.on[0] || vt.on[1])) {
				g_framesWithStandIn++;
				int n = 0;
				for (int h = 0; h < 2; h++) { // how many LEDs of each the cameras see
					int most = 0;
					for (int i = 0; i < 4; i++) {
						int k = 0;
						for (const q1opt::Led &l : told[h]) {
							V3 at, dir;
							double x, y;
							if (q1opt::Seen(P[h], l, hp + hr * cams[i].t, at, dir) < cos(Q1VTOUCH_FULL_DEG * M_PI / 180) ||
							    !cams[i].Project((hr * cams[i].R).T() * dir, x, y))
								continue;
							k++;
							if (x < 4 || y < 4 || x > 635 || y > 475 || (g_away & (1 << h)))
								continue;
							bool there = false; // what Meta's tracker expects to see is drawn
							for (uint32_t b = 0; b < set->count[i]; b++)
								there = there || hypot(x - set->blob[i][b].x, y - set->blob[i][b].y) < 4;
							g_expected++, g_missing += !there;
						}
						most = std::max(most, k);
					}
					g_seenLeds.push_back(most);
				}
				for (int i = 0; i < 4; i++) {
					const q1opt::Camera &cm = cams[i];
					const V3 eye = hp + hr * cm.t;
					const M3 w = hr * cm.R;
					for (uint32_t b = 0; b < set->count[i]; b++, n++) { // the nearest LED of either truth
						double best = 1e9;
						for (int h = 0; h < 2; h++)
							for (const q1opt::Led &l : told[h]) {
								V3 at, dir;
								double x, y;
								if (q1opt::Seen(P[h], l, eye, at, dir) > 0 && cm.Project(w.T() * dir, x, y))
									best = std::min(best, hypot(x - set->blob[i][b].x, y - set->blob[i][b].y));
							}
						g_drawnPx.push_back(best);
					}
				}
				g_drawnSets += n > 0;
			}
		}
		if (touchMode()) { // Meta's pose of it, as the controllers' update gives it
			const double grip[3] = {P[1].p.x, P[1].p.y, P[1].p.z};
			const V3 v = q1opt::Log(P[1].R);
			const double a = v.Norm(), k = a > 1e-9 ? sin(a / 2) / a : 0.5, q[4] = {cos(a / 2), v.x * k, v.y * k, v.z * k};
			Quest1WmrTouchSeen(1, grip, q);
		}
		s->frame_type = Q1CAM_FRAME_CONTROLLER, s->ncams = 4, s->frameset = (uint64_t)n, s->capture_mono_ns = (int64_t)(t * 1e9);
		__atomic_store_n(&s->seq, s->seq + 1, __ATOMIC_SEQ_CST);
		__atomic_store_n(&r->write_count, r->write_count + 1, __ATOMIC_RELEASE);
	}
}

// --- the checks --------------------------------------------------------------------------------------------------------

static void Judge(const char *what, int h, double t0, double from, double to, double minLive, double maxMm, double maxDeg, int &fails)
{
	std::vector<Got> got;
	{
		std::lock_guard<std::mutex> l(g_gotLock);
		for (const Got &x : g_got[h])
			if (x.t - t0 >= from && x.t - t0 < to)
				got.push_back(x);
	}
	std::vector<double> mm, deg;
	double step = 0;
	V3 last;
	for (const Got &x : got) {
		if (!x.p.poseIsValid)
			continue;
		const q1opt::Pose P = Truth(h, x.t - t0);
		const double q[4] = {x.p.qRotation.w, x.p.qRotation.x, x.p.qRotation.y, x.p.qRotation.z};
		const V3 at(x.p.vecPosition[0], x.p.vecPosition[1], x.p.vecPosition[2]);
		if (!mm.empty())
			step = std::max(step, (at - last).Norm());
		last = at;
		mm.push_back((at - P.p).Norm() * 1e3);
		deg.push_back(q1opt::AngleBetween(q1opt::FromQuat(q), P.R) * 180 / M_PI);
	}
	auto at = [](std::vector<double> v, double p) {
		if (v.empty())
			return 1e9;
		std::sort(v.begin(), v.end());
		return v[(size_t)(p * (v.size() - 1))];
	};
	const double live = got.empty() ? 0 : (double)mm.size() / got.size();
	const bool bad = live < minLive || at(mm, 0.95) > maxMm || at(deg, 0.95) > maxDeg;
	printf("%s %-10s %s: %4zu poses, %.0f %% valid, off by %.1f mm (95 %%: %.1f, worst %.0f), %.2f deg (95 %%: %.2f), largest step %.0f mm, LEDs at %.0f\n",
	       bad ? "FAIL" : "ok  ", what, h ? "right" : "left ", got.size(), live * 100, at(mm, 0.5), at(mm, 0.95), at(mm, 1), at(deg, 0.5),
	       at(deg, 0.95), step * 1e3, g_level[h]);
	fails += bad;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, nullptr, _IOLBF, 0);
	const double secs = argc > 1 ? atof(argv[1]) : 12;
	g_speed = argc > 2 ? atof(argv[2]) : 1, g_hide = argc > 3 ? atof(argv[3]) : 0.3;
	g_room = argc > 5 && strcmp(argv[5], "-") ? argv[5] : nullptr;
	g_mode = argc > 6 ? !strcmp(argv[6], "close") ? 1 : !strcmp(argv[6], "touch") ? 2 : !strcmp(argv[6], "touchonly") ? 3
	                  : !strcmp(argv[6], "standin") || !strcmp(argv[6], "standin10") ? 4 : 0 : 0;
	if (argc > 6 && !strcmp(argv[6], "standin10"))
		g_metaPeriod = 0.1;
	const bool touch = touchMode();
	if (g_mode == 3)
		g_away = 1;
	EVRInitError e = InitServerDriverContext(&g_context);
	(void)e;
	q1wmr_shm *shm = Share<q1wmr_shm>(Q1WMR_SHM_PATH, sizeof(q1wmr_shm));
	shm->version = Q1WMR_SHM_VERSION;
	for (int h = 0; h < 2; h++) {
		q1wmr_controller *c = &shm->hand[h];
		c->connected = h == 0 || !touch, c->kind = Q1WMR_KIND_REFERENCE, c->battery = 190;
		const std::vector<q1opt::Led> l = Ring(h);
		c->led_count = (uint32_t)l.size();
		for (size_t i = 0; i < l.size(); i++) {
			const double p[3] = {l[i].pos.x, l[i].pos.y, l[i].pos.z}, n[3] = {l[i].normal.x, l[i].normal.y, l[i].normal.z};
			for (int k = 0; k < 3; k++)
				c->led_pos[i][k] = (float)p[k], c->led_normal[i][k] = (float)n[k];
		}
		c->ring_pos[0] = (float)kRing[h].x, c->ring_pos[1] = (float)kRing[h].y, c->ring_pos[2] = (float)kRing[h].z;
		c->time_ns = NowNs();
	}
	__atomic_store_n(&shm->magic, Q1WMR_SHM_MAGIC, __ATOMIC_RELEASE);
	const double t0 = Now();
	Quest1WmrSetHeadPoseAt([t0](int64_t t, HmdMatrix34_t &m) {
		DriverPose_t f{};
		Quest1FrameApply(f);
		const double q[4] = {f.qWorldFromDriverRotation.w, f.qWorldFromDriverRotation.x, f.qWorldFromDriverRotation.y, f.qWorldFromDriverRotation.z};
		const M3 W = q1opt::FromQuat(q), R = W * HeadR(t * 1e-9 - t0);
		const V3 p = W * HeadP(t * 1e-9 - t0);
		for (int i = 0; i < 3; i++)
			for (int k = 0; k < 3; k++)
				m.m[i][k] = (float)R.m[i][k];
		m.m[0][3] = (float)(p.x + f.vecWorldFromDriverTranslation[0]), m.m[1][3] = (float)(p.y + f.vecWorldFromDriverTranslation[1]),
		m.m[2][3] = (float)(p.z + f.vecWorldFromDriverTranslation[2]);
		return true;
	});
	std::thread imu(ImuLoop, shm, t0), cam(CameraLoop, shm, t0, argc > 4 ? atoi(argv[4]) : 10);
	Quest1Wmr wmr;
	wmr.Init();
	const double a = 2, b = a + secs; // both in sight
	while (Now() - t0 < b)
		usleep(100000);
	g_away = 1; // the left one behind the back for 2 s
	while (Now() - t0 < b + 2)
		usleep(100000);
	g_away = g_mode == 3;
	while (Now() - t0 < b + 5)
		usleep(100000);
	g_truth[0] += 3300, g_truth[1] -= 3300; // the clock's reading moved (the link's pace changed)
	while (Now() - t0 < b + 9)
		usleep(100000);
	int fails = 0;
	if (g_mode == 4) {
		Judge("both seen", 0, t0, a, b, 0.99, 15, 3, fails);
		Judge("both seen", 1, t0, a, b, 0.99, 15, 3, fails);
		// out of sight: Meta's pose, here the truth; at 10 poses a second (unworn) up to 0.1 s old, but Meta's still
		Judge("by Meta", 0, t0, b + 0.3, b + 2, 0.99, g_metaPeriod > 0.05 ? 60 : 15, g_metaPeriod > 0.05 ? 15 : 5, fails);
		std::sort(g_drawnPx.begin(), g_drawnPx.end());
		const double med = g_drawnPx.empty() ? 1e9 : g_drawnPx[g_drawnPx.size() / 2],
		             p95 = g_drawnPx.empty() ? 1e9 : g_drawnPx[g_drawnPx.size() * 95 / 100];
		const bool bad = med > 1.5 || p95 > 4 || g_drawnSets < 0.8 * g_framesWithStandIn || g_framesWithStandIn < 100;
		printf("%s drawn      both : %d frame sets with LEDs to draw, %zu spots, %.2f px from the truth's (95 %%: %.2f)\n",
		       bad ? "FAIL" : "ok  ", g_drawnSets, g_drawnPx.size(), med, p95);
		fails += bad;
		std::sort(g_seenLeds.begin(), g_seenLeds.end());
		const int few = g_seenLeds.empty() ? 0 : g_seenLeds[g_seenLeds.size() / 20], half = g_seenLeds.empty() ? 0 : g_seenLeds[g_seenLeds.size() / 2];
		// (not drawn: in the half second before the driver is sure of a controller found again, and the frame's edges)
		const double missing = 100.0 * g_missing / std::max(1, g_expected);
		const bool badSeen = few < 5 || missing > 8 || !g_expected;
		printf("%s visible    both : %d of the %d LEDs in the best camera (5 %%: %d); of those Meta's tracker expects %.1f %% not drawn\n",
		       badSeen ? "FAIL" : "ok  ", half, Q1VTOUCH_LEDS, few, missing);
		fails += badSeen;
	} else if (g_mode == 3) {
		printf("%s touchonly  left : %d times followed, never in sight\n", g_followed ? "FAIL" : "ok  ", g_followed.load());
		fails += g_followed > 0;
	} else if (touch) { // the left one only, and while both are in sight
		Judge("by a Touch", 0, t0, a, b, 0.99, 15, 3, fails);
		Judge("seen again", 0, t0, b + 2.5, b + 5, 0.99, 15, 3, fails);
		Judge("clock moved", 0, t0, b + 7, b + 9, 0.99, 15, 3, fails);
	}
	if (touch || g_mode == 4) {
		wmr.Shutdown();
		g_stop = true;
		imu.join(), cam.join();
		unlink(Q1CAM_CTL_RING_PATH), unlink(Q1CAM_CTL_RING_PATH ".want"), unlink(Q1WMR_SHM_PATH);
		unlink(Q1TOUCH_LIST_PATH), unlink("/dev/shm/00000000000000a1"), unlink(Q1VTOUCH_SHM_PATH);
		return fails ? 1 : 0;
	}
	for (int h = 0; h < 2; h++)
		Judge(g_mode ? "close" : "both seen", h, t0, a, b, 0.99, 15, 3, fails);
	Judge("other away", 1, t0, b, b + 2, 0.99, 15, 3, fails);
	Judge("away 0.3 s", 0, t0, b, b + 0.3, 0.99, 60, 5, fails);
	Judge("seen again", 0, t0, b + 2.5, b + 5, 0.99, 15, 3, fails);
	for (int h = 0; h < 2; h++)
		Judge("clock moved", h, t0, b + 7, b + 9, 0.99, 15, 3, fails);
	wmr.Shutdown();
	g_stop = true;
	imu.join(), cam.join();
	unlink(Q1CAM_CTL_RING_PATH), unlink(Q1CAM_CTL_RING_PATH ".want"), unlink(Q1WMR_SHM_PATH);
	return fails ? 1 : 0;
}
