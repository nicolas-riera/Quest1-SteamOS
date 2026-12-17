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
// Env: PT_BLOCK (0|1, default 0), PT_N (records per camera, default 4), PT_HZ (default 30), PT_PATTERN=1|2 (synthetic
// gradient or checkerboard instead of camera frames), PT_DUMP=1 (log record states once a second), PT_RING (ring path).
// No frame content is logged or stored.
#include <openvr.h>

#include <dirent.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <fcntl.h>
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

#include <arm_neon.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../steamvr-quest1/q1json.h"
#include "../steamvr-quest1/fast_atan2.h"
#include "../steamvr-quest1/quest1_camera_ring.h"
#include "roomview_steamvr.h"

using namespace vr;

static const size_t kStateSize = 0x6200;
static const size_t kBlock[2] = {0x14, 0x20e8};
static const size_t kRecStride = 0x104, kCamStride = 0x1040, kRec0 = 0x44, kSpline = 0x20c4;
static const int kW = 640, kH = 480; // camera image size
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
	double kb[4] = {0.29, 0, -0.15, 0.09}; // the four coefficients the roomview shader takes, fitted to all six (FitKB)
	double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

//! The roomview shader's fisheye model is Kannala-Brandt with four radial terms (theta^3..theta^9); Meta's Fisheye62 has six
//! (to theta^13). Dropping the last two is not small off-axis: 16 px at 60 deg and 82 px at 70 deg on camera 0 (5 and 27 on
//! camera 2), and the bottom cameras look 40 deg down, so the view ahead and above sits there: one eye's image was lower than
//! the other's. Least-squares fit of the four over theta in [0, 1.4] instead (under 0.4 px).
static void FitKB(const double k[6], double kb[4])
{
	double ata[4][5] = {};
	for (int n = 0; n <= 400; n++) {
		const double th = 1.4 * n / 400, t2 = th * th;
		double full = 0, p = th, a[4];
		for (int i = 0; i < 6; i++) {
			p *= t2;
			full += k[i] * p;
			if (i < 4)
				a[i] = p;
		}
		for (int r = 0; r < 4; r++) {
			for (int c = 0; c < 4; c++)
				ata[r][c] += a[r] * a[c];
			ata[r][4] += a[r] * full;
		}
	}
	for (int c = 0; c < 4; c++) { // Gauss-Jordan, partial pivoting
		int piv = c;
		for (int r = c + 1; r < 4; r++)
			if (fabs(ata[r][c]) > fabs(ata[piv][c]))
				piv = r;
		for (int j = 0; j < 5; j++)
			std::swap(ata[c][j], ata[piv][j]);
		for (int r = 0; r < 4; r++)
			if (r != c) {
				const double m = ata[r][c] / ata[c][c];
				for (int j = c; j < 5; j++)
					ata[r][j] -= m * ata[c][j];
			}
	}
	for (int i = 0; i < 4; i++)
		kb[i] = ata[i][4] / ata[i][i];
}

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
			FitKB(c.k, c.kb);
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
 * The composite camera. vrcompositor's roomview takes one camera image per eye, and the bottom cameras look ~40 degrees
 * down: everything above their field of view (half of the view ahead, user 2026-11-08: "the whole top half stretched")
 * was the edge of their image, clamped and stretched. Meta covers it with the top cameras. So each eye gets a virtual
 * camera at its bottom camera's position, looking straight ahead (equidistant fisheye, f = kVirtF, ~140 x 104 degrees),
 * whose image is filled from the bottom and the top camera of that side through a table built once: each pixel's ray
 * meets the roomview's sphere (kSphereM, the driver's mesh radius) and that point is looked up in both cameras (bilinear),
 * blended over the band where both see it. The bottom camera's part does not depend on the depth (the virtual camera
 * sits at its centre); the top camera's does, through its ~6 cm offset. The top camera's gain follows the bottom one's
 * over the shared band (the two expose separately).
 */
static const double kSphereM = 3.0;
//! The rendered part of the virtual image: within these angles of straight ahead (the panels show ~50 degrees each way;
//! the rest is margin for the head's turn between capture and display). The other pixels stay black.
static const double kMaxAzDeg = 70, kMaxElDeg = 62;
//! Within these the panels show the pixel even with a still head (nose side, temple side, up and down; the nose side is
//! 42 degrees, the others ~48-50). Beyond, 40 % of the rendered pixels, they are made at half resolution (2026-12-17).
static const double kSeenNoseDeg = 46, kSeenSideDeg = 54, kSeenElDeg = 52;

static Calib VirtualCamera(const Calib &bottom)
{
	Calib v;
	v.ok = bottom.ok;
	// the bottom camera's own pixel density (its f): a finer virtual image only interpolates (266 px/rad was 1.4 times
	// the cameras' and covered 52 degrees up and down: the bottom of the view was the image's stretched edge)
	v.f = bottom.f, v.cx = (kW - 1) / 2.0, v.cy = (kH - 1) / 2.0;
	for (double &k : v.k)
		k = 0;
	v.kb[0] = 1e-6, v.kb[1] = v.kb[2] = v.kb[3] = 0; // equidistant; all four zero would make the shader a pinhole
	// DeviceFromCamera: OpenCV axes (x right, y down, z forward) = device (x, -y, -z), at the bottom camera's centre
	const double m[16] = {1, 0, 0, bottom.m[3], 0, -1, 0, bottom.m[7], 0, 0, -1, bottom.m[11], 0, 0, 0, 1};
	memcpy(v.m, m, sizeof(m));
	return v;
}

//! The frame image's RGBA8 pixel (R = Cr, G = Y', B = Cb, A) of a gray: neutral chroma, Y' in the green byte.
static const uint32_t kGrayBase = 0xff000000u | 128u << 16 | 128u;
static inline uint32_t GrayPixel(uint8_t y) { return kGrayBase | (uint32_t)y << 8; }

//! Bilinear samples of a raw camera image (stride kW), one per pixel, as separate arrays (what the NEON code loads
//! eight at a time): the 2x2's top-left pixel and the weights of the other three (the top left one's is 256 minus
//! them; the sum is 256, each 0..255).
struct Taps
{
	std::vector<uint32_t> off;
	std::vector<uint8_t> w[3]; // (x + 1, y), (x, y + 1), (x + 1, y + 1)
	size_t size() const { return off.size(); }
	void Push(uint32_t o, const uint8_t ww[3])
	{
		off.push_back(o), w[0].push_back(ww[0]), w[1].push_back(ww[1]), w[2].push_back(ww[2]);
	}
};
//! The same, packed: 4 bytes a pixel where Taps has 7, for the big tables (the loop waits on DRAM, and reading them was half
//! of its traffic, 2026-12-17). A 16-bit offset from its block's base (16 pixels of one run: a few raw rows apart), and the
//! fractions along x and y. Every run starts on a block, so a block's pixels are neighbours.
struct PackedTaps
{
	std::vector<uint32_t> base; // per 16 pixels
	std::vector<uint16_t> off;
	std::vector<uint8_t> fx, fy; // 0..255 of 256
	size_t size() const { return off.size(); }
	static size_t Aligned(size_t n) { return (n + 15) & ~(size_t)15; }
	//! Appends n taps of t, from index k on, as one run
	void PushRun(const Taps &t, size_t k, size_t n)
	{
		for (size_t i = 0; i < n; i += 16) {
			const size_t m = std::min<size_t>(16, n - i);
			const uint32_t lo = *std::min_element(t.off.begin() + k + i, t.off.begin() + k + i + m);
			base.push_back(lo);
			for (size_t j = 0; j < 16; j++) { // the padding repeats the last pixel
				const size_t q = k + i + std::min(j, m - 1);
				const int w1 = t.w[0][q], w2 = t.w[1][q], w3 = t.w[2][q]; // fx (1 - fy), (1 - fx) fy, fx fy
				off.push_back((uint16_t)(t.off[q] - lo));
				fx.push_back((uint8_t)std::min(255, w1 + w3)), fy.push_back((uint8_t)std::min(255, w2 + w3));
			}
		}
	}
};
//! One eye's composite as runs of the raster (no per-pixel branch, no output index in the tables): the pixels of a run
//! come from the bottom camera only, the top only, both, or none (black), and their taps are consumed in order from
//! the tables of that kind.
struct Run
{
	enum Kind : uint32_t { None, Bottom, Top, Both, Dyn, Far, Copy };
	uint32_t first, n;
	Kind kind;
	bool half = false; //!< the margin (kSeen*Deg): one sample for two pixels, and the row below is a Copy of this one
};
//! The nose side of an eye's image: its own cameras see it weakly (their image's edge: Run::Dyn, blended) or not at all
//! (Run::Far), the other side's cameras do, and where they see a point depends on its depth (they are ~11 cm away), so
//! their pixels are found per frame (OtherSide) on a lattice of the image every kLat pixels, through the depth the
//! roomview mesh has. Only the blended pixels have tables (the own cameras' samples and weight): 20 bytes a pixel for
//! all of them read 540 KB an eye per frame, and the loop waits on memory.
static const int kLat = 8, kLatW = kW / kLat + 1, kLatH = kH / kLat + 1;
struct DynTables
{
	Taps ownB, ownT;              //!< the own cameras' samples
	std::vector<uint8_t> ownShare; //!< the own top camera's share where both see (0..255)
	std::vector<uint8_t> wOwn;     //!< the own cameras' weight against the other side's, 0..255 (0 at their image's edge)
	size_t band = 0, far = 0;      //!< Dyn and Far pixels
	std::vector<uint32_t> lattice; //!< the lattice points the pixels need
	std::vector<float> dir;        //!< per lattice point (kLatW x kLatH): its ray, device frame
};
struct Composite
{
	std::vector<Run> runs;
	PackedTaps bottom, top;    //!< the pixels from one camera
	PackedTaps bothB, bothT;   //!< the blended ones: the bottom camera's samples, the top camera's
	std::vector<uint8_t> wTop; //!< and the top camera's share of each, 1..255 of 256
	size_t empty = 0;          //!< pixels in the window that no camera sees (black)
	DynTables dyn;
};

//! A tap's value, 0..255.
static inline int Sample(const uint8_t *img, const Taps &t, size_t i)
{
	const uint8_t *p = img + t.off[i];
	int p0 = p[0]; // p0 * (256 - w1 - w2 - w3) + p1 * w1 + ... with three multiplies
	return (p0 * 256 + t.w[0][i] * (p[1] - p0) + t.w[1][i] * (p[kW] - p0) + t.w[2][i] * (p[kW + 1] - p0) + 128) >> 8;
}

/*
 * The composite camera. vrcompositor's roomview takes one camera image per eye, and the bottom cameras look ~40 degrees
 * down: everything above their field of view (half of the view ahead, user 2026-11-08: "the whole top half stretched")
 * was the edge of their image, clamped and stretched. Meta covers it with the top cameras. So each eye gets a virtual
 * camera at its bottom camera's position, looking straight ahead (equidistant fisheye, the bottom camera's f), whose image
 * is filled from the bottom and the top camera of that side through tables built once: each pixel's ray meets the
 * roomview's sphere (kSphereM, the driver's mesh radius) and that point is looked up in both cameras (bilinear), blended
 * over the band where both see it. The bottom camera's part does not depend on the depth (the virtual camera sits at its
 * centre); the top camera's does, through its ~6 cm offset. The top camera's gain follows the bottom one's over the shared
 * band (the two expose separately). Cost (composite_bench, big core): 8.6 ms an eye with one table entry per pixel and
 * a branch per pixel at f = 266, 2026-11-08 morning; 2.7 ms (2026-11-16, 1.9 ms best case) with the three lists and a
 * scalar render; then 2.0 ms (1.5 best case) as below: runs of the raster in place of an output index per tap, 7-byte
 * taps in separate arrays, NEON for the weighting and the sRGB lookup, straight into the shared image (no copy), and
 * prefetches, because the loop waits on DRAM (IPC 0.4-0.5), not on arithmetic. See docs/passthrough.md.
 */
static Composite BuildComposite(const Calib &v, const Calib cam[2], const Calib *other = nullptr, bool leftEye = true)
{
	Composite out;
	const double feather = 40; // px from a camera's image edge over which its weight rises
	const double deg = 180 / M_PI;
	std::vector<uint32_t> dynPos; // the nose side's pixels
	Taps bottom, top, bothB, bothT; // packed at the end
	std::vector<uint8_t> wTops;
	// whether a camera sees the point p (device frame), and its edge weight there
	auto sees = [&](const Calib &k, const double p[3], double *w) {
		double q[3] = {p[0] - k.m[3], p[1] - k.m[7], p[2] - k.m[11]}, dcam[3], px, py;
		for (int i = 0; i < 3; i++)
			dcam[i] = k.m[i] * q[0] + k.m[4 + i] * q[1] + k.m[8 + i] * q[2];
		if (dcam[2] <= 0 || !Project62(k, dcam, px, py))
			return false;
		double sx = px - 0.5, sy = py - 0.5;
		if (sx < 0 || sy < 0 || sx >= kW - 1 || sy >= kH - 1)
			return false;
		if (w)
			*w = std::min(1.0, std::min({sx, sy, kW - 1 - sx, kH - 1 - sy}) / feather);
		return true;
	};
	// beyond what the panels show with a still head
	auto margin = [&](int x, int y) {
		const double u = (x - v.cx) / v.f, w = (y - v.cy) / v.f, th = sqrt(u * u + w * w), q = th > 1e-9 ? sin(th) / th : 1;
		const double dc[3] = {q * u, q * w, cos(th)};
		double d[3];
		for (int r = 0; r < 3; r++)
			d[r] = v.m[r * 4] * dc[0] + v.m[r * 4 + 1] * dc[1] + v.m[r * 4 + 2] * dc[2];
		const double az = atan2(d[0], -d[2]) * deg * (leftEye ? 1 : -1), el = asin(std::max(-1.0, std::min(1.0, d[1]))) * deg;
		return az > kSeenNoseDeg || az < -kSeenSideDeg || fabs(el) > kSeenElDeg;
	};
	auto pixel = [&](int x, int y, bool push) -> Run::Kind {
		double u = (x - v.cx) / v.f, w = (y - v.cy) / v.f, th = sqrt(u * u + w * w);
		double dc[3] = {th > 1e-9 ? sin(th) * u / th : 0, th > 1e-9 ? sin(th) * w / th : 0, cos(th)};
		double d[3], o[3] = {v.m[3], v.m[7], v.m[11]};
		for (int r = 0; r < 3; r++)
			d[r] = v.m[r * 4] * dc[0] + v.m[r * 4 + 1] * dc[1] + v.m[r * 4 + 2] * dc[2];
		if (fabs(atan2(d[0], -d[2])) * deg > kMaxAzDeg || fabs(asin(std::max(-1.0, std::min(1.0, d[1])))) * deg > kMaxElDeg ||
		    th > M_PI / 2)
			return Run::None; // never on the panels: stays black
		// |o + s d| = R, s > 0
		double bb = o[0] * d[0] + o[1] * d[1] + o[2] * d[2], cc = o[0] * o[0] + o[1] * o[1] + o[2] * o[2] - kSphereM * kSphereM;
		double sdist = -bb + sqrt(std::max(0.0, bb * bb - cc));
		double P[3] = {o[0] + sdist * d[0], o[1] + sdist * d[1], o[2] + sdist * d[2]};
		uint32_t tOff[2] = {0, 0};
		uint8_t tw[2][3] = {{0, 0, 0}, {0, 0, 0}};
		bool have[2] = {false, false};
		double wgt[2] = {0, 0};
		for (int c = 0; c < 2; c++) {
			const Calib &k = cam[c];
			double q[3] = {P[0] - k.m[3], P[1] - k.m[7], P[2] - k.m[11]}, dcam[3], px, py;
			for (int i = 0; i < 3; i++) // DeviceFromCamera^T
				dcam[i] = k.m[i] * q[0] + k.m[4 + i] * q[1] + k.m[8 + i] * q[2];
			if (dcam[2] <= 0 || !Project62(k, dcam, px, py))
				continue;
			double sx = px - 0.5, sy = py - 0.5; // pixel centres at integers
			if (sx < 0 || sy < 0 || sx >= kW - 1 || sy >= kH - 1)
				continue;
			int ix = (int)sx, iy = (int)sy;
			double fx = sx - ix, fy = sy - iy;
			int w1 = (int)std::lround(fx * (1 - fy) * 256), w2 = (int)std::lround((1 - fx) * fy * 256),
			    w3 = (int)std::lround(fx * fy * 256);
			w3 = std::max(0, std::min(w3, 256 - w1 - w2)); // the roundings may sum past 256
			if (w1 == 256 || w2 == 256 || w3 == 256) { // all of it on one pixel, and the weights are bytes (256 wrapped to 0,
				// a black pixel, in the first version): move the 2x2 onto that pixel, if its other three are still in the
				// image, else 255 on it and 1 on the corner (a 1 LSB difference at most)
				const int mx = w1 == 256 || w3 == 256, my = w2 == 256 || w3 == 256;
				if ((iy + my) * kW + ix + mx + kW + 1 < kW * kH)
					ix += mx, iy += my, w1 = w2 = w3 = 0;
				else
					w1 = w1 == 256 ? 255 : 0, w2 = w2 == 256 ? 255 : 0, w3 = w3 == 256 ? 255 : 0;
			}
			tOff[c] = (uint32_t)(iy * kW + ix);
			tw[c][0] = (uint8_t)w1, tw[c][1] = (uint8_t)w2, tw[c][2] = (uint8_t)w3;
			have[c] = true;
			wgt[c] = std::min(1.0, std::min({sx, sy, kW - 1 - sx, kH - 1 - sy}) / feather);
		}
		// the nose side (beyond 25 degrees towards the other eye), where the own cameras' weight is under 1 and both of the
		// other side's cameras' views are around at 0.5 m and at the sphere: per frame, through the depth (Run::Dyn)
		const double wOwn = std::max(have[0] ? wgt[0] : 0.0, have[1] ? wgt[1] : 0.0);
		const double az = atan2(d[0], -d[2]) * deg;
		// (up to 64 degrees: the panels show 42 degrees on the nose side, plus the head's turn between capture and display,
		// ~16 degrees at 200 degrees a second over the ~80 ms a frame can be shown for)
		// The seam: the other side takes over where the own weight falls under a half (its last 20 px), as 2 x the own weight
		// so the blend is continuous; over the whole 40 px it was half the cost of this part for no visible use, the own
		// cameras seeing well there (2026-12-01)
		if (other && wOwn < 0.5 && (leftEye ? az > 25 && az < 64 : az < -25 && az > -64)) {
			bool otherSees = false;
			for (double rr : {0.5, kSphereM}) {
				const double Q[3] = {o[0] + rr * d[0], o[1] + rr * d[1], o[2] + rr * d[2]};
				otherSees = otherSees || sees(other[0], Q, nullptr) || sees(other[1], Q, nullptr);
			}
			if (otherSees) {
				if (!push)
					return Run::Dyn;
				DynTables &t = out.dyn;
				dynPos.push_back((uint32_t)(y * kW + x));
				if (!have[0] && !have[1])
					return t.far++, Run::Far;
				t.band++;
				const uint8_t z[3] = {0, 0, 0};
				t.ownB.Push(have[0] ? tOff[0] : 0, have[0] ? tw[0] : z); // not seen: any pixel, its share is 0
				t.ownT.Push(have[1] ? tOff[1] : 0, have[1] ? tw[1] : z);
				int share = have[0] && have[1] ? (int)std::lround(255 * wgt[1] * (1 - wgt[0]) / std::max(1e-6, wgt[1] * (1 - wgt[0]) + wgt[0]))
				                               : have[1] ? 255 : 0;
				t.ownShare.push_back((uint8_t)share);
				t.wOwn.push_back((uint8_t)std::lround(255 * std::min(1.0, 2 * wOwn)));
				return Run::Dyn;
			}
		}
		if (!push)
			return have[0] || have[1] ? Run::Both : Run::None;
		if (have[0] && have[1]) {
			int wTop = (int)std::lround(256 * wgt[1] * (1 - wgt[0]) / std::max(1e-6, wgt[1] * (1 - wgt[0]) + wgt[0]));
				if (wTop <= 0)
				return bottom.Push(tOff[0], tw[0]), Run::Bottom;
			if (wTop >= 256)
				return top.Push(tOff[1], tw[1]), Run::Top;
			bothB.Push(tOff[0], tw[0]), bothT.Push(tOff[1], tw[1]), wTops.push_back((uint8_t)wTop);
			return Run::Both;
		}
		if (have[0])
			return bottom.Push(tOff[0], tw[0]), Run::Bottom;
		if (have[1])
			return top.Push(tOff[1], tw[1]), Run::Top;
		out.empty++;
		return Run::None;
	};
	for (int y = 0; y < kH; y++) {
		Run::Kind above = Run::None; // of the last even pixel of a half-resolution part
		for (int x = 0; x < kW; x++) {
			const int ex = x & ~1, ey = y & ~1; // the pixel that stands for the four
			bool half = margin(ex, ey);
			Run::Kind k;
			if (half) {
				k = pixel(ex, ey, false);
				half = k == Run::Both;
			}
			if (!half)
				k = pixel(x, y, true);
			else if (y & 1)
				k = Run::Copy;
			else
				k = above = x & 1 ? above : pixel(x, y, true);
			if (out.runs.empty() || out.runs.back().kind != k || out.runs.back().half != half || x == 0)
				out.runs.push_back({(uint32_t)(y * kW + x), 0, k, half});
			out.runs.back().n++;
		}
	}
	size_t kb = 0, kt = 0, kw = 0;
	for (const Run &r : out.runs) {
		const size_t m = r.half ? r.n / 2 : r.n;
		if (r.kind == Run::Bottom)
			out.bottom.PushRun(bottom, kb, m), kb += m;
		else if (r.kind == Run::Top)
			out.top.PushRun(top, kt, m), kt += m;
		else if (r.kind == Run::Both) {
			out.bothB.PushRun(bothB, kw, m), out.bothT.PushRun(bothT, kw, m);
			out.wTop.insert(out.wTop.end(), wTops.begin() + kw, wTops.begin() + kw + m);
			out.wTop.resize(out.bothB.size(), 128), kw += m;
		}
	}
	// the lattice points the Dyn pixels interpolate between, and their rays
	DynTables &t = out.dyn;
	for (int i = 0; i < 8; i++) { // DynRun reads eight at a time
		const uint8_t z[3] = {0, 0, 0};
		t.ownB.Push(0, z), t.ownT.Push(0, z), t.ownShare.push_back(0), t.wOwn.push_back(0);
	}
	t.dir.assign((size_t)kLatW * kLatH * 3, 0);
	std::vector<uint8_t> need((size_t)kLatW * kLatH, 0);
	for (uint32_t p : dynPos) {
		const int lx = (int)(p % kW) / kLat, ly = (int)(p / kW) / kLat;
		need[ly * kLatW + lx] = need[ly * kLatW + lx + 1] = need[(ly + 1) * kLatW + lx] = need[(ly + 1) * kLatW + lx + 1] = 1;
	}
	for (int ly = 0; ly < kLatH; ly++)
		for (int lx = 0; lx < kLatW; lx++) {
			const double u = (lx * kLat - v.cx) / v.f, w = (ly * kLat - v.cy) / v.f, th = sqrt(u * u + w * w);
			const double dc[3] = {th > 1e-9 ? sin(th) * u / th : 0, th > 1e-9 ? sin(th) * w / th : 0, cos(th)};
			for (int r = 0; r < 3; r++)
				t.dir[(ly * kLatW + lx) * 3 + r] = (float)(v.m[r * 4] * dc[0] + v.m[r * 4 + 1] * dc[1] + v.m[r * 4 + 2] * dc[2]);
			if (need[ly * kLatW + lx])
				t.lattice.push_back((uint32_t)(ly * kLatW + lx));
		}
	return out;
	}

#define Q1_INLINE __attribute__((always_inline))

//! Eight samples at once: the four pixels of each 2x2 come in as two 16-bit loads straight into vector lanes, the
//! weighting is 16-bit arithmetic (the sum is below 65536, so the wrap-around of the negative differences cancels).
static inline Q1_INLINE uint8x8_t Sample8(const uint8_t *img, const Taps &t, size_t i)
{
	const uint32_t *off = t.off.data() + i;
	// DRAM is the bottleneck (the tables and the camera frame are not in cache), so fetch ahead: the tables 256 bytes on,
	// and the camera pixels of the taps 32 and 39 on (the 2x2s of a row are neighbours: two lines of each row)
	__builtin_prefetch(off + 64);
	__builtin_prefetch(&t.w[0][i] + 128), __builtin_prefetch(&t.w[1][i] + 128), __builtin_prefetch(&t.w[2][i] + 128);
	if (i + 40 <= t.off.size())
		for (int k = 32; k < 40; k += 7)
			__builtin_prefetch(img + off[k]), __builtin_prefetch(img + off[k] + kW);
	// four short chains of lane loads (one long chain would serialise them): rows y and y + 1, pixels 0-3 and 4-7
	uint16x4_t a0 = vdup_n_u16(0), a1 = a0, b0 = a0, b1 = a0;
#define Q1_GATHER(A, B, L, K) \
	{ \
		const uint8_t *p = img + off[K]; \
		A = vld1_lane_u16((const uint16_t *)p, A, L); \
		B = vld1_lane_u16((const uint16_t *)(p + kW), B, L); \
	}
	Q1_GATHER(a0, b0, 0, 0) Q1_GATHER(a1, b1, 0, 4) Q1_GATHER(a0, b0, 1, 1) Q1_GATHER(a1, b1, 1, 5)
	Q1_GATHER(a0, b0, 2, 2) Q1_GATHER(a1, b1, 2, 6) Q1_GATHER(a0, b0, 3, 3) Q1_GATHER(a1, b1, 3, 7)
#undef Q1_GATHER
	uint16x8_t a = vcombine_u16(a0, a1), b = vcombine_u16(b0, b1);
	uint8x8_t p0 = vmovn_u16(a), p1 = vshrn_n_u16(a, 8), p2 = vmovn_u16(b), p3 = vshrn_n_u16(b, 8);
	uint16x8_t acc = vaddq_u16(vshll_n_u8(p0, 8), vdupq_n_u16(128));
	acc = vmlaq_u16(acc, vsubl_u8(p1, p0), vmovl_u8(vld1_u8(&t.w[0][i])));
	acc = vmlaq_u16(acc, vsubl_u8(p2, p0), vmovl_u8(vld1_u8(&t.w[1][i])));
	acc = vmlaq_u16(acc, vsubl_u8(p3, p0), vmovl_u8(vld1_u8(&t.w[2][i])));
	return vshrn_n_u16(acc, 8);
}

//! Eight packed samples from entry i (a multiple of 8): across, rounded to a byte, then down (1 gray level at most from
//! the exact value).
static inline Q1_INLINE uint8x8_t Sample8(const uint8_t *img, const PackedTaps &t, size_t i)
{
	const uint16_t *off = t.off.data() + i;
	const uint8_t *from = img + t.base[i >> 4];
	__builtin_prefetch(off + 128), __builtin_prefetch(&t.fx[i] + 128), __builtin_prefetch(&t.fy[i] + 128);
	if (i + 48 <= t.off.size()) {
		const uint8_t *next = img + t.base[(i + 32) >> 4];
		for (int k = 32; k < 40; k += 7)
			__builtin_prefetch(next + off[k]), __builtin_prefetch(next + off[k] + kW);
	}
	uint16x4_t a0 = vdup_n_u16(0), a1 = a0, b0 = a0, b1 = a0;
#define Q1_GATHER(A, B, L, K) \
	{ \
		const uint8_t *p = from + off[K]; \
		A = vld1_lane_u16((const uint16_t *)p, A, L); \
		B = vld1_lane_u16((const uint16_t *)(p + kW), B, L); \
	}
	Q1_GATHER(a0, b0, 0, 0) Q1_GATHER(a1, b1, 0, 4) Q1_GATHER(a0, b0, 1, 1) Q1_GATHER(a1, b1, 1, 5)
	Q1_GATHER(a0, b0, 2, 2) Q1_GATHER(a1, b1, 2, 6) Q1_GATHER(a0, b0, 3, 3) Q1_GATHER(a1, b1, 3, 7)
#undef Q1_GATHER
	const uint16x8_t a = vcombine_u16(a0, a1), b = vcombine_u16(b0, b1);
	const uint8x8_t x = vld1_u8(&t.fx[i]), y = vld1_u8(&t.fy[i]);
	// p + (q - p) f / 256: p * 256 + (q - p) * f, 16 bits (the wrap-around of a negative difference cancels)
	const uint8x8_t pa = vmovn_u16(a), qa = vshrn_n_u16(a, 8), pb = vmovn_u16(b), qb = vshrn_n_u16(b, 8);
	const uint8x8_t up = vrshrn_n_u16(vmlsl_u8(vmlal_u8(vshll_n_u8(pa, 8), qa, x), pa, x), 8);
	const uint8x8_t dn = vrshrn_n_u16(vmlsl_u8(vmlal_u8(vshll_n_u8(pb, 8), qb, x), pb, x), 8);
	return vrshrn_n_u16(vmlsl_u8(vmlal_u8(vshll_n_u8(up, 8), dn, y), up, y), 8);
}

//! min(255, v * gain >> 8) for eight values (gain up to 1024).
static inline Q1_INLINE uint8x8_t Gain8(uint8x8_t v, int gain)
{
	uint16x8_t w = vmovl_u8(v);
	return vqmovn_u16(vcombine_u16(vshrn_n_u32(vmull_n_u16(vget_low_u16(w), (uint16_t)gain), 8),
	                               vshrn_n_u32(vmull_n_u16(vget_high_u16(w), (uint16_t)gain), 8)));
}

//! The sensor value -> Y' table in 16 registers (tbl looks up 64 entries, tbx the next ones).
struct SrgbTable
{
	uint8x16x4_t t[4];
	explicit SrgbTable(const uint8_t y[256])
	{
		for (int k = 0; k < 4; k++)
			t[k] = vld1q_u8_x4(y + 64 * k);
	}
	inline uint8x16_t operator()(uint8x16_t v) const
	{
		uint8x16_t r = vqtbl4q_u8(t[0], v);
		r = vqtbx4q_u8(r, t[1], vsubq_u8(v, vdupq_n_u8(64)));
		r = vqtbx4q_u8(r, t[2], vsubq_u8(v, vdupq_n_u8(128)));
		return vqtbx4q_u8(r, t[3], vsubq_u8(v, vdupq_n_u8(192)));
	}
};
//! Sixteen gray pixels from their Y' (B, G, R, A bytes interleaved by one store).
static inline void Store16(uint32_t *o, uint8x16_t y)
{
	uint8x16x4_t px = {{vdupq_n_u8(kGrayBase & 255), y, vdupq_n_u8(kGrayBase >> 16 & 255), vdupq_n_u8(kGrayBase >> 24)}};
	vst4q_u8((uint8_t *)o, px);
}
static inline void Store8(uint32_t *o, uint8x8_t y)
{
	uint8x8x4_t px = {{vdup_n_u8(kGrayBase & 255), y, vdup_n_u8(kGrayBase >> 16 & 255), vdup_n_u8(kGrayBase >> 24)}};
	vst4_u8((uint8_t *)o, px);
}

//! The depth grid driver_quest1 made the roomview mesh from (quest1_camera_ring.h, q1cam_depth_grid), copied out under
//! its sequence lock. ok false: none, or older than a second (the mesh is then the fixed sphere, or about to be).
struct DepthView
{
	bool ok = false;
	q1cam_depth_grid g;
	bool Read(int64_t nowNs)
	{
		static const q1cam_depth_grid *shm = nullptr;
		ok = false;
		if (!shm) {
			int fd = open(Q1CAM_DEPTH_PATH, O_RDONLY | O_CLOEXEC);
			if (fd < 0)
				return false;
			struct stat st;
			void *m = !fstat(fd, &st) && (size_t)st.st_size >= sizeof(q1cam_depth_grid)
			              ? mmap(nullptr, sizeof(q1cam_depth_grid), PROT_READ, MAP_SHARED, fd, 0)
			              : MAP_FAILED;
			close(fd);
			if (m == MAP_FAILED)
				return false;
			shm = (const q1cam_depth_grid *)m;
		}
		for (int tries = 0; tries < 4; tries++) {
			const uint32_t s0 = __atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE);
			if (s0 & 1)
				continue;
			memcpy(&g, (const void *)shm, offsetof(q1cam_depth_grid, depth_m));
			const bool good = g.magic == Q1CAM_DEPTH_MAGIC && g.valid && g.cols > 1 && g.rows > 1 && g.cols * g.rows <= Q1CAM_DEPTH_MAX_CELLS;
			if (good)
				memcpy(g.depth_m, (const void *)shm->depth_m, (size_t)g.cols * g.rows * sizeof(float));
			__atomic_thread_fence(__ATOMIC_ACQUIRE);
			if (__atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE) != s0)
				continue;
			ok = good && nowNs - g.capture_mono_ns < 1000000000LL;
			return ok;
		}
		return false;
	}
	//! The mesh's distance from the head along a unit direction of the grid's head frame (camera.cpp UpdateDepth: the
	//! grid, fading to the default radius over its last fade_deg)
	double At(const double d[3]) const
	{
		const double deff = ok ? g.default_m : kSphereM;
		if (!ok || d[2] >= 0)
			return deff;
		// float: this runs ~2000 times a frame, and the double versions were a third of the lattice's time
		const float deg = (float)(180 / M_PI), x = (float)d[0], y = (float)d[1], z = (float)d[2];
		const float az = FastAtan2(x, -z) * deg, el = FastAtan2(y, sqrtf(x * x + z * z)) * deg;
		const float edge = std::min({az - g.az_min_deg, g.az_max_deg - az, el - g.el_min_deg, g.el_max_deg - el});
		if (edge <= 0)
			return deff;
		const float gx = (float)((az - g.az_min_deg) / (g.az_max_deg - g.az_min_deg) * g.cols - 0.5);
		const float gy = (float)((g.el_max_deg - el) / (g.el_max_deg - g.el_min_deg) * g.rows - 0.5);
		const double dd = q1cam_depth_at(g.depth_m, (int)g.cols, (int)g.rows, gx, gy);
		return deff + (dd - deff) * std::min(1.0, edge / std::max(1e-3, (double)g.fade_deg));
	}
};

/*
 * Per frame, where the other side's two cameras see each lattice point of an eye's nose side (lat: kLatW x kLatH x
 * {bottom x, bottom y, top x, top y} in raw pixels, -1e6 where not visible). The pixel's ray leaves the virtual camera's
 * centre o; the point drawn there is where that ray meets the roomview mesh, the depth grid's surface (DepthView::At)
 * placed with the grid's own head pose, which is up to ~100 ms older than this frame set's (head): a few fixed-point
 * steps along the ray (s += mesh distance - distance from the head) find it, then it is projected into both cameras.
 * dist keeps each point's distance for the next frame set, to start from: one or two steps then, not four.
 * Without a depth grid this is the 3 m sphere the mesh is then.
 */
static void OtherSide(const DynTables &t, const Calib &virt, const Calib other[2], const DepthView &dv, const HmdMatrix34_t &head,
                      std::vector<float> &lat, std::vector<float> &dist)
{
	dist.resize(t.lattice.size(), (float)kSphereM);
	lat.assign((size_t)kLatW * kLatH * 4, -1e6f);
	// grid head frame <- this frame set's head frame: Rg^T Rc, Rg^T (tc - tg)
	double R[3][3], T[3];
	if (dv.ok) {
		const float *g = dv.g.raw_from_head;
		for (int i = 0; i < 3; i++) {
			for (int j = 0; j < 3; j++)
				R[i][j] = g[0 * 4 + i] * head.m[0][j] + g[1 * 4 + i] * head.m[1][j] + g[2 * 4 + i] * head.m[2][j];
			T[i] = g[0 * 4 + i] * (head.m[0][3] - g[3]) + g[1 * 4 + i] * (head.m[1][3] - g[7]) + g[2 * 4 + i] * (head.m[2][3] - g[11]);
		}
	} else {
		for (int i = 0; i < 3; i++) {
			for (int j = 0; j < 3; j++)
				R[i][j] = i == j;
			T[i] = 0;
		}
	}
	const double o[3] = {virt.m[3], virt.m[7], virt.m[11]};
	for (size_t n = 0; n < t.lattice.size(); n++) {
		const uint32_t L = t.lattice[n];
		const float *d = &t.dir[L * 3];
		double sd = dist[n], X[3];
		for (int it = 0; it < 4; it++) {
			double xg[3];
			for (int i = 0; i < 3; i++)
				X[i] = o[i] + sd * d[i];
			for (int i = 0; i < 3; i++)
				xg[i] = R[i][0] * X[0] + R[i][1] * X[1] + R[i][2] * X[2] + T[i];
			const double r = sqrt(xg[0] * xg[0] + xg[1] * xg[1] + xg[2] * xg[2]);
			const double u[3] = {xg[0] / r, xg[1] / r, xg[2] / r};
			const double step = dv.At(u) - r;
			sd = std::max(0.15, std::min(30.0, sd + step));
			if (fabs(step) < 0.002)
				break;
		}
		dist[n] = (float)sd;
		for (int i = 0; i < 3; i++)
			X[i] = o[i] + sd * d[i];
		for (int k = 0; k < 2; k++) {
			const Calib &c = other[k];
			double q[3] = {X[0] - c.m[3], X[1] - c.m[7], X[2] - c.m[11]}, dc[3], px, py;
			for (int i = 0; i < 3; i++)
				dc[i] = c.m[i] * q[0] + c.m[4 + i] * q[1] + c.m[8 + i] * q[2];
			if (dc[2] > 0 && Project62(c, dc, px, py))
				lat[L * 4 + 2 * k] = (float)px, lat[L * 4 + 2 * k + 1] = (float)py;
		}
	}
}

//! What RenderComposite needs for the Dyn pixels this frame: the other side's images and gains, the lattice from
//! OtherSide; it returns the sums the other side's gain follows (over the band where both sides count).
struct DynFrame
{
	const uint8_t *bottom = nullptr, *top = nullptr;
	int topGain = 256; //!< the other side's top camera against its bottom one (8.8)
	int gain = 256;    //!< the other side against this eye's own cameras (8.8)
	const float *lat = nullptr;
	double sumOwn = 0, sumOther = 0;
	int n = 0;
	//! Run::Far (the own cameras do not see it: the far nose side, on the panels only while the head turns) is made at
	//! half resolution: every other pixel of every other row; a cell row's values are kept for the row below
	float farVal[kW + 8];
	int farRow[kW / kLat];
	DynFrame()
	{
		for (int &r : farRow)
			r = -2;
	}
};

//! Four bilinear samples of a raw image (stride kW) at raw pixel positions (centres at +0.5), and the camera's weight at
//! each (rising over 40 px from its image's edge, 0 outside it).
static inline Q1_INLINE void Sample4(const uint8_t *img, float32x4_t px, float32x4_t py, float32x4_t &v, float32x4_t &w)
{
	const float32x4_t sx = vsubq_f32(px, vdupq_n_f32(0.5f)), sy = vsubq_f32(py, vdupq_n_f32(0.5f));
	const float32x4_t zero = vdupq_n_f32(0), mx = vdupq_n_f32(kW - 1), my = vdupq_n_f32(kH - 1);
	const uint32x4_t inside = vandq_u32(vandq_u32(vcgeq_f32(sx, zero), vcgeq_f32(sy, zero)),
	                                    vandq_u32(vcltq_f32(sx, mx), vcltq_f32(sy, my)));
	// clamped so that every lane's 2x2 is inside the image (the lanes outside are dropped by their weight)
	const float32x4_t cx = vminq_f32(vmaxq_f32(sx, zero), vdupq_n_f32(kW - 1.001f)),
	                  cy = vminq_f32(vmaxq_f32(sy, zero), vdupq_n_f32(kH - 1.001f));
	const int32x4_t ix = vcvtq_s32_f32(cx), iy = vcvtq_s32_f32(cy);
	const float32x4_t fx = vsubq_f32(cx, vcvtq_f32_s32(ix)), fy = vsubq_f32(cy, vcvtq_f32_s32(iy));
	int32_t off[4];
	vst1q_s32(off, vmlaq_n_s32(ix, iy, kW));
	uint16x4_t a = vdup_n_u16(0), b = a; // rows y and y + 1, two pixels each
	a = vld1_lane_u16((const uint16_t *)(img + off[0]), a, 0), b = vld1_lane_u16((const uint16_t *)(img + off[0] + kW), b, 0);
	a = vld1_lane_u16((const uint16_t *)(img + off[1]), a, 1), b = vld1_lane_u16((const uint16_t *)(img + off[1] + kW), b, 1);
	a = vld1_lane_u16((const uint16_t *)(img + off[2]), a, 2), b = vld1_lane_u16((const uint16_t *)(img + off[2] + kW), b, 2);
	a = vld1_lane_u16((const uint16_t *)(img + off[3]), a, 3), b = vld1_lane_u16((const uint16_t *)(img + off[3] + kW), b, 3);
	const uint32x4_t a32 = vmovl_u16(a), b32 = vmovl_u16(b), lo = vdupq_n_u32(255);
	const float32x4_t p0 = vcvtq_f32_u32(vandq_u32(a32, lo)), p1 = vcvtq_f32_u32(vshrq_n_u32(a32, 8));
	const float32x4_t p2 = vcvtq_f32_u32(vandq_u32(b32, lo)), p3 = vcvtq_f32_u32(vshrq_n_u32(b32, 8));
	const float32x4_t top = vmlaq_f32(p0, vsubq_f32(p1, p0), fx), bot = vmlaq_f32(p2, vsubq_f32(p3, p2), fx);
	v = vmlaq_f32(top, vsubq_f32(bot, top), fy);
	const float32x4_t edge = vminq_f32(vminq_f32(sx, sy), vminq_f32(vsubq_f32(mx, sx), vsubq_f32(my, sy)));
	w = vminq_f32(vdupq_n_f32(1), vmulq_n_f32(edge, 1 / 40.0f));
	w = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(w), inside));
}

//! A run of cnt Dyn pixels (from index k0 of the tables, consecutive in the image) into o: the own cameras' value blended
//! into the other side's by the own weight. Along a row inside one lattice cell the other side's pixel positions move by
//! a constant step: each cell row's eight pixels are sampled at once (NEON), the own part per pixel. Every pixel
//! interpolated from its four lattice points, one at a time, cost 3.7 ms an eye on a big core, 2026-12-01.
// (out of line: its own line in a profile of the provider)
static __attribute__((noinline)) void DynRun(const DynTables &t, bool band, size_t k0, uint32_t first, size_t cnt, const uint8_t *bottom, const uint8_t *top,
                   int topGain, DynFrame *df, const SrgbTable &lut, uint32_t *o)
{
	const bool other = df && df->lat && df->bottom;
	const float gTop = df ? df->topGain * (1 / 256.0f) : 1, gain = df ? df->gain * (1 / 256.0f) : 1;
	static const float kLane[8] = {0, 1, 2, 3, 4, 5, 6, 7};
	const float32x4_t lane0 = vld1q_f32(kLane), lane1 = vld1q_f32(kLane + 4);
	float32x4_t sumOwn = vdupq_n_f32(0), sumOther = sumOwn;
	uint32x4_t count = vdupq_n_u32(0);
	// eight pixels from eight sensor values: `o` has room for more than cnt, and the next ones overwrite what is too much
	auto store = [&](uint32_t *to, float32x4_t a, float32x4_t b) Q1_INLINE {
		const uint16x8_t v = vcombine_u16(vqmovn_u32(vcvtaq_u32_f32(a)), vqmovn_u32(vcvtaq_u32_f32(b)));
		Store8(to, vget_low_u8(lut(vcombine_u8(vqmovn_u16(v), vdup_n_u8(0)))));
	};
	for (size_t j = 0; j < cnt;) {
		const uint32_t p = first + (uint32_t)j;
		const int x = (int)(p % kW), y = (int)(p / kW), x0 = x & ~(kLat - 1);
		const size_t len = std::min<size_t>(cnt - j, (size_t)(x0 + kLat - x)); // this run inside the cell row
		alignas(16) float oth[16] = {}, any[16] = {}; // lanes 8-15 stay 0: read from lane x - x0 on
		const bool far = !band && other;
		if (far && (y & 1) && df->farRow[x0 / kLat] == y - 1) { // the row above made these
			store(o + j, vld1q_f32(&df->farVal[x]), vld1q_f32(&df->farVal[x + 4]));
			j += len;
			continue;
		}
		if (other) {
			const int lx = x0 / kLat, ly = y / kLat;
			const float fy = (float)(y - ly * kLat) * (1.0f / kLat);
			const float *c00 = df->lat + (ly * kLatW + lx) * 4, *c01 = c00 + 4, *c10 = c00 + kLatW * 4, *c11 = c10 + 4;
			float32x4_t v[2][2], w[2][2]; // camera, lanes 0-3 / 4-7
			for (int k = 0; k < 2; k++) {
				const uint8_t *img = k ? df->top : df->bottom;
				if (!img || c00[2 * k] < -1e5f || c01[2 * k] < -1e5f || c10[2 * k] < -1e5f || c11[2 * k] < -1e5f) {
					v[k][0] = v[k][1] = w[k][0] = w[k][1] = vdupq_n_f32(0);
					continue;
				}
				float l[2], s[2];
				for (int q = 0; q < 2; q++) {
					const float a = c00[2 * k + q] + (c10[2 * k + q] - c00[2 * k + q]) * fy;
					const float b = c01[2 * k + q] + (c11[2 * k + q] - c01[2 * k + q]) * fy;
					l[q] = a, s[q] = (b - a) * (1.0f / kLat);
				}
				if (far) { // pixels 0, 2, 4, 6, each standing for its pair
					const float32x4_t ev = vaddq_f32(lane0, lane0);
					Sample4(img, vmlaq_n_f32(vdupq_n_f32(l[0]), ev, s[0]), vmlaq_n_f32(vdupq_n_f32(l[1]), ev, s[1]), v[k][0], w[k][0]);
					v[k][1] = vzip2q_f32(v[k][0], v[k][0]), w[k][1] = vzip2q_f32(w[k][0], w[k][0]);
					v[k][0] = vzip1q_f32(v[k][0], v[k][0]), w[k][0] = vzip1q_f32(w[k][0], w[k][0]);
					continue;
				}
				Sample4(img, vmlaq_n_f32(vdupq_n_f32(l[0]), lane0, s[0]), vmlaq_n_f32(vdupq_n_f32(l[1]), lane0, s[1]), v[k][0], w[k][0]);
				Sample4(img, vmlaq_n_f32(vdupq_n_f32(l[0]), lane1, s[0]), vmlaq_n_f32(vdupq_n_f32(l[1]), lane1, s[1]), v[k][1], w[k][1]);
			}
			for (int h = 0; h < 2; h++) {
				// the top camera's share where both see: w1 (1 - w0) / (w1 (1 - w0) + w0), as the own composite blends
				const float32x4_t vt = vminq_f32(vmulq_n_f32(v[1][h], gTop), vdupq_n_f32(255));
				const float32x4_t a = vmulq_f32(w[1][h], vsubq_f32(vdupq_n_f32(1), w[0][h])), den = vaddq_f32(a, w[0][h]);
				const float32x4_t sh = vdivq_f32(a, vmaxq_f32(den, vdupq_n_f32(1e-6f)));
				vst1q_f32(oth + 4 * h, vmlaq_f32(v[0][h], vsubq_f32(vt, v[0][h]), sh));
				vst1q_f32(any + 4 * h, den);
			}
			if (far) {
				for (int m = 0; m < kLat; m++)
					df->farVal[x0 + m] = any[m] > 0 ? std::min(255.0f, oth[m] * gain) : 0.0f;
				df->farRow[x0 / kLat] = y;
				store(o + j, vld1q_f32(&df->farVal[x]), vld1q_f32(&df->farVal[x + 4]));
				j += len;
				continue;
			}
		}
		if (!band) { // the other side's cameras are missing: nobody sees these
			store(o + j, vdupq_n_f32(0), vdupq_n_f32(0));
			j += len;
			continue;
		}
		// eight pixels from entry i (the tables have eight more at their end), of which len count
		const size_t i = k0 + j;
		const uint8x8_t vb = Sample8(bottom, t.ownB, i), vt = top ? Gain8(Sample8(top, t.ownT, i), topGain) : vdup_n_u8(0);
		const uint8x8_t share = top ? vld1_u8(&t.ownShare[i]) : vdup_n_u8(0);
		const uint16x8_t b16 = vmovl_u8(vb), t16 = vmovl_u8(vt), s16 = vmovl_u8(share), w16 = vmovl_u8(vld1_u8(&t.wOwn[i]));
		float32x4_t val[2];
		for (int h = 0; h < 2; h++) {
			auto f = [&](uint16x8_t v) { return vcvtq_f32_u32(vmovl_u16(h ? vget_high_u16(v) : vget_low_u16(v))); };
			const float32x4_t fb = f(b16), own = vmlaq_f32(fb, vsubq_f32(f(t16), fb), vmulq_n_f32(f(s16), 1 / 255.0f));
			const float32x4_t wo = vmulq_n_f32(f(w16), 1 / 255.0f);
			const float32x4_t oo = vld1q_f32(&oth[x - x0 + 4 * h]), an = vld1q_f32(&any[x - x0 + 4 * h]);
			const uint32x4_t seen = vcgtq_f32(an, vdupq_n_f32(0));
			const float32x4_t ot = vminq_f32(vmulq_n_f32(oo, gain), vdupq_n_f32(255));
			val[h] = vbslq_f32(seen, vmlaq_f32(ot, vsubq_f32(own, ot), wo), own);
			// both sides count here: what the other side's gain follows
			const uint32x4_t lane = vcgtq_f32(vdupq_n_f32((float)len - 4 * h), lane0);
			const uint32x4_t in = vandq_u32(vandq_u32(seen, lane), vandq_u32(vcgtq_f32(wo, vdupq_n_f32(0.25f)), vcltq_f32(wo, vdupq_n_f32(0.9f))));
			sumOwn = vaddq_f32(sumOwn, vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(own), in)));
			sumOther = vaddq_f32(sumOther, vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(oo), in)));
			count = vsubq_u32(count, in);
		}
		store(o + j, val[0], val[1]);
		j += len;
	}
	if (df)
		df->sumOwn += vaddvq_f32(sumOwn), df->sumOther += vaddvq_f32(sumOther), df->n += (int)vaddvq_u32(count);
}

//! A frame image before its first use: black everywhere
static void FillBlack(uint32_t *out, const uint8_t toSrgb[256])
{
	std::fill(out, out + (size_t)kW * kH, GrayPixel(toSrgb[0]));
}

//! One eye's composite image from its bottom and top camera (stride kW); topGain (8.8 fixed point) scales the top camera;
//! toSrgb maps a sensor value to the image's Y'. Written in raster order,
//! straight into `out`: sequential stores, which the shared image's mapping takes at full speed (the first version's
//! scattered ones were slow there: it rendered to ordinary memory and copied that over). The pixels outside the window
//! (Run::None, half of the image) are not touched: FillBlack made them black once (600 KB an eye per frame, 2026-12-17).
static void RenderComposite(const Composite &cp, const uint8_t *bottom, const uint8_t *top, int topGain,
                            const uint8_t toSrgb[256], uint32_t *out, double &sumB, double &sumT, int &n, DynFrame *dyn = nullptr)
{
	const SrgbTable lut(toSrgb);
	const uint32_t black = GrayPixel(toSrgb[0]);
	long sb = 0, st = 0;
	size_t kb = 0, kt = 0, kw = 0, kd = 0; // next entry of each table
	n = 0;
	auto fillBlack = [&](uint32_t *o, size_t cnt) {
		size_t i = 0;
		for (const uint32x4_t b4 = vdupq_n_u32(black); i + 16 <= cnt; i += 16)
			vst1q_u32_x4(o + i, (uint32x4x4_t{{b4, b4, b4, b4}}));
		for (; i < cnt; i++)
			o[i] = black;
	};
	// a run's pixels in blocks of 16 (the table lookup is the same work for 8 or 16): value8(i) is eight pixels' sensor value
	// from entry i on. The tables are padded to whole blocks, so a run's end is a block of which some is kept. At half
	// resolution each value makes two pixels, kept in `row` for the Copy run below (the image's mapping is slow to read).
	alignas(16) uint32_t row[kW + 32];
	auto blocks = [&](const Run &r, uint32_t *o, auto value8) Q1_INLINE {
		size_t i = 0;
		const size_t cnt = r.n;
		if (r.half) {
			uint32_t *q = row + r.first % kW;
			for (; i * 2 < cnt; i += 16) {
				const uint8x16_t y = lut(vcombine_u8(value8(i), i * 2 + 16 < cnt ? value8(i + 8) : vdup_n_u8(0)));
				Store16(q + i * 2, vzip1q_u8(y, y));
				if (i * 2 + 16 < cnt)
					Store16(q + i * 2 + 16, vzip2q_u8(y, y));
			}
			memcpy(o, q, cnt * 4);
			return;
		}
		for (; i + 16 <= cnt; i += 16)
			Store16(o + i, lut(vcombine_u8(value8(i), value8(i + 8))));
		if (i < cnt) {
			alignas(16) uint32_t last[16];
			const size_t left = cnt - i;
			Store16(last, lut(vcombine_u8(value8(i), left > 8 ? value8(i + 8) : vdup_n_u8(0))));
			memcpy(o + i, last, left * 4);
		}
	};
	for (const Run &r : cp.runs) {
		uint32_t *o = out + r.first;
		const size_t cnt = r.n, samples = r.half ? cnt / 2 : cnt;
		switch (r.kind) {
		case Run::None:
			break;
		case Run::Copy:
			memcpy(o, row + r.first % kW, cnt * 4);
			break;
		case Run::Dyn:
			// through a buffer: the shared image's mapping takes wide sequential stores well, single words badly
			// (the same work cost twice as much live as into ordinary memory, 2026-12-01)
		case Run::Far:
			for (size_t i = 0; i < cnt; i += 64) {
				alignas(16) uint32_t buf[64 + 8]; // DynRun writes eight at a time
				const size_t m = std::min<size_t>(64, cnt - i);
				DynRun(cp.dyn, r.kind == Run::Dyn, kd + i, r.first + (uint32_t)i, m, bottom, top, topGain, dyn, lut, buf);
				memcpy(o + i, buf, m * 4);
			}
			if (r.kind == Run::Dyn)
				kd += cnt;
			break;
		case Run::Bottom:
			blocks(r, o, [&](size_t i) Q1_INLINE { return Sample8(bottom, cp.bottom, kb + i); });
			kb += PackedTaps::Aligned(samples);
			break;
		case Run::Top:
			if (!top) // no top image: black where only it sees
				fillBlack(o, cnt), fillBlack(row + r.first % kW, cnt);
			else
				blocks(r, o, [&](size_t i) Q1_INLINE { return Gain8(Sample8(top, cp.top, kt + i), topGain); });
			kt += PackedTaps::Aligned(samples);
			break;
		case Run::Both:
			if (!top) // no top image: the bottom camera
				blocks(r, o, [&](size_t i) Q1_INLINE { return Sample8(bottom, cp.bothB, kw + i); });
			else
				blocks(r, o, [&](size_t i) Q1_INLINE {
					const uint8x8_t vb = Sample8(bottom, cp.bothB, kw + i), vt = Sample8(top, cp.bothT, kw + i);
					sb += vget_lane_u8(vb, 0), st += vget_lane_u8(vt, 0), n++; // the brightness match: one pixel in eight, before the gain
					const uint8x8_t wt = vld1_u8(&cp.wTop[kw + i]);
					uint16x8_t m = vmull_u8(vb, vsub_u8(vdup_n_u8(0), wt)); // 256 - wTop is -wTop mod 256: 1..255
					m = vmlal_u8(m, Gain8(vt, topGain), wt);
					return vshrn_n_u16(vaddq_u16(m, vdupq_n_u16(128)), 8);
				});
			kw += PackedTaps::Aligned(samples);
			break;
		}
	}
	sumB = (double)sb, sumT = (double)st;
}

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
	// comparing these with the eye positions (when params byte 1, state[3], is set: SetShow).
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
//! wakes on the same frame set as we do: wait up to 15 ms for it.
static bool CapturePose(int64_t capNs, HmdMatrix34_t &out)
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
	for (int tries = 0; tries < 30; tries++) {
		for (const q1cam_pose_entry &e : poses->entry) {
			uint32_t seq = __atomic_load_n(&e.seq, __ATOMIC_ACQUIRE);
			if ((seq & 1) || e.capture_mono_ns != capNs)
				continue;
			memcpy(&out.m[0][0], (const void *)e.raw_from_head, sizeof(out.m));
			if (__atomic_load_n(&e.seq, __ATOMIC_ACQUIRE) == seq)
				return true;
		}
		usleep(500);
	}
	return false;
}

//! The "params" of IVRCameraPassthroughInternal (GetParams/SetParams, vrclient 0x1a49d8/0x1a4bf8) are 5 bytes at state+2: the
//! compositor shows the roomview while state[2] is set (GetParams(nullptr) returns it, vrcompositor 0x15dda0, called per frame at
//! 0x9ee6c) and reads state[4] as the "wanted" byte of its snapshot (+830, compared with the running state +837). On the
//! Steam Frame the driver sets them (passthrough on/off); here the provider does while frames flow. state[3] (snapshot +829)
//! gives each eye its own camera in the 3D roomview (0x161b98: without it both eyes take the left eye's camera).
static void SetShow(uint8_t *state, bool on)
{
	state[2] = on;
	state[3] = on;
	state[4] = on;
}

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

int main()
{
	signal(SIGTERM, OnSig);
	signal(SIGINT, OnSig);
	const int blk = getenv("PT_BLOCK") ? atoi(getenv("PT_BLOCK")) & 1 : 0;
	const int N = getenv("PT_N") ? std::max(2, std::min(16, atoi(getenv("PT_N")))) : 4;
	const int hz = getenv("PT_HZ") ? std::max(1, atoi(getenv("PT_HZ"))) : 30;
	const int pattern = getenv("PT_PATTERN") ? atoi(getenv("PT_PATTERN")) : 0; // 1 gradient, 2 checkerboard
	const bool dump = getenv("PT_DUMP") != nullptr;
	const char *ringPath = getenv("PT_RING") ? getenv("PT_RING") : Q1CAM_RING_DEFAULT_PATH;
	const Calib bottomCal[2] = {LoadCalib(0), LoadCalib(2)}, topCal[2] = {LoadCalib(1), LoadCalib(3)};
	// PT_COMPOSITE=0: the bottom cameras alone, as before 2026-11-08
	const bool composite = !getenv("PT_COMPOSITE") || atoi(getenv("PT_COMPOSITE")) != 0;
	const bool useComp[2] = {composite && bottomCal[0].ok && topCal[0].ok, composite && bottomCal[1].ok && topCal[1].ok};
	const Calib calib[2] = {useComp[0] ? VirtualCamera(bottomCal[0]) : bottomCal[0],
	                        useComp[1] ? VirtualCamera(bottomCal[1]) : bottomCal[1]};
	Composite lut[2];
	int topGain[2] = {256, 256};
	for (int c = 0; c < 2; c++)
		if (useComp[c]) {
			const Calib pair[2] = {bottomCal[c], topCal[c]}, other[2] = {bottomCal[1 - c], topCal[1 - c]};
			const bool otherOk = other[0].ok && other[1].ok;
			lut[c] = BuildComposite(calib[c], pair, otherOk ? other : nullptr, c == 0);
			printf("ptprovider: eye %d: composite of cameras %d and %d, f %.1f: %zu pixels from the bottom one, %zu from the top "
			       "one, %zu blended, %zu seen by neither, %zu on the nose side through the other side's cameras (%zu lattice points)\n",
			       c, c ? 2 : 0, c ? 3 : 1, calib[c].f, lut[c].bottom.size(), lut[c].top.size(), lut[c].wTop.size(),
			       lut[c].empty, lut[c].dyn.band + lut[c].dyn.far, lut[c].dyn.lattice.size());
		}
	std::vector<uint8_t> gridLuma[2], gridRed[2];
	if (pattern == 5)
		for (int c = 0; c < 2; c++)
			DirectionGrid(calib[c], gridLuma[c], gridRed[c]);
	// The sensors' values are linear in light; the roomview shader decodes its Y' as sRGB (full-range BT.601, then the sRGB
	// curve): encode them so that the light reaches the display linear, as Meta's passthrough does (its gamma steps cancel out)
	uint8_t toSrgb[256];
	for (int v = 0; v < 256; v++) {
		double l = v / 255.0, e = l <= 0.0031308 ? 12.92 * l : 1.055 * pow(l, 1 / 2.4) - 0.055;
		toSrgb[v] = (uint8_t)std::lround(std::min(1.0, e) * 255);
	}
	uint32_t grayPx[256]; // the frame image's RGBA8 pixel (R = Cr, G = Y', B = Cb, A) for each sensor value: neutral chroma
	for (int v = 0; v < 256; v++)
		grayPx[v] = GrayPixel(toSrgb[v]);
	for (int c = 0; c < 2; c++)
		printf("ptprovider: camera %d %s: f %.1f centre %.1f %.1f, fitted KB %.4f %.4f %.4f %.4f\n", c ? 2 : 0,
		       calib[c].ok ? "calibrated" : "NOT calibrated (defaults)", calib[c].f, calib[c].cx, calib[c].cy, calib[c].kb[0],
		       calib[c].kb[1], calib[c].kb[2], calib[c].kb[3]);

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
		close(fd);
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
			FillBlack((uint32_t *)im.map, toSrgb);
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

	const q1cam_ring_header *hdr = nullptr;
	uint32_t last = 0;
	int64_t lastFrame = 0, lastBeat = 0, lastDump = 0, lastIdle = 0, lastWarn = 0;
	int noCapturePose = 0;
	int slot[2] = {0, 0};
	int readyIdx[2] = {-1, -1}; // the one ready record per camera (-1: none)
	int64_t lastTake = 0;       // when the compositor last took a frame of ours
	int64_t stallSince = 0, lastStallLog = 0;
	int64_t lastShownMark = 0; // when kShownPath was last touched
	HmdMatrix34_t head = {};   // the head pose at the frame set's capture
	bool haveHead = false;
	int64_t headFor = 0; // the capture it is for
	DepthView depthView;
	std::vector<float> lattice[2], latticeDist[2];
	int otherGain[2] = {256, 256};
	{ // made at once, dated 1970: "not shown" (no file at all means a provider that does not say, depth computed always)
		int sf = open(kShownPath, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
		if (sf >= 0) {
			const struct timespec old[2] = {{0, 0}, {0, 0}};
			futimens(sf, old);
			close(sf);
		}
	}
	auto Rec = [&](int c, int k) { return (uint32_t *)(b + kRec0 + c * kCamStride + k * kRecStride); };
	auto markShown = [&](int64_t now) { // the roomview shows: driver_quest1 computes its depth
		if (now - lastShownMark > 250000000LL) {
			lastShownMark = now;
			int sf = open(kShownPath, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
			if (sf >= 0) {
				futimens(sf, nullptr);
				close(sf);
			}
		}
	};
	std::thread follow(FollowRoomView);
	const int64_t period = 1000000000LL / hz;
	int64_t next = NowNs();
	while (!g_quit) {
		int64_t now = NowNs();
		if (now - lastBeat > 1000000000LL) { // keep the producer (libq1camtap) awake
			lastBeat = now;
			std::string p = std::string(ringPath) + ".want";
			int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
			if (fd >= 0) {
				futimens(fd, nullptr);
				close(fd);
			}
		}
		if (!pattern && !hdr) {
			int fd = open(ringPath, O_RDONLY | O_CLOEXEC);
			struct stat s2;
			if (fd >= 0 && !fstat(fd, &s2) && s2.st_size >= (off_t)sizeof(q1cam_ring_header)) {
				void *m = mmap(nullptr, s2.st_size, PROT_READ, MAP_SHARED, fd, 0);
				if (m != MAP_FAILED) {
					const q1cam_ring_header *h = (const q1cam_ring_header *)m;
					if (h->magic == Q1CAM_RING_MAGIC && h->version == Q1CAM_RING_VERSION)
						hdr = h;
					else
						munmap(m, s2.st_size);
				}
			}
			if (fd >= 0)
				close(fd);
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
		for (int c = 0; c < 2; c++)
			if (readyIdx[c] >= 0) {
				const uint32_t s = __atomic_load_n(Rec(c, readyIdx[c]), __ATOMIC_ACQUIRE);
				if (s == 2 || s == 0) {
					lastTake = now;
					markShown(now);
				}
				if (s == 0) {
					readyIdx[c] = -1;
					cleared = true;
				}
			}
		if (cleared && !wasReading) {
			printf("ptprovider: the compositor freed the ready frame: reading\n");
			fflush(stdout);
		}
		{
			bool reading = now - lastTake < 1000000000LL;
			int target[2] = {-1, -1};
			if (reading || now - lastIdle >= 1500000000LL) {
				for (int c = 0; c < 2; c++)
					for (int i = 0; i < N && target[c] < 0; i++)
						if ((slot[c] + i) % N != readyIdx[c] && __atomic_load_n(Rec(c, (slot[c] + i) % N), __ATOMIC_ACQUIRE) == 0)
							target[c] = (slot[c] + i) % N;
				bool reclaimed[2] = {false, false};
				for (int c = 0; c < 2; c++) {
					uint32_t ready = 1;
					if (target[c] < 0 && readyIdx[c] >= 0 &&
					    __atomic_compare_exchange_n(Rec(c, readyIdx[c]), &ready, 0u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
						target[c] = readyIdx[c]; // no free record: the untaken ready one gets the newer frame
						reclaimed[c] = true;
					}
				}
				if (target[0] < 0 || target[1] < 0) {
					// one camera has nowhere to write: keep the other camera's ready frame (freeing it left that eye
					// with nothing ready while the compositor held every record of the other: the view froze)
					for (int c = 0; c < 2; c++)
						if (reclaimed[c])
							__atomic_store_n(Rec(c, readyIdx[c]), 1u, __ATOMIC_RELEASE);
					target[0] = target[1] = -1;
				} else {
					for (int c = 0; c < 2; c++)
						if (reclaimed[c])
							readyIdx[c] = -1;
				}
			}
			canWrite = target[0] >= 0 && target[1] >= 0;
			if (reading && !canWrite) {
				if (!stallSince)
					stallSince = now;
				else if (now - stallSince > 500000000LL && now - lastStallLog > 2000000000LL) {
					lastStallLog = now;
					char sts[64];
					int o = 0;
					for (int c = 0; c < 2; c++)
						for (int k = 0; k < N && o < 60; k++)
							o += snprintf(sts + o, sizeof(sts) - o, "%u%s", __atomic_load_n(Rec(c, k), __ATOMIC_ACQUIRE),
							              k == N - 1 && c == 0 ? " / " : "");
					printf("ptprovider: no record to write for %.1f s (states %s, ready %d %d)\n", (now - stallSince) * 1e-9, sts,
					       readyIdx[0], readyIdx[1]);
					fflush(stdout);
				}
			} else
				stallSince = 0;
			if (canWrite) {
				slot[0] = target[0], slot[1] = target[1];
				idleRound = !reading;
			}
		}
		bool fresh = false;
		double capS = now * 1e-9;
		int64_t capNs = 0;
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
				// the newest headset-exposure frame set since the last one (a controller-exposure set often follows it)
				uint32_t si = (n - 1) % hdr->slot_count;
				for (uint32_t k = n; k != n - std::min<uint32_t>(n - last, hdr->slot_count); k--) {
					const q1cam_ring_slot &c = hdr->slot[(k - 1) % hdr->slot_count];
					if (c.frame_type == Q1CAM_FRAME_HEADSET || c.frame_type == 0) {
						si = (k - 1) % hdr->slot_count;
						break;
					}
				}
				last = n;
				const q1cam_ring_slot &s = hdr->slot[si];
				uint32_t seq0 = __atomic_load_n(&s.seq, __ATOMIC_ACQUIRE);
				if (!(seq0 & 1) && (s.frame_type == Q1CAM_FRAME_HEADSET || s.frame_type == 0)) {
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
					int got = 0;
					// the nose sides come from the other side's cameras through the depth, placed with this frame set's head
					// pose: fetched here (CapturePose waits for it) and kept for the records below
					const int64_t cap0 = s.capture_mono_ns ? s.capture_mono_ns : s.arrival_mono_ns;
					haveHead = cap0 && CapturePose(cap0, head);
					headFor = cap0;
					if (haveHead)
						depthView.Read(NowNs()); // ok false: no depth, the 3 m sphere
					for (int c = 0; c < 2; c++) {
						int sb = 0, stt = 0;
						const uint8_t *src = camImage(c ? 2 : 0, sb), *top = useComp[c] ? camImage(c ? 3 : 1, stt) : nullptr;
						if (!src)
							continue;
						Img &im = img[c][slot[c]];
						if (useComp[c] && sb == kW && (!top || stt == sb)) {
							double sumB, sumT;
							int n;
							DynFrame df;
							if (haveHead && !lut[c].dyn.lattice.empty()) {
								int so = 0, sto = 0;
								df.bottom = camImage(c ? 0 : 2, so), df.top = camImage(c ? 1 : 3, sto);
								if (df.bottom && so == kW && (!df.top || sto == kW)) {
									const Calib other[2] = {bottomCal[1 - c], topCal[1 - c]};
									OtherSide(lut[c].dyn, calib[c], other, depthView, head, lattice[c], latticeDist[c]);
									df.lat = lattice[c].data(), df.topGain = topGain[1 - c], df.gain = otherGain[c];
								} else {
									df.bottom = df.top = nullptr;
								}
							}
							RenderComposite(lut[c], src, top, topGain[c], toSrgb, (uint32_t *)im.map, sumB, sumT, n, &df);
							if (df.n > 200 && df.sumOther > df.n * 4.0) { // the other side's brightness follows this side's, slowly
								int want = (int)std::lround(256.0 * df.sumOwn / df.sumOther);
								want = std::max(128, std::min(1024, want));
								otherGain[c] += (want - otherGain[c]) / 8;
							}
							if (n > 200 && sumT > n * 4.0) { // follow the bottom camera's brightness, slowly
								int want = (int)std::lround(256.0 * sumB / sumT);
								want = std::max(128, std::min(1024, want));
								topGain[c] += (want - topGain[c]) / 8;
							}
						} else {
							for (int y = 0; y < kH; y++) {
								const uint8_t *row = src + (size_t)y * sb;
								uint32_t *out = (uint32_t *)im.map + (size_t)y * kW;
								for (int x = 0; x < kW; x++)
									out[x] = grayPx[row[x]];
							}
						}
						got++;
					}
					if (got == 2 && __atomic_load_n(&s.seq, __ATOMIC_ACQUIRE) == seq0) {
						fresh = true;
						lastFrame = now;
						capNs = s.capture_mono_ns ? s.capture_mono_ns : s.arrival_mono_ns;
						capS = capNs * 1e-9;
					}
				}
			}
		}
		// the head pose at capture (it places the camera in raw space, +48: vrcompositor reprojects the frame from there to the
		// head pose it displays with): the frames reach us 25-35 ms after their mid-exposure, and a pose of the wrong time
		// shakes the view as the head turns.
		// driver_quest1 publishes it (Monado's pose at the capture time). A camera frame without it is dropped (the previous
		// one stays, reprojected): SteamVR's own HMD pose is predicted to the display time and made the view jump.
		if (fresh && capNs && !(haveHead && headFor == capNs) && !CapturePose(capNs, head)) {
			noCapturePose++;
			fresh = false;
		}
		if (fresh) {
			if (idleRound)
				lastIdle = now;
			if (!capNs) { // test patterns
				TrackedDevicePose_t hp = {};
				VRSystem()->GetDeviceToAbsoluteTrackingPose(TrackingUniverseRawAndUncalibrated, 0, &hp, 1);
				head = hp.bPoseIsValid ? hp.mDeviceToAbsoluteTracking : HmdMatrix34_t{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
			}
			for (int c = 0; c < 2; c++) {
				FillDesc((uint8_t *)Rec(c, slot[c]) + 4, capS, calib[c], head);
				__atomic_store_n(Rec(c, slot[c]), 1u, __ATOMIC_RELEASE); // frame ready
				// the previous ready frame is now stale: free it, unless the compositor took it meanwhile
				uint32_t ready = 1;
				if (readyIdx[c] >= 0 && readyIdx[c] != slot[c] &&
				    !__atomic_compare_exchange_n(Rec(c, readyIdx[c]), &ready, 0u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
					lastTake = now; // it was taken: the compositor is reading
					markShown(now);
				}
				readyIdx[c] = slot[c];
				slot[c] = (slot[c] + 1) % N;
			}
			if (!b[4]) {
				b[4] = 1; // enable only now that a frame is in place
				SetShow(st, true);
				printf("ptprovider: roomview data enabled\n");
				fflush(stdout);
			}
		}
		if (noCapturePose && now - lastWarn > 10000000000LL) {
			lastWarn = now;
			printf("ptprovider: %d camera frames dropped: no capture pose\n", noCapturePose);
			fflush(stdout);
			noCapturePose = 0;
		}
		// no frame for 2 s: disable so that the compositor does not wait for frames
		if (b[4] && now - lastFrame > 2000000000LL) {
			b[4] = 0;
			SetShow(st, false);
			printf("ptprovider: no frames for 2 s, disabled\n");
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
	follow.join();
	b[4] = 0; // never leave the roomview enabled without a provider
	SetShow(st, false);
	b[0x40] = 0;
	for (int c = 0; c < 2; c++)
		for (int k = 0; k < N; k++)
			*(uint32_t *)(b + kRec0 + c * kCamStride + k * kRecStride) = 0;
	VR_Shutdown();
	return 0;
}
