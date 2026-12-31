// Frame-style passthrough provider (docs/passthrough.md, "Route (a) design"): feeds SteamVR's own roomview
// (vrcompositor CTrackedCamera) from the camera ring written by libq1camtap, through the shared state
// VR_CameraPassthroughState. A separate OpenVR client (Overlay type, so that it has the compositor connection the
// resource manager needs); started only while SteamVR runs.
//
// Layout (reversed from vrcompositor 0x15f310/0x15f048 and vrclient CVRCameraPassthroughInternal):
//   state (0x6200 bytes): two camera-type blocks at +0x14 and +0x20e8 (0x20d4 bytes each). In a block b:
//     b+0 u32 generation, b+4 u8 "type enabled", b+8 u32 record count N, b+0x40 u8 "ready",
//     camera c (0 = left, 1 = right): records at b + 0x44 + c*0x1040 + k*0x104 {u32 state; u8 desc[248]; u64 sharedHandle},
//     b+0x20c4 + 8*c: u64 spline-distortion shared handle.
//   record state: 0 free, 1 frame ready (provider), 2 taken by the compositor (it frees older ones).
//   The frame images are shared Vulkan images from IVRIPCResourceManagerClient::NewSharedVulkanImage (the blob has no
//   dma-buf import, but its opaque fd is a dma-buf: ReceiveSharedFd + mmap gives CPU access; the pixel layout of that
//   memory (tiling) still has to be confirmed live).
// The roomview data is enabled (block byte +4) only once a frame is in place, and disabled again on exit or when the
// camera ring goes stale: never leave it enabled without frames (vrcompositor's watchdog aborts).
//
// Pixels: vrcompositor's roomview fragment shader reads the frame as YUV in an RGBA8 image (R = Cr, G = Y, B = Cb, chroma
// centred on 0.5019) and converts it to linear RGB; the memory is NV12 (see WriteYuv).
//
// Env: PT_BLOCK (0|1, default 0), PT_N (records per camera, default 6: one shown, one ready, two being drawn, two that vrcompositor's frames on the GPU still read), PT_HZ (default 30), PT_PATTERN=1|2 (synthetic
// gradient or checkerboard instead of camera frames), PT_DUMP=1 (log record states once a second), PT_RING (ring path).
// No frame content is logged or stored.
#include <openvr.h>

#include <dirent.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// Touched (mtime) at most four times a second while the compositor takes our frames, i.e. while the roomview shows:
// driver_quest1 computes the passthrough's depth only then (camera.cpp RoomviewShown). The cameras' frames keep coming
// whether it shows or not (this provider keeps a frame ready for the next opening), and the depth ran on them all the
// time: 25-30 % of a core of CPUs 4-7 with no roomview at all (perf, 2026-11-20).
static const char *const kShownPath = "/dev/shm/quest1-roomview.shown";
//! driver_quest1/passthroughDark ("on" or "off"): written by the driver as it changes
static const char *const kDarkPath = "/tmp/quest1-passthrough-dark";

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../steamvr-quest1/q1json.h"
#include "../steamvr-quest1/camera_views.h"
#include "../steamvr-quest1/quest1_camera_ring.h"
#include "roomview_gpu.h"
#include "roomview_dark.h"
#include "roomview_keep.h"
#include "roomview_seen.h"
#include "roomview_show.h"
#include "roomview_steamvr.h"

using namespace vr;

static const size_t kStateSize = 0x6200;
static const size_t kBlock[2] = {0x14, 0x20e8};
static const size_t kRecStride = 0x104, kCamStride = 0x1040, kRec0 = 0x44, kSpline = 0x20c4;
static const int kW = 640, kH = 480; // camera image size
static const double kSphereM = 3.0;  // where everything is without a depth (the driver's mesh is a sphere of this radius then)
static volatile sig_atomic_t g_quit;

static int64_t NowNs()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void OnSig(int) { g_quit = 1; }

static bool Running(const char *comm)
{
	bool found = false;
	if (DIR *d = opendir("/proc")) {
		while (dirent *de = readdir(d)) {
			char path[64], name[32] = "";
			snprintf(path, sizeof(path), "/proc/%s/comm", de->d_name);
			if (FILE *f = fopen(path, "r")) {
				if (fscanf(f, "%31s", name) == 1 && !strcmp(name, comm))
					found = true;
				fclose(f);
			}
			if (found)
				break;
		}
		closedir(d);
	}
	return found;
}

static uint8_t *MapState()
{
	DIR *d = opendir("/dev/shm");
	if (!d)
		return nullptr;
	uint8_t *out = nullptr;
	while (dirent *de = readdir(d)) {
		if (!strstr(de->d_name, "-Shm_"))
			continue;
		std::string p = std::string("/dev/shm/") + de->d_name;
		struct stat st;
		if (stat(p.c_str(), &st) || (size_t)st.st_size != kStateSize)
			continue;
		int fd = open(p.c_str(), O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;
		void *m = mmap(nullptr, kStateSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		close(fd);
		if (m != MAP_FAILED) {
			out = (uint8_t *)m;
			printf("ptprovider: state %s\n", p.c_str());
			break;
		}
	}
	closedir(d);
	return out;
}

//! A camera's factory calibration (camera_calibration_v2.json, Meta's Fisheye62 model on the raw 640x480 image): focal
//! length and principal point in pixels, the radial coefficients of theta^2..theta^12 (the roomview shader takes the
//! first four: Kannala-Brandt), DeviceFromCamera (OpenCV camera axes in the device frame).
struct Calib
{
	bool ok = false;
	double f = 191, cx = 319.5, cy = 239.5;
	double k[6] = {0.29, 0, -0.15, 0.09, -0.02, 0};
	double p[2] = {0, 0};                  // Fisheye62 tangential
	double kb[4] = {1e-6, 0, 0, 0};        // the roomview shader's own four: the eyes' pictures are equidistant (EyeCamera)
	double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

static Calib LoadCalib(int id)
{
	Calib c;
	const char *paths[] = {getenv("PT_CALIB"), "/persist/calibration/camera_calibration_v2.json",
	                       "/run/q1track/calibration/camera_calibration_v2.json"};
	q1json::Json root;
	for (const char *path : paths)
		if (path && q1json::ParseJsonFile(path, root))
			break;
	const q1json::Json *list = root.Get("CameraCalibration");
	if (!list || list->type != q1json::Json::Arr)
		return c;
	for (const q1json::Json &e : list->arr) {
		const q1json::Json *jid = e.Get("Id");
		int eid = !jid ? -1 : jid->type == q1json::Json::Num ? (int)jid->num : jid->type == q1json::Json::Str ? atoi(jid->str.c_str()) : -1;
		if (eid != id)
			continue;
		const q1json::Json *pj = e.Get("Projection"), *dj = e.Get("Distortion"), *dfc = e.Get("DeviceFromCamera");
		const q1json::Json *pc = pj ? pj->Get("Coefficients") : nullptr, *dc = dj ? dj->Get("Coefficients") : nullptr;
		double proj[3], dist[8];
		if (pc && dc && dfc && pc->Numbers(proj, 3) && dc->Numbers(dist, 8) && dfc->Numbers(c.m, 16)) {
			c.f = proj[0], c.cx = proj[1], c.cy = proj[2];
			for (int i = 0; i < 6; i++)
				c.k[i] = dist[i];
			c.p[0] = dist[6], c.p[1] = dist[7];
			c.ok = true;
		}
		break;
	}
	return c;
}

//! Fisheye62 projection of a camera-frame direction (OpenCV axes) to a raw pixel. False behind or beyond ~92 degrees.
static bool Project62(const Calib &c, const double d[3], double &px, double &py)
{
	double r = sqrt(d[0] * d[0] + d[1] * d[1]);
	double th = atan2(r, d[2]);
	if (th > 1.6)
		return false;
	double t2 = th * th, poly = 1, tp = 1;
	for (int i = 0; i < 6; i++)
		tp *= t2, poly += c.k[i] * tp;
	double thd = th * poly;
	double u = r > 1e-12 ? thd * d[0] / r : 0, v = r > 1e-12 ? thd * d[1] / r : 0;
	double r2 = u * u + v * v;
	double ut = u + 2 * c.p[0] * u * v + c.p[1] * (r2 + 2 * u * u);
	double vt = v + 2 * c.p[1] * u * v + c.p[0] * (r2 + 2 * v * v);
	px = c.f * ut + c.cx, py = c.f * vt + c.cy;
	return true;
}

/*
 * The eyes' pictures. vrcompositor's roomview takes one camera image per eye and draws it on the driver's mesh, seen from the
 * eye. Each eye gets an image of its own, taken from where the eye is: the GPU draws it from the four cameras' pictures and the
 * depth each camera sees (roomview_gpu.h). Straight ahead, equidistant, at the bottom camera's own density.
 *
 * Until 2026-12-17 the image was taken at the bottom camera, ~8 cm from the eye, made by the CPU (2.6 ms an eye), and the mesh
 * moved every point to where the eye sees it: whatever was wrong with the mesh (2 degrees a cell, a depth 30-70 ms older
 * than the picture) tore a moving hand; the top camera's part was placed at 3 m, so a raised hand broke in two there.
 */
static Calib EyeCamera(double f, const float pos[3])
{
	Calib v;
	v.ok = true;
	v.f = f, v.cx = (kW - 1) / 2.0, v.cy = (kH - 1) / 2.0;
	for (double &k : v.k)
		k = 0;
	// DeviceFromCamera: OpenCV axes (x right, y down, z forward) = device (x, -y, -z). (v.kb: all four at zero would make the
	// shader a pinhole)
	const double m[16] = {1, 0, 0, pos[0], 0, -1, 0, pos[1], 0, 0, -1, pos[2], 0, 0, 0, 1};
	memcpy(v.m, m, sizeof(m));
	return v;
}

//! device-frame point -> raw pixel (centres at integers) of a camera; false if it does not see it
static bool Seen(const Calib &c, const double p[3], double &px, double &py)
{
	const double q[3] = {p[0] - c.m[3], p[1] - c.m[7], p[2] - c.m[11]};
	double d[3];
	for (int i = 0; i < 3; i++)
		d[i] = c.m[i] * q[0] + c.m[4 + i] * q[1] + c.m[8 + i] * q[2];
	return d[2] > 0 && Project62(c, d, px, py) && px >= 0 && py >= 0 && px <= kW - 1 && py <= kH - 1;
}

//! raw pixel (0..640 x 0..480, centres at +0.5) -> device-frame direction
static bool PixelRay(const Calib &c, double px, double py, double d[3])
{
	double r[3];
	if (!FisheyeRay([&](const double q[3], double &x, double &y) { return Project62(c, q, x, y); }, c.f, c.cx, c.cy, px - 0.5, py - 0.5, r))
		return false;
	for (int k = 0; k < 3; k++)
		d[k] = c.m[k * 4] * r[0] + c.m[k * 4 + 1] * r[1] + c.m[k * 4 + 2] * r[2];
	return true;
}

//! The frame image's RGBA8 pixel (R = Cr, G = Y', B = Cb, A) of a gray: neutral chroma, Y' in the green byte.
static inline uint32_t GrayPixel(uint8_t y) { return 0xff000000u | 128u << 16 | (uint32_t)y << 8 | 128u; }

//! How bright one camera is against another (they expose separately): the same far points in both pictures, followed slowly.
struct Match
{
	std::vector<uint32_t> a, b; //!< pixel offsets
	double gain = 1;            //!< b times this is as bright as a
	void Build(const Calib &ca, const Calib &cb)
	{
		for (int el = -80; el <= 80; el += 3)
			for (int az = -80; az <= 80; az += 3) {
				const double z = az * M_PI / 180, e = el * M_PI / 180, p[3] = {3 * sin(z) * cos(e), 3 * sin(e), -3 * cos(z) * cos(e)};
				double ax, ay, bx, by;
				if (!Seen(ca, p, ax, ay) || !Seen(cb, p, bx, by) || std::min({ax, ay, kW - ax, kH - ay, bx, by, kW - bx, kH - by}) < 30)
					continue;
				a.push_back((uint32_t)((int)ay * kW + (int)ax)), b.push_back((uint32_t)((int)by * kW + (int)bx));
			}
	}
	void Follow(const uint8_t *ia, const uint8_t *ib)
	{
		uint32_t sa = 0, sb = 0;
		for (size_t i = 0; i < a.size(); i++)
			sa += ia[a[i]], sb += ib[b[i]];
		if (a.size() > 30 && sb > a.size() * 4)
			gain += (std::max(0.5, std::min(4.0, (double)sa / sb)) - gain) / 8;
	}
};

//! The depth each camera sees (quest1_camera_ring.h, q1cam_depth_views), copied out under its sequence lock.
struct DepthViews
{
	q1cam_depth_views v = {};
	const q1cam_depth_views *shm = nullptr;

	//! The depth of the frame set of capNs: the driver makes it from the same frame set, so it is waited for, 25 ms at most and not past `until`, while
	//! the driver is at it (its last one is recent). Late, the last one is taken. False: none (the fixed distance).
	bool Read(int64_t capNs, int64_t until)
	{
		if (!shm) {
			const int fd = open(Q1CAM_VIEWS_PATH, O_RDONLY | O_CLOEXEC);
			if (fd < 0)
				return false;
			struct stat st;
			void *m = !fstat(fd, &st) && (size_t)st.st_size >= sizeof(v) ? mmap(nullptr, sizeof(v), PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;
			close(fd);
			if (m == MAP_FAILED)
				return false;
			shm = (const q1cam_depth_views *)m;
		}
		until = std::min(until, NowNs() + 25000000);
		for (;;) {
			const uint32_t seq = __atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE);
			const int64_t have = __atomic_load_n(&shm->capture_mono_ns, __ATOMIC_ACQUIRE), left = until - NowNs();
			if (left <= 0 || (!(seq & 1) && (have >= capNs || capNs - have > 500000000LL || !shm->valid)))
				break;
			const timespec ts = {0, (long)std::min<int64_t>(left, 5000000)};
			syscall(SYS_futex, (void *)&shm->seq, FUTEX_WAIT, seq, &ts, nullptr, 0);
		}
		for (int tries = 0; tries < 4; tries++) {
			const uint32_t seq = __atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE);
			if (seq & 1) {
				usleep(200);
				continue;
			}
			memcpy(&v, (const void *)shm, sizeof(v));
			__atomic_thread_fence(__ATOMIC_ACQUIRE);
			if (__atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE) == seq)
				return v.magic == Q1CAM_VIEWS_MAGIC && v.valid && capNs - v.capture_mono_ns < 1000000000LL;
		}
		return false;
	}
};

//! Test pattern 5: each pixel of the image as the shader's model (FillDesc: KB fisheye, the record's pose) places it, in
//! device directions: lines every 10 degrees of azimuth and elevation, the horizon and straight ahead in red, above the
//! horizon lighter. With the head level, the red cross must sit on the virtual world's horizon, straight ahead.
static void DirectionGrid(const Calib &cal, std::vector<uint8_t> &luma, std::vector<uint8_t> &red)
{
	luma.assign((size_t)kW * kH, 0), red.assign((size_t)kW * kH, 0);
	const double deg = 180 / M_PI;
	for (int y = 0; y < kH; y++)
		for (int x = 0; x < kW; x++) {
			double u = (x - cal.cx) / cal.f, v = (y - cal.cy) / cal.f, thd = sqrt(u * u + v * v), th = thd;
			for (int it = 0; it < 20; it++) { // th (1 + k1 th^2 + ...) = thd
				double t2 = th * th, poly = 1 + t2 * (cal.kb[0] + t2 * (cal.kb[1] + t2 * (cal.kb[2] + t2 * cal.kb[3])));
				double dpoly = 1 + t2 * (3 * cal.kb[0] + t2 * (5 * cal.kb[1] + t2 * (7 * cal.kb[2] + t2 * 9 * cal.kb[3])));
				th -= (th * poly - thd) / dpoly;
			}
			double s = thd > 1e-9 ? sin(th) / thd : 1, dc[3] = {u * s, v * s, cos(th)}, d[3];
			for (int r = 0; r < 3; r++)
				d[r] = cal.m[r * 4] * dc[0] + cal.m[r * 4 + 1] * dc[1] + cal.m[r * 4 + 2] * dc[2];
			double az = atan2(d[0], -d[2]) * deg, el = asin(std::max(-1.0, std::min(1.0, d[1]))) * deg;
			double fe = fabs(el - 10 * std::round(el / 10)), fa = fabs(az - 10 * std::round(az / 10));
			size_t i = (size_t)y * kW + x;
			luma[i] = el > 0 ? 110 : 50;
			if (fe < 0.5 || fa < 0.5)
				luma[i] = 235;
			if ((fabs(el) < 0.8 && fabs(az) < 60) || (fabs(az) < 0.8 && fabs(el) < 60))
				red[i] = 1, luma[i] = 150;
		}
}

//! The per-frame record descriptor (248 bytes) vrcompositor copies (0x15f4bc) into its camera state (0x15f748..0x15f8b4):
//!   +8 double capture time (s); +16..+28 float fx, fy, cx, cy (pixels: the shader divides by the block's image size);
//!   +32..+44 float k1..k4 (Kannala-Brandt fisheye; all zero = pinhole); +224 u8 "spline" (adds the spline distortion
//!   image, model 2); +228.. spline scale/offset; +48, +96, +144 three 3x4 float matrices (poses, below).
static void FillDesc(uint8_t *desc, double captureS, const Calib &cal, const HmdMatrix34_t &head)
{
	memset(desc, 0, 248);
	memcpy(desc + 8, &captureS, sizeof(captureS));
	float in[8] = {(float)cal.f, (float)cal.f, (float)(cal.cx + 0.5), (float)(cal.cy + 0.5),
	               (float)cal.kb[0], (float)cal.kb[1], (float)cal.kb[2], (float)cal.kb[3]};
	memcpy(desc + 16, in, sizeof(in));
	// +48: the camera's pose in raw tracking space at the capture (head pose at capture * Meta's DeviceFromCamera, OpenCV
	// camera axes): it becomes the shader's _m3, which projects the mesh's points (raw space: driver_quest1 publishes the mesh
	// with its rawFromMeshPose) into the camera.
	// +96: DeviceFromCamera alone (head frame): vrcompositor (0x160a80) draws each eye with the camera nearest to it,
	// comparing these with the eye positions (when params byte 1, state[3], is set: roomview_show.h).
	// +144: identity. vrcompositor turns the mesh by X = (+144) * P^-1 (P: the head pose it renders with) into its _m1 (head
	// -> eye * X): with the identity that is P^-1, raw space -> the head at display, exact for any P. See
	// docs/passthrough.md, "The view 35 degrees too low" and "The mesh in tracking space".
	float m1[12];
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 4; c++)
			m1[r * 4 + c] = (float)cal.m[r * 4 + c];
	memcpy(desc + 96, m1, sizeof(m1));
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 4; c++)
			m1[r * 4 + c] = (float)(head.m[r][0] * cal.m[c] + head.m[r][1] * cal.m[4 + c] + head.m[r][2] * cal.m[8 + c] +
			                        (c == 3 ? head.m[r][3] : 0));
	memcpy(desc + 48, m1, sizeof(m1));
	const float identity[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
	memcpy(desc + 144, identity, sizeof(identity));
	// +204..+216: the valid image area in texture coordinates (u min, v min, u max, v max; the fragment shader's bounds,
	// vrcompositor 0x15f754 -> uniforms _m15/_m16): outside it the roomview is black.
	// Unbounded: where the bottom cameras do not see (above the horizon), the image's edge is stretched (the sampler clamps
	// to the edge) instead of black, as Meta's passthrough does
	const float bounds[4] = {-100, -100, 101, 101};
	memcpy(desc + 204, bounds, sizeof(bounds));
}

//! The head pose (raw tracking space) at a frame set's capture, from driver_quest1 (quest1_camera_ring.h, q1cam_poses). It
//! wakes on the same frame set as we do: waited for until `until` (0: a look only).
static bool CapturePose(int64_t capNs, HmdMatrix34_t &out, int64_t until = 0)
{
	static const q1cam_poses *poses = nullptr;
	if (!poses) {
		int fd = open(Q1CAM_POSES_PATH, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			return false;
		void *m = mmap(nullptr, sizeof(q1cam_poses), PROT_READ, MAP_SHARED, fd, 0);
		close(fd);
		if (m == MAP_FAILED)
			return false;
		poses = (const q1cam_poses *)m;
	}
	if (!capNs || poses->magic != Q1CAM_POSES_MAGIC)
		return false;
	for (;;) {
		for (const q1cam_pose_entry &e : poses->entry) {
			uint32_t seq = __atomic_load_n(&e.seq, __ATOMIC_ACQUIRE);
			if ((seq & 1) || e.capture_mono_ns != capNs)
				continue;
			memcpy(&out.m[0][0], (const void *)e.raw_from_head, sizeof(out.m));
			__atomic_thread_fence(__ATOMIC_ACQUIRE);
			if (__atomic_load_n(&e.seq, __ATOMIC_ACQUIRE) == seq)
				return true;
		}
		if (NowNs() >= until)
			return false;
		usleep(500);
	}
}

//! What made the pictures late while the room view shows, one line in 10 s at most and only when one was (docs/passthrough.md, "Black for a late
//! picture"): the longest time from one picture to the next, and where the second one's went.
struct Late
{
	enum Stage { Wait, Pose, Depth, Ours, Gpu, kStages }; //!< in the ring before we took it; then for its head pose, its depth, our own work, the GPU
	struct Times
	{
		int64_t at[kStages + 1] = {};
		void Came(int64_t arrivalNs, int64_t now) { at[0] = arrivalNs, std::fill(at + 1, at + kStages + 1, now); }
		void Did(Stage s) { std::fill(at + s + 1, at + kStages + 1, NowNs()); }
	};
	std::atomic<int> again{0}; //!< the last picture offered again (roomview_keep.h)
	std::atomic<int> torn{0}, noPose{0};
	int pictures = 0;
	int64_t last = 0, said = 0, longest = 0, of[kStages] = {};

	void Published(const Times &t, int64_t now, bool idle)
	{
		const int64_t *at = t.at;
		if (last && !idle && now - last > longest) {
			longest = now - last;
			for (int s = 0; s < kStages; s++)
				of[s] = at[s + 1] - at[s];
		}
		last = idle ? 0 : now;
		pictures++;
	}
	void Say(int64_t now)
	{
		if (now - said < 10000000000LL)
			return;
		if (again || torn || noPose) {
			printf("ptprovider: late pictures in %.0f s: %d new, the last one offered again %d times; the longest without a new one %.0f ms, whose picture "
			       "waited %.0f ms for us, %.0f for its pose, %.0f for the depth, took us %.0f, %.0f for the GPU; %d overwritten while copied, %d without a pose\n",
			       said ? (now - said) * 1e-9 : 0, pictures, again.load(), longest * 1e-6, of[Wait] * 1e-6, of[Pose] * 1e-6, of[Depth] * 1e-6, of[Ours] * 1e-6,
			       of[Gpu] * 1e-6, torn.load(), noPose.load());
			fflush(stdout);
		}
		said = now, again = torn = noPose = 0, pictures = 0, longest = 0;
	}
};

//! A picture on its way: the GPU has it (or, a test pattern, it is there), and then it is vrcompositor's
struct Flight
{
	int job = -1; //!< of the GPU's (-1: nothing to wait for)
	int slot[2] = {};
	double captureS = 0;
	Calib calib[2];
	HmdMatrix34_t head = {};
	bool idle = false;
	Late::Times times;
};

//! Keep the room view's two states together while a game or a stream freezes (roomview_sync.h, issue #9). 20 times a
//! second with an app, so that a room view left on in the grid does not have the time to fade in with it.
static void FollowRoomView()
{
	roomview::SteamVr vrc;
	roomview::Sync sync;
	if (!vrc.Init()) {
		fprintf(stderr, "ptprovider: room view: SteamVR's interfaces not found, its two states stay apart\n");
		return;
	}
	while (!g_quit) {
		const roomview::State s = vrc.Get();
		const roomview::Order o = sync.Update(s, NowNs() * 1e-9);
		if (o.what != roomview::Order::None)
			vrc.Send(o);
		usleep(s.app ? 50000 : 250000);
	}
}

struct Img
{
	SharedTextureHandle_t h = 0;
	uint8_t *map = nullptr;
	size_t len = 0;
	int target = -1; //!< the GPU's (RoomviewGpu::AddTarget)
};

//! The frame images as vrcompositor's roomview shader reads them: RGBA8 holding Y'CbCr (R = Cr, G = Y, B = Cb), linear
//! rows of kW * 4 bytes (the compat layer makes these images linear; its log gives the row pitch). The gray cameras get
//! neutral chroma; `red` marks pattern areas.
template <class Luma, class Red>
static void WriteYuv(Img &im, Luma luma, Red red)
{
	for (int j = 0; j < kH; j++)
		for (int i = 0; i < kW; i++) {
			uint8_t *p = im.map + ((size_t)j * kW + i) * 4;
			bool r = red(i, j);
			p[0] = r ? 240 : 128, p[1] = luma(i, j), p[2] = r ? 90 : 128, p[3] = 255;
		}
}

//! The threads that a picture waits for go before a game's. Its main and render threads are realtime at the lowest priority (src/questgames, patch 21):
//! this program needs 9 % of a CPU and waited for one 16 to 19 % of the time beside Gorilla Tag, up to 120 ms for one picture. At their side of the
//! priorities, by turns in one run: 22 ms of our own work at the worst before, 2 to 4 now (2026-12-29). The unit allows it (LimitRTPRIO, holo-passthrough.sh).
static void BeforeTheGame()
{
	sched_param p = {};
	p.sched_priority = 2;
	if (sched_setscheduler(0, SCHED_FIFO | SCHED_RESET_ON_FORK, &p))
		perror("ptprovider: no realtime priority");
}

int main()
{
	signal(SIGTERM, OnSig);
	signal(SIGINT, OnSig);
	const int blk = getenv("PT_BLOCK") ? atoi(getenv("PT_BLOCK")) & 1 : 0;
	const int N = getenv("PT_N") ? std::max(2, std::min(16, atoi(getenv("PT_N")))) : 6;
	const int hz = getenv("PT_HZ") ? std::max(1, atoi(getenv("PT_HZ"))) : 30;
	const int pattern = getenv("PT_PATTERN") ? atoi(getenv("PT_PATTERN")) : 0; // 1 gradient, 2 checkerboard
	const bool dump = getenv("PT_DUMP") != nullptr;
	const char *ringPath = getenv("PT_RING") ? getenv("PT_RING") : Q1CAM_RING_DEFAULT_PATH;
	const Calib cal[4] = {LoadCalib(0), LoadCalib(1), LoadCalib(2), LoadCalib(3)}; // bottom left, top left, bottom right, top right
	for (int i = 0; i < 4; i++)
		if (!cal[i].ok) {
			fprintf(stderr, "ptprovider: no calibration for camera %d\n", i);
			return 1;
		}
	RoomviewGpu::Eye eye[2];
	Calib calib[2];
	for (int c = 0; c < 2; c++) {
		eye[c].pos[0] = c ? 0.0315f : -0.0315f;
		for (int i = 0; i < 4; i++)
			eye[c].order[i] = (c * 2 + i) % 4; // its own bottom and top camera, then the other side's
		calib[c] = EyeCamera(cal[0].f, eye[c].pos);
	}
	Match topOf[2], across; // each side's top camera against its bottom one, the right bottom one against the left
	for (int c = 0; c < 2; c++)
		topOf[c].Build(cal[c * 2], cal[c * 2 + 1]);
	across.Build(cal[0], cal[2]);
	std::vector<uint8_t> gridLuma[2], gridRed[2];
	if (pattern == 5)
		for (int c = 0; c < 2; c++)
			DirectionGrid(calib[c], gridLuma[c], gridRed[c]);
	// an Overlay-type connection starts vrserver and the dashboard when SteamVR is down: wait for it
	while (!g_quit && !(Running("vrserver") && Running("vrcompositor")))
		sleep(3);
	if (g_quit)
		return 0;
	sleep(10);
	EVRInitError err = VRInitError_None;
	VR_Init(&err, VRApplication_Overlay);
	if (err != VRInitError_None) {
		fprintf(stderr, "ptprovider: VR_Init: %s\n", VR_GetVRInitErrorAsEnglishDescription(err));
		return 1;
	}
	EVRInitError e2;
	auto *rm = (IVRIPCResourceManagerClient *)VR_GetGenericInterface(IVRIPCResourceManagerClient_Version, &e2);
	if (!rm) {
		fprintf(stderr, "ptprovider: no resource manager (%d)\n", (int)e2);
		return 1;
	}
	uint8_t *st = nullptr;
	for (int i = 0; i < 60 && !st && !g_quit; i++) {
		st = MapState();
		if (!st)
			sleep(1);
	}
	if (!st) {
		fprintf(stderr, "ptprovider: VR_CameraPassthroughState not found\n");
		return 1;
	}
	uint8_t *b = st + kBlock[blk];

	RoomviewGpu gpu;
	float camPos[4][3], centre[4][2];
	for (int i = 0; i < 4; i++) {
		for (int k = 0; k < 3; k++)
			camPos[i][k] = (float)cal[i].m[k * 4 + 3];
		centre[i][0] = (float)cal[i].cx, centre[i][1] = (float)cal[i].cy;
	}
	if (!gpu.Init([&](int i, double px, double py, double d[3]) { return PixelRay(cal[i], px, py, d); }, camPos, centre, (float)calib[0].f)) {
		fprintf(stderr, "ptprovider: no GPU: %s\n", gpu.Why());
		return 1;
	}
	printf("ptprovider: the eyes' pictures by %s\n", gpu.DeviceName());

	// frame images: N per camera (left = block camera 0, right = camera 1), plus one spline image per camera
	std::vector<Img> img[2];
	Img spline[2];
	auto make = [&](Img &im, uint32_t w, uint32_t h, uint32_t vkFormat) -> bool {
		// 0x80 (input attachment): the compat layer's mark for linear tiling (the frames are written by the CPU; optimal
		// RGBA8 images are UBWC-compressed on the Adreno 540)
		if (!rm->NewSharedVulkanImage(vkFormat, w, h, false, false, false, 1, 1, 0, vkFormat == 37 ? 0x80 : 0, &im.h) || !im.h)
			return false;
		uint64_t ipc = 0;
		int fd = -1;
		if (!rm->RefResource(im.h, &ipc) || !rm->ReceiveSharedFd(ipc, &fd))
			return false;
		im.len = (size_t)w * h * 4;
		void *m = mmap(nullptr, im.len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (m != MAP_FAILED && vkFormat == 37 && w == (uint32_t)kW) { // the GPU draws into it: the import takes the fd over
			const off_t size = lseek(fd, 0, SEEK_END);
			im.target = gpu.AddTarget(fd, size > 0 ? (VkDeviceSize)size : im.len);
			if (im.target < 0 || gpu.Pitch(im.target) != (size_t)kW * 4) {
				fprintf(stderr, "ptprovider: the GPU can't draw into a frame image: %s\n", im.target < 0 ? gpu.Why() : "its row pitch");
				return false;
			}
		} else {
			close(fd);
		}
		if (m == MAP_FAILED)
			return false;
		im.map = (uint8_t *)m;
		return true;
	};
	for (int c = 0; c < 2; c++) {
		img[c].resize(N);
		for (Img &im : img[c])
			if (!make(im, kW, kH, 37)) {
				fprintf(stderr, "ptprovider: frame image allocation failed\n");
				return 1;
			}
		for (Img &im : img[c])
			std::fill((uint32_t *)im.map, (uint32_t *)im.map + (size_t)kW * kH, GrayPixel(0));
		if (!make(spline[c], 64, 1, 109 /* VK_FORMAT_R32G32B32A32_SFLOAT */) && !make(spline[c], 64, 1, 37)) {
			fprintf(stderr, "ptprovider: spline image allocation failed\n");
			return 1;
		}
		// spline distortion: identity mapping placeholder (format to be confirmed live)
		float *f = (float *)spline[c].map;
		for (int i = 0; i < 64 && (size_t)(i + 1) * 16 <= spline[c].len; i++)
			f[i * 4 + 0] = i / 63.0f, f[i * 4 + 1] = i / 63.0f, f[i * 4 + 2] = 0, f[i * 4 + 3] = 1;
	}

	// publish the pool (everything except the enabled byte), then frames, then enable
	// A new generation at each start: vrcompositor imports a set's images once and starts over only when this changes. With
	// 1 every time (until 2026-12-05), a provider restarted while SteamVR ran had its frames shown through the previous
	// provider's images: the room view froze on that one's last frame.
	uint32_t zero = 0, nrec = (uint32_t)N, gen;
	memcpy(&gen, b, 4);
	gen = gen + 1 ? gen + 1 : 1;
	memcpy(b + 8, &nrec, 4);
	const uint32_t size[2] = {kW, kH}; // the image size the shader divides the projected pixel by (vrcompositor 0x15f504)
	memcpy(b + 12, size, sizeof(size));
	for (int c = 0; c < 2; c++) {
		for (int k = 0; k < N; k++) {
			uint8_t *rec = b + kRec0 + c * kCamStride + k * kRecStride;
			memcpy(rec, &zero, 4);
			memcpy(rec + 4 + 248, &img[c][k].h, 8);
		}
		memcpy(b + kSpline + 8 * c, &spline[c].h, 8);
	}
	memcpy(b, &gen, 4);
	b[0x40] = 1;
	printf("ptprovider: pool ready, block %d, %d images/camera\n", blk, N);
	fflush(stdout);

	// the head tracking's pictures, and the controllers' (roomview_dark.h)
	const struct { const char *path; uint32_t type; } kFrom[2] = {{ringPath, Q1CAM_FRAME_HEADSET}, {Q1CAM_CTL_RING_PATH, Q1CAM_FRAME_CONTROLLER}};
	const q1cam_ring_header *rings[2] = {};
	uint32_t lasts[2] = {};
	roomview::Dark darkView;
	bool dark = false, wasDark = false;
	int64_t lastFrame = 0, lastBeat = 0, lastDump = 0, lastIdle = 0;
	int slot[2] = {0, 0};
	int64_t lastTake = 0;       // when the compositor last took a frame of ours
	int64_t stallSince = 0, lastStallLog = 0;
	int64_t lastShownMark = 0; // when kShownPath was last touched
	int64_t seenAt = 0;        // when roomview::Seen was last asked
	bool seen = true;
	HmdMatrix34_t head = {};   // the head pose at the frame set's capture
	HmdMatrix34_t lastHead = {}; // and at the last one drawn
	bool haveLastHead = false;
	bool haveHead = false;
	DepthViews depth;
	std::vector<uint16_t> fixed(RoomviewGpu::kVerts); // no depth: the mesh's sphere
	for (int i = 0; i < RoomviewGpu::kVerts; i++)
		fixed[i] = (uint16_t)(Q1CAM_VIEW_SCALE / kSphereM);
	int64_t eyesAt = 0;
	{ // made at once, dated 1970: "not shown" (no file at all means a provider that does not say, depth computed always)
		int sf = open(kShownPath, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
		if (sf >= 0) {
			const struct timespec old[2] = {{0, 0}, {0, 0}};
			futimens(sf, old);
			close(sf);
		}
	}
	auto Rec = [&](int c, int k) { return (uint32_t *)(b + kRec0 + c * kCamStride + k * kRecStride); };
	roomview::Keep keep([](void *block, int c, int k) { return (uint32_t *)((uint8_t *)block + kRec0 + c * kCamStride + k * kRecStride); }, b);
	Late lateness;
	auto markShown = [&](int64_t now) { // the roomview shows: driver_quest1 computes its depth
		if (now - lastShownMark > 250000000LL) {
			lastShownMark = now;
			if (!seen) // taken for nobody (roomview_seen.h)
				return;
			int sf = open(kShownPath, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
			if (sf >= 0) {
				futimens(sf, nullptr);
				close(sf);
			}
		}
	};
	std::thread follow(FollowRoomView);
	BeforeTheGame();
	// A thread of its own: the frames' waits for the depth and the GPU, and that wait is what makes a picture late.
	std::atomic<bool> enabled{false}, shows{false};
	std::thread again([&] {
		pthread_setname_np(pthread_self(), "q1 keep picture");
		BeforeTheGame();
		while (!g_quit) {
			if (enabled && keep.Again(NowNs()))
				lateness.again++;
			usleep(shows ? roomview::kLookNs / 1000 : 50000); // (hidden: nothing is taken)
		}
	});
	// The GPU's queue can hold a picture for longer than the cameras take to make the next one: behind vrcompositor's work, on the same ring. So a
	// second one is made meanwhile, and another thread gives them to vrcompositor, in turn, as they are drawn. One at a time (until 2026-12-25), the
	// cameras' next picture was missed each time, and the one after came as late.
	std::mutex flights;
	std::condition_variable landed, left;
	std::deque<Flight> flying;
	std::atomic<bool> tookOne{false};
	int nextJob = 0;
	const auto publish = [&](const Flight &f) {
		for (int c = 0; c < 2; c++) {
			FillDesc((uint8_t *)Rec(c, f.slot[c]) + 4, f.captureS, f.calib[c], f.head);
			if (keep.Publish(c, f.slot[c]))
				tookOne = true; // the one before was taken: the compositor is reading
		}
		lateness.Published(f.times, NowNs(), f.idle);
		lateness.Say(NowNs());
		enabled = true;
		if (!b[4]) {
			b[4] = 1; // enable only now that a frame is in place
			roomview::Show(st);
			printf("ptprovider: roomview data enabled\n");
			fflush(stdout);
		}
	};
	std::thread publisher([&] {
		pthread_setname_np(pthread_self(), "q1 publish");
		BeforeTheGame();
		std::unique_lock<std::mutex> l(flights);
		for (;;) {
			left.wait(l, [&] { return g_quit || !flying.empty(); });
			if (flying.empty())
				return;
			Flight f = flying.front();
			l.unlock();
			const bool drawn = gpu.Wait(f.job);
			f.times.Did(Late::Gpu);
			l.lock();
			if (!drawn) {
				fprintf(stderr, "ptprovider: the GPU failed (%s): starting over\n", gpu.Why());
				g_quit = 1; // FollowRoomView too: joined below, before the room view is turned off
				landed.notify_one();
				return;
			}
			publish(f);
			flying.pop_front();
			landed.notify_one();
		}
	});
	const int64_t period = 1000000000LL / hz;
	int64_t next = NowNs();
	while (!g_quit) {
		int64_t now = NowNs();
		if (now - lastBeat > 1000000000LL) { // keep the producer (libq1camtap) awake
			lastBeat = now;
			char say[8] = {};
			if (FILE *f = fopen(kDarkPath, "r")) {
				if (!fgets(say, sizeof(say), f))
					say[0] = 0;
				fclose(f);
			}
			dark = !strcmp(say, "on\n");
			for (int r = 0; r < 1 + dark; r++) { // (the first ones too: the depth is made from them)
				std::string p = std::string(kFrom[r].path) + ".want";
				int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
				if (fd >= 0) {
					futimens(fd, nullptr);
					close(fd);
				}
			}
		}
		for (int r = 0; r < 1 + dark && !pattern; r++) {
			if (rings[r])
				continue;
			int fd = open(kFrom[r].path, O_RDONLY | O_CLOEXEC);
			struct stat s2;
			if (fd >= 0 && !fstat(fd, &s2) && s2.st_size >= (off_t)sizeof(q1cam_ring_header)) {
				void *m = mmap(nullptr, s2.st_size, PROT_READ, MAP_SHARED, fd, 0);
				if (m != MAP_FAILED) {
					const q1cam_ring_header *h = (const q1cam_ring_header *)m;
					if (h->magic == Q1CAM_RING_MAGIC && h->version == Q1CAM_RING_VERSION)
						rings[r] = h;
					else
						munmap(m, s2.st_size);
				}
			}
			if (fd >= 0)
				close(fd);
		}
		const uint32_t taken = rings[1] ? __atomic_load_n(&rings[1]->write_count, __ATOMIC_ACQUIRE) : 0;
		const int from_ = darkView.Use(dark, taken, taken && rings[1]->slot[(taken - 1) % rings[1]->slot_count].cam[0].present, now);
		const q1cam_ring_header *const hdr = rings[from_];
		uint32_t &last = lasts[from_];
		if (wasDark != (from_ == 1)) {
			wasDark = from_ == 1;
			printf("ptprovider: the %s pictures\n", wasDark ? "controllers' (dark)" : "head tracking's");
			fflush(stdout);
		}
		// The records to write this frame into. At most one record per camera is ready (1) at a time, the newest frame: the
		// compositor takes any ready record, and with several it took old ones (up to 1.7 s old, 336 times a minute while it
		// ran slow: the view jumped back). A record it has taken (2) is left alone; it frees older taken ones itself.
		// While it takes nothing (roomview hidden) the ready frame is only replaced every 1.5 s, to keep the CPU idle: the
		// composite took 4.6 % of a big core at twice a second (2026-12-05). Under the 2 s after which the roomview's data
		// is disabled (below); a round whose frame could not be written (no new frame set, no capture pose) is tried
		// again at the next frame set instead of 1.5 s later.
		bool canWrite, idleRound = false;
		// The compositor took the ready frame: it reads, from now. Until 2026-12-05 this was only noticed at the next write,
		// which in the idle cadence came up to 1.5 s later: the room view turned on showed that frame (old), then black
		// (vrcompositor drops a frame that old) until the provider went back to every frame set, and the depth (computed
		// only once the room view is marked shown) started that late too. The same after a pause of the camera frames
		// over 1 s while shown (no capture pose while the tracking stalls): a cut to black, then the fade back.
		// The compositor also frees the ready frame (1 -> 0) without taking it when its room view starts after a SteamVR
		// start (2026-12-13: the record states logged every 20 ms; this provider only ever sets its ready record to 0
		// within one round, when it reclaims it). Seen as nothing taken, the next frame came at the idle round, up to
		// 1.5 s later: the first passthrough after a restart showed black for 1.2-1.4 s (the SteamVR scene gone, the
		// room not yet), and its "Late initialization" waited for that frame. It reads from now too.
		bool cleared = false;
		const bool wasReading = now - lastTake < 1000000000LL;
		if (const auto did = keep.Look(); did != roomview::Keep::Nothing) {
			lastTake = now;
			markShown(now);
			cleared = did == roomview::Keep::Freed;
		} else if (tookOne.exchange(false)) {
			lastTake = now;
			markShown(now);
		}
		if (cleared && !wasReading) {
			printf("ptprovider: the compositor freed the ready frame: reading\n");
			fflush(stdout);
		}
		if (now - seenAt > 250000000LL) {
			seenAt = now;
			seen = roomview::Seen();
		}
		{
			// Taken for nobody (the headset put down, 2 frames a second): the idle round's pace, a frame every 1.5 s, as
			// when the room view is closed. 2026-12-21: drawing every camera frame for it was 14 % of a core; the first
			// frames after the put-on may be that old, placed in the room by their capture pose all the same.
			bool reading = now - lastTake < 1000000000LL && seen;
			shows = reading;
			int target[2] = {-1, -1};
			{ // both on their way: the next picture is the newest there is when one has landed
				std::unique_lock<std::mutex> l(flights);
				if (flying.size() >= RoomviewGpu::kJobs)
					landed.wait_for(l, std::chrono::milliseconds(33), [&] { return g_quit || flying.size() < RoomviewGpu::kJobs; });
				if (flying.size() >= RoomviewGpu::kJobs)
					continue;
			}
			canWrite = (reading || now - lastIdle >= 1500000000LL) && keep.Targets(slot, N, target);
			if (reading && !canWrite) {
				if (!stallSince)
					stallSince = now;
				else if (now - stallSince > 500000000LL && now - lastStallLog > 2000000000LL) {
					lastStallLog = now;
					char sts[72];
					int o = 0;
					for (int c = 0; c < 2; c++)
						for (int k = 0; k < N && o < 60; k++)
							o += snprintf(sts + o, sizeof(sts) - o, "%u%s", __atomic_load_n(Rec(c, k), __ATOMIC_ACQUIRE),
							              k == N - 1 && c == 0 ? " / " : "");
					printf("ptprovider: no record to write for %.1f s (states %s)\n", (now - stallSince) * 1e-9, sts);
					fflush(stdout);
				}
			} else
				stallSince = 0;
			if (canWrite) {
				slot[0] = target[0], slot[1] = target[1];
				idleRound = !reading;
			}
		}
		Flight flight;
		bool fresh = false;
		flight.captureS = now * 1e-9;
		if (canWrite && pattern) {
			fresh = true;
			for (int c = 0; c < 2; c++) {
				Img &im = img[c][slot[c]];
				if (pattern == 5)
					WriteYuv(im, [&](int x, int y) { return gridLuma[c][(size_t)y * kW + x]; },
					         [&](int x, int y) { return gridRed[c][(size_t)y * kW + x] != 0; });
				else if (pattern >= 3) { // the whole buffer filled with one RGBA value (3: 255,0,0,255; 4: 0,0,255,255)
					for (size_t o = 0; o + 4 <= im.len; o += 4)
						im.map[o] = pattern == 3 ? 255 : 0, im.map[o + 1] = 0, im.map[o + 2] = pattern == 3 ? 0 : 255,
						im.map[o + 3] = 255;
				} else if (pattern == 2) // 32 px checkerboard, the top left corner red, to check the layout
					WriteYuv(im, [](int x, int y) { return (uint8_t)(((x / 32 + y / 32) & 1) ? 235 : 40); },
					          [](int x, int y) { return x < 64 && y < 64; });
				else
					WriteYuv(im, [&](int x, int) { return (uint8_t)(x * 255 / kW + (now / 20000000)); },
					          [](int, int) { return false; });
			}
			lastFrame = now;
		} else if (canWrite && hdr) {
			uint32_t n = __atomic_load_n(&hdr->write_count, __ATOMIC_ACQUIRE);
			if (n && n != last) {
				// the newest frame set of its kind since the last one
				uint32_t si = (n - 1) % hdr->slot_count;
				for (uint32_t k = n; k != n - std::min<uint32_t>(n - last, hdr->slot_count); k--) {
					const q1cam_ring_slot &c = hdr->slot[(k - 1) % hdr->slot_count];
					if (c.frame_type == kFrom[from_].type || c.frame_type == 0) {
						si = (k - 1) % hdr->slot_count;
						break;
					}
				}
				last = n;
				const q1cam_ring_slot &s = hdr->slot[si];
				uint32_t seq0 = __atomic_load_n(&s.seq, __ATOMIC_ACQUIRE);
				flight.times.Came(s.arrival_mono_ns, now);
				if (!(seq0 & 1) && (s.frame_type == kFrom[from_].type || s.frame_type == 0)) {
					const uint8_t *base = (const uint8_t *)hdr + hdr->header_size + (size_t)si * hdr->slot_bytes;
					auto camImage = [&](int id, int &stride) -> const uint8_t * {
						for (uint32_t ci = 0; ci < s.ncams && ci < Q1CAM_MAX_CAMS; ci++) {
							const q1cam_ring_cam &rc = s.cam[ci];
							if (rc.present && (int)rc.cam_id == id && rc.width == (uint32_t)kW && rc.height == (uint32_t)kH) {
								stride = (int)rc.stride;
								return base + rc.offset;
							}
						}
						return nullptr;
					};
					const uint8_t *cam[4];
					int stride[4] = {};
					for (int i = 0; i < 4; i++) {
						cam[i] = camImage(i, stride[i]);
						if (stride[i] != kW)
							cam[i] = nullptr;
					}
					const int64_t cap0 = s.capture_mono_ns ? s.capture_mono_ns : s.arrival_mono_ns;
					// The pictures, copied before anything that waits, and looked at again right after: the ring has 4 slots, so this one is
					// written anew 4 frame sets later. Until 2026-12-25 the second look came after the wait for the GPU: with it full, a
					// picture that took longer than that was thrown away, drawn, and the next one was as late.
					gpu.Load(cam, nextJob);
					if (cam[0] && cam[2] && !from_) { // (there is little to compare in the dark ones)
						across.Follow(cam[0], cam[2]);
						for (int c = 0; c < 2; c++)
							if (cam[c * 2 + 1])
								topOf[c].Follow(cam[c * 2], cam[c * 2 + 1]);
					}
					__atomic_thread_fence(__ATOMIC_ACQUIRE);
					const bool whole = __atomic_load_n(&s.seq, __ATOMIC_ACQUIRE) == seq0;
					lateness.torn += !whole;
					// This frame set's head pose at its capture (it places the camera in raw space, +48: vrcompositor reprojects the frame from
					// there to the head pose it displays with), from driver_quest1, which asks Monado for it: SteamVR's own HMD pose is predicted
					// to the display time and made the view jump. Without it, there is no picture: the last one stays, reprojected.
					// Neither it nor the depth is waited for past the time of the next frame set (33 ms after this one, or 40).
					const int64_t arrived = s.arrival_mono_ns ? s.arrival_mono_ns : now;
					haveHead = whole && cap0 && CapturePose(cap0, head, std::max(now + 15000000, arrived + 26000000));
					lateness.noPose += whole && !haveHead;
					flight.times.Did(Late::Pose);
					if (now - eyesAt > 1000000000LL) { // where the eyes are (the IPD slider moves)
						eyesAt = now;
						for (int c = 0; c < 2; c++) {
							const HmdMatrix34_t e = VRSystem()->GetEyeToHeadTransform(c ? Eye_Right : Eye_Left);
							for (int k = 0; k < 3; k++)
								eye[c].pos[k] = e.m[k][3];
							calib[c] = EyeCamera(cal[0].f, eye[c].pos);
						}
					}
					if (haveHead && cam[0] && cam[2]) {
						const bool known = depth.Read(cap0, from_ ? now : arrived + 26000000); // (never of the dark ones: the last there is)
						flight.times.Did(Late::Depth);
						const uint16_t *vertex[4];
						for (int i = 0; i < 4; i++)
							vertex[i] = known ? depth.v.vertex[i] : fixed.data();
						for (int c = 0; c < 2; c++) { // each eye as bright as its own bottom camera
							const double other = from_ ? 1 : c ? 1 / across.gain : across.gain, top[2] = {from_ ? 1 : topOf[0].gain, from_ ? 1 : topOf[1].gain};
							eye[c].gain[c * 2] = 1, eye[c].gain[c * 2 + 1] = (float)top[c];
							eye[c].gain[2 - c * 2] = (float)other, eye[c].gain[3 - c * 2] = (float)(other * top[1 - c]);
						}
						const int target[2] = {img[0][slot[0]].target, img[1][slot[1]].target};
						// the head's turn since the last pictures (the surface is kept around the head, camera_surface.h): last^T now
						float turn[9];
						for (int i = 0; i < 3; i++)
							for (int j = 0; j < 3; j++)
								turn[i * 3 + j] = lastHead.m[0][i] * head.m[0][j] + lastHead.m[1][i] * head.m[1][j] + lastHead.m[2][i] * head.m[2][j];
						const bool turned = haveLastHead;
						lastHead = head, haveLastHead = true;
						// a depth made from earlier pictures (the driver is late), turned into these ones' head frame: now^T then
						HmdMatrix34_t then;
						float from[9];
						const bool late = known && depth.v.capture_mono_ns != cap0 && CapturePose(depth.v.capture_mono_ns, then); // (it is there, or long gone)
						for (int i = 0; i < 3 && late; i++)
							for (int j = 0; j < 3; j++)
								from[i * 3 + j] = head.m[0][i] * then.m[0][j] + head.m[1][i] * then.m[1][j] + head.m[2][i] * then.m[2][j];
						if (!gpu.Submit(cam, vertex, eye, target, turned ? turn : nullptr, late ? from : nullptr, nextJob)) {
							fprintf(stderr, "ptprovider: the GPU failed (%s): starting over\n", gpu.Why());
							g_quit = 1; // FollowRoomView too: joined below, before the room view is turned off
							break;
						}
						flight.times.Did(Late::Ours);
						fresh = true;
						lastFrame = now;
						flight.job = nextJob, nextJob = (nextJob + 1) % RoomviewGpu::kJobs;
						flight.captureS = cap0 * 1e-9;
					}
				}
			}
		}
		if (fresh) {
			if (idleRound)
				lastIdle = now;
			if (flight.job < 0) { // test patterns
				TrackedDevicePose_t hp = {};
				VRSystem()->GetDeviceToAbsoluteTrackingPose(TrackingUniverseRawAndUncalibrated, 0, &hp, 1);
				head = hp.bPoseIsValid ? hp.mDeviceToAbsoluteTracking : HmdMatrix34_t{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
			}
			flight.head = head, flight.idle = idleRound || pattern;
			for (int c = 0; c < 2; c++) {
				flight.calib[c] = calib[c];
				flight.slot[c] = slot[c];
				slot[c] = (slot[c] + 1) % N;
			}
			if (flight.job < 0) {
				publish(flight);
			} else {
				{
					std::lock_guard<std::mutex> l(flights);
					flying.push_back(flight);
				}
				left.notify_one();
			}
		} else if (canWrite) {
			keep.Release(slot);
		}
		// no frame for 2 s: disable so that the compositor does not wait for frames (the cameras stopped: until then the last picture stays)
		if (std::lock_guard<std::mutex> l(flights); b[4] && flying.empty() && now - lastFrame > 2000000000LL) {
			enabled = false;
			b[4] = 0;
			roomview::Pause(st);
			printf("ptprovider: no frames for 2 s, paused\n");
			fflush(stdout);
		}
		if (dump && now - lastDump > 1000000000LL) {
			lastDump = now;
			int cnt[3] = {0, 0, 0};
			for (int c = 0; c < 2; c++)
				for (int k = 0; k < N; k++)
					cnt[std::min<uint32_t>(2, *(uint32_t *)(b + kRec0 + c * kCamStride + k * kRecStride))]++;
			TrackedDevicePose_t hp = {};
			VRSystem()->GetDeviceToAbsoluteTrackingPose(TrackingUniverseRawAndUncalibrated, 0, &hp, 1);
			printf("ptprovider: records free %d ready %d taken %d, enabled %d, head (raw) %.2f %.2f %.2f%s\n", cnt[0], cnt[1],
			       cnt[2], b[4], hp.mDeviceToAbsoluteTracking.m[0][3], hp.mDeviceToAbsoluteTracking.m[1][3],
			       hp.mDeviceToAbsoluteTracking.m[2][3], hp.bPoseIsValid ? "" : " (invalid)");
			fflush(stdout);
		}
		next += period;
		int64_t wait = next - NowNs();
		if (hdr && !pattern && canWrite) {
			// wake as soon as the producer completes a frame set (its futex word), at the latest after a period
			if (__atomic_load_n(&hdr->write_count, __ATOMIC_ACQUIRE) == last) {
				timespec ts = {0, (long)std::clamp<int64_t>(wait, 1000000, period)};
				syscall(SYS_futex, (void *)&hdr->write_count, FUTEX_WAIT, last, &ts, nullptr, 0);
			}
			next = NowNs();
		} else if (wait > 0)
			usleep((useconds_t)(wait / 1000));
		else
			next = NowNs();
	}
	{
		std::lock_guard<std::mutex> l(flights);
		g_quit = 1; // (under the lock: the publisher is not between its look and its sleep)
	}
	left.notify_one();
	publisher.join();
	follow.join();
	again.join();
	b[4] = 0; // never leave the roomview enabled without a provider
	roomview::Hide(st);
	b[0x40] = 0;
	for (int c = 0; c < 2; c++)
		for (int k = 0; k < N; k++)
			*(uint32_t *)(b + kRec0 + c * kCamStride + k * kRecStride) = 0;
	VR_Shutdown();
	return 0;
}
