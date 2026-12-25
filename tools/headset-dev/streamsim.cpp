// streamsim: a stand-in for Steam Link VR's vrlink on the headset alone, so that the stream's GPU path can be measured
// without the PC (2026-12-03): a recorded HEVC atlas (four 1024x1024 views, 1024x4096, 10 bits as the PC sends for a
// Frame) is decoded by venus and shown by vrcompositor the way vrlink does it, through the same layer and shim code:
//   - the decoder is driven as vrlink drives it (test_vdec_epoll.c's order of calls, through libquest1_v4l2.so), into
//     16 frame buffers of our own (ION dma-bufs of venus's NV12 size);
//   - each frame buffer goes to vrcompositor with IVRIPCResourceManagerClient::ImportDmabuf (NV12, the QCOM compressed
//     modifier, as vrlink's do: the layer imports them as venus NV12);
//   - each frame is submitted as vrlink submits it, a texture set through IVRClientInternal_XXX slot 40 (what the shim
//     wraps in vrlink, quest1_vrlink.c submit_set), with the same eye records: VRTextureWithPoseAndDepth_t, then the
//     inset's place in the atlas and a view count of 2 (values read from a real vrlink submit, 2026-12-03: the PC's
//     projection and inset places for this headset), the submit flags 0x18018 (0x98018 with "keyed": the PC's chroma
//     key while the room view is on).
// The binary must be named vrlink: the layer (dma-buf extensions) and the shim (the set's order, the insets' places and
// the poses for vrcompositor, quest1_views.h) act for that name only. Run as steamos, SteamVR running, no real stream:
//   LD_PRELOAD=/usr/local/lib/libquest1_v4l2.so ./vrlink stream.265 [seconds] [keyed] [own]
// "own" (2026-12-25): as vrlink since the layer gives its pictures to Monado by themselves: it asks WaitGetPoses for no pose, so that the shim lets it go
// by the panels' vsync (quest1_own_pace.h) whatever vrcompositor's rate, and sends one packet a frame: the stream has the panels' rate, any of them. Its
// thread is then named as vrlink's, which accept.py looks for.
// Make a stream on the PC (NVENC, as the PC encodes; any content, e.g. a test pattern with noise at ~75 Mbit/s):
//   ffmpeg -f lavfi -i "testsrc2=s=1024x1024:r=72:d=10,noise=alls=12:allf=t+u,split=4[a][b][c][d];[b]hue=h=90[b2];
//     [c]hflip[c2];[d]hue=h=200,vflip[d2];[a][b2][c2][d2]vstack=inputs=4,format=p010le" -c:v hevc_nvenc
//     -profile:v main10 -tune ull -rc cbr -b:v 75M -bf 0 -g 72 -forced-idr 1 -f hevc stream.265
// For "keyed", one that holds the PC's key, green (all of it but its dashboard, with the room view on):
//   ffmpeg -f lavfi -i "color=0x00FF00:s=1024x4096:r=72:d=2,format=yuv420p10le" -c:v libx265 -x265-params bframes=0:keyint=-1 -f hevc keyed.265
// The stream loops (it must start with an IDR and its parameter sets). The head pose of each submit is the one
// WaitGetPoses gave for the frame (the PC's prediction is not simulated). Build: streamsim.sh.
#include <openvr.h>

#include "../../src/steamvr-quest1/quest1_hmd_pose.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <linux/videodev2.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>

using namespace vr;

namespace {

struct ion_allocation_data {
	size_t len, align;
	unsigned int heap_id_mask, flags;
	int handle;
};
struct ion_fd_data {
	int handle, fd;
};
#define ION_IOC_ALLOC _IOWR('I', 0, struct ion_allocation_data)
#define ION_IOC_FREE _IOWR('I', 1, int)
#define ION_IOC_SHARE _IOWR('I', 4, struct ion_fd_data)

constexpr unsigned NOUT = 16, NCAP = 16;
constexpr uint32_t DRM_NV12 = 0x3231564e;               // DRM_FORMAT_NV12
constexpr uint64_t MOD_QCOM_COMPRESSED = 0x0500000000000001ull; // vrlink's modifier for its frame buffers
constexpr unsigned KEEP = 4; // decoded frames held back from the decoder: the newest may still be read by vrcompositor

double now_s()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

int dev = -1;
int x(unsigned long req, void *arg, const char *what)
{
	int r = ioctl(dev, req, arg);
	if (r < 0)
		fprintf(stderr, "streamsim: %s: %s\n", what, strerror(errno));
	return r;
}

// the start of each access unit: a VPS/SPS/PPS/AUD/prefix SEI after slices, or a picture's first slice
size_t split(const uint8_t *p, size_t n, size_t *start, size_t max)
{
	size_t cnt = 0;
	int seen_vcl = 0;
	for (size_t i = 0; i + 5 < n && cnt < max; i++) {
		if (!(p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1))
			continue;
		size_t s = i > 0 && p[i - 1] == 0 ? i - 1 : i;
		int t = (p[i + 3] >> 1) & 0x3f, vcl = t < 32, first = vcl && (p[i + 5] & 0x80);
		int boundary = !vcl && (t == 32 || t == 33 || t == 34 || t == 35 || t == 39);
		if (!cnt || (seen_vcl && (first || boundary))) {
			start[cnt++] = s;
			seen_vcl = 0;
		}
		seen_vcl |= vcl;
		i += 3;
	}
	return cnt;
}

// vrlink's eye record (192 bytes; read from its submits, 2026-12-03)
struct Eye {
	uint64_t handle;    // the shown frame buffer's shared handle
	uint32_t type = 2;  // as vrlink sets it
	uint32_t space = 1; // ColorSpace_Gamma
	float pose[12];     // the head pose the picture was made for
	uint64_t depth = 0;
	uint32_t proj[16];  // the PC's projection for the eye
	float range[2] = {0, 0};
	float extra[2];
	uint32_t inset[4]; // the inset's place in the atlas (u0 v0 u1 v1)
	uint32_t views = 2, zero = 0, u176 = 0x87, u180 = 2, pad[2] = {0, 0};
};
static_assert(sizeof(Eye) == 192, "vrlink's eye record is 192 bytes");

// the values of a real submit (this headset's projection as the PC computed it; the PC's inset places)
const uint32_t PROJ[2][16] = {
    {0x3f6ad33e, 0, 0xbe323ffb, 0, 0, 0x3f5562ae, 0xbdd96071, 0, 0, 0, 0xbf800346, 0xbdccd20a, 0, 0, 0xbf800000, 0},
    {0x3f6ad33e, 0, 0x3e323ffb, 0, 0, 0x3f5562ae, 0xbdd96071, 0, 0, 0, 0xbf800346, 0xbdccd20a, 0, 0, 0xbf800000, 0},
};
const uint32_t INSET[2][4] = {{0x3ecbcd57, 0x3ea83239, 0x3f4827eb, 0x3ed4d6d8},
                              {0x3e5efe15, 0x3f54191d, 0x3f1a00c5, 0x3f6a6b6c}};
const float EXTRA[2][2] = {{0, 0}, {0, 0.5f}};
const VRTextureBounds_t BOUNDS[2] = {{0, 0.25f, 1, 0.5f}, {0, 0.75f, 1, 1}}; // each eye's wide view in the atlas

using submit_set_t = uint32_t (*)(void *self, int32_t index, uint32_t count, const uint64_t *handles, const void *eye_l,
                                  const void *eye_r, const void *bounds_l, const void *bounds_r, uint32_t flags,
                                  double seconds);
constexpr unsigned SLOT_SUBMIT_SET = 40;

} // namespace

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: vrlink stream.265 [seconds] [keyed] [own]\n");
		return 2;
	}
	const double secs = argc > 2 ? atof(argv[2]) : 60;
	bool keyed = false, own = false;
	for (int i = 3; i < argc; i++) {
		keyed |= !strcmp(argv[i], "keyed");
		own |= !strcmp(argv[i], "own");
	}
	const uint32_t flags = keyed ? 0x98018 : 0x18018;
	int sf = open(argv[1], O_RDONLY);
	struct stat st;
	if (sf < 0 || fstat(sf, &st) < 0) {
		perror(argv[1]);
		return 1;
	}
	auto *s = (const uint8_t *)mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, sf, 0);
	static size_t au[65536];
	size_t naus = split(s, st.st_size, au, 65535);
	au[naus] = st.st_size;
	if (naus < 2)
		return 1;

	EVRInitError e = VRInitError_None;
	VR_Init(&e, VRApplication_Scene);
	if (e != VRInitError_None) {
		fprintf(stderr, "streamsim: VR_Init: %s\n", VR_GetVRInitErrorAsEnglishDescription(e));
		return 1;
	}
	auto *rm = (IVRIPCResourceManagerClient *)VR_GetGenericInterface(IVRIPCResourceManagerClient_Version, &e);
	void *client = VR_GetGenericInterface("IVRClientInternal_XXX", &e); // the shim wraps it here (vrlink's set order)
	if (!rm || !client) {
		fprintf(stderr, "streamsim: resource manager %p, IVRClientInternal_XXX %p\n", (void *)rm, client);
		return 1;
	}
	auto submit_set = (submit_set_t)(*(void ***)client)[SLOT_SUBMIT_SET];

	dev = open("/dev/video32", O_RDWR | O_NONBLOCK | O_CLOEXEC);
	int ion = open("/dev/ion", O_RDONLY | O_CLOEXEC);
	if (dev < 0 || ion < 0) {
		perror("decoder or ion");
		return 1;
	}
	v4l2_control c = {V4L2_CID_MPEG_VIDEO_DEC_DISPLAY_DELAY_ENABLE, 1};
	x(VIDIOC_S_CTRL, &c, "DISPLAY_DELAY_ENABLE");
	c = {V4L2_CID_MPEG_VIDEO_DEC_DISPLAY_DELAY, 0};
	x(VIDIOC_S_CTRL, &c, "DISPLAY_DELAY");
	v4l2_event_subscription sub = {};
	sub.type = V4L2_EVENT_SOURCE_CHANGE;
	if (x(VIDIOC_SUBSCRIBE_EVENT, &sub, "SUBSCRIBE SOURCE_CHANGE") < 0)
		return 1;
	v4l2_format f = {};
	f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	f.fmt.pix_mp.width = 1536; // vrlink's bound
	f.fmt.pix_mp.height = 6144;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_HEVC;
	f.fmt.pix_mp.num_planes = 1;
	if (x(VIDIOC_S_FMT, &f, "S_FMT OUTPUT") < 0)
		return 1;
	f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
	if (x(VIDIOC_S_FMT, &f, "S_FMT CAPTURE") < 0)
		return 1;
	v4l2_requestbuffers rb = {};
	rb.count = NOUT;
	rb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	rb.memory = V4L2_MEMORY_MMAP;
	if (x(VIDIOC_REQBUFS, &rb, "REQBUFS OUTPUT") < 0)
		return 1;
	uint8_t *in[NOUT];
	uint32_t inlen[NOUT];
	bool infree[NOUT];
	for (unsigned i = 0; i < rb.count; i++) {
		v4l2_plane p = {};
		v4l2_buffer b = {};
		b.index = i, b.type = rb.type, b.memory = V4L2_MEMORY_MMAP, b.m.planes = &p, b.length = 1;
		if (x(VIDIOC_QUERYBUF, &b, "QUERYBUF OUTPUT") < 0)
			return 1;
		in[i] = (uint8_t *)mmap(nullptr, p.length, PROT_READ | PROT_WRITE, MAP_SHARED, dev, p.m.mem_offset);
		inlen[i] = p.length;
		infree[i] = in[i] != MAP_FAILED;
	}
	int ot = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, ct = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	if (x(VIDIOC_STREAMON, &ot, "STREAMON OUTPUT") < 0)
		return 1;
	int ep = epoll_create1(EPOLL_CLOEXEC);
	epoll_event ee = {};
	ee.events = EPOLLIN | EPOLLPRI | EPOLLOUT;
	if (epoll_ctl(ep, EPOLL_CTL_ADD, dev, &ee) < 0)
		return 1;

	int capfd[NCAP];
	uint32_t caplen[NCAP];
	SharedTextureHandle_t handles[NCAP] = {};
	unsigned ncap = 0;
	std::deque<unsigned> held; // decoded frame buffers, oldest first; the newest is shown
	if (own)
		pthread_setname_np(pthread_self(), "vrlinkrunthread");
	const double t0 = now_s();
	double fps = 72;
	uint64_t sent = 0, decoded = 0, submits = 0, stalls = 0, frames_shown = 0;
	int32_t last_shown = -1;
	TrackedDevicePose_t poses[k_unMaxTrackedDeviceCount];
	Eye eye[2];
	for (int k = 0; k < 2; k++) {
		memcpy(eye[k].proj, PROJ[k], sizeof(eye[k].proj));
		memcpy(eye[k].inset, INSET[k], sizeof(eye[k].inset));
		memcpy(eye[k].extra, EXTRA[k], sizeof(eye[k].extra));
	}
	// driver_quest1 writes the head's pose there while vrlink reads it; the layer draws the controllers from it. (The first bench with "own" had none:
	// nobody read, 2026-12-25)
	const int hf = own ? open(Q1_HMD_POSE_PATH, O_RDWR | O_CLOEXEC) : -1;
	void *hm = hf >= 0 ? mmap(nullptr, sizeof(q1_hmd_pose), PROT_READ | PROT_WRITE, MAP_SHARED, hf, 0) : MAP_FAILED;
	auto *head = hm == MAP_FAILED ? nullptr : (q1_hmd_pose *)hm;
	if (own)
		printf("streamsim: the head's pose from driver_quest1: %s\n", head ? "asked for" : "none");
	while (now_s() - t0 < secs) {
		if (head) {
			timespec m;
			clock_gettime(CLOCK_MONOTONIC, &m);
			__atomic_store_n(&head->reader_ns, m.tv_sec * 1000000000ll + m.tv_nsec, __ATOMIC_RELAXED);
		}
		if (own) {
			VRCompositor()->WaitGetPoses(nullptr, 0, nullptr, 0);
			VRSystem()->GetDeviceToAbsoluteTrackingPose(VRCompositor()->GetTrackingSpace(), 0.03f, poses, k_unMaxTrackedDeviceCount);
		} else {
			VRCompositor()->WaitGetPoses(poses, k_unMaxTrackedDeviceCount, nullptr, 0);
		}
		const double t = now_s() - t0;
		// packets due by now, at the stream's rate, looping
		const uint64_t due = own ? sent + 1 : (uint64_t)(t * fps) + 1; // (own: one a frame)
		while (sent < due) {
			unsigned i = 0;
			while (i < rb.count && !infree[i])
				i++;
			if (i == rb.count) {
				stalls++;
				break;
			}
			size_t a = sent % naus;
			uint32_t len = (uint32_t)(au[a + 1] - au[a]);
			if (len > inlen[i]) {
				fprintf(stderr, "streamsim: access unit %zu is %u bytes, buffers %u\n", a, len, inlen[i]);
				return 1;
			}
			memcpy(in[i], s + au[a], len);
			v4l2_plane p = {};
			p.bytesused = len, p.length = inlen[i];
			v4l2_buffer b = {};
			b.index = i, b.type = rb.type, b.memory = V4L2_MEMORY_MMAP, b.m.planes = &p, b.length = 1;
			b.timestamp.tv_sec = (long)(sent / 1000000), b.timestamp.tv_usec = (long)(sent % 1000000);
			if (x(VIDIOC_QBUF, &b, "QBUF OUTPUT") < 0)
				return 1;
			infree[i] = false;
			sent++;
		}
		// the decoder's news
		epoll_event got[4];
		int n = epoll_wait(ep, got, 4, 0);
		for (int k = 0; k < n; k++) {
			v4l2_event ev;
			while ((got[k].events & EPOLLPRI) && ioctl(dev, VIDIOC_DQEVENT, &ev) == 0) {
				if (ev.type != V4L2_EVENT_SOURCE_CHANGE)
					continue;
				v4l2_format g = {};
				g.type = ct;
				if (x(VIDIOC_G_FMT, &g, "G_FMT CAPTURE") < 0)
					return 1;
				const uint32_t size = (g.fmt.pix_mp.plane_fmt[0].sizeimage + 4095) & ~4095u,
				               stride = g.fmt.pix_mp.plane_fmt[0].bytesperline;
				printf("streamsim: SOURCE_CHANGE after %.0f ms: %ux%u, stride %u, %u bytes\n", (now_s() - t0) * 1e3,
				       g.fmt.pix_mp.width, g.fmt.pix_mp.height, stride, size);
				x(VIDIOC_STREAMOFF, &ct, "STREAMOFF CAPTURE");
				v4l2_requestbuffers cr = {};
				cr.count = 0, cr.type = ct, cr.memory = V4L2_MEMORY_DMABUF;
				x(VIDIOC_REQBUFS, &cr, "REQBUFS CAPTURE 0");
				if (x(VIDIOC_S_FMT, &g, "S_FMT CAPTURE") < 0)
					return 1;
				cr.count = NCAP;
				if (x(VIDIOC_REQBUFS, &cr, "REQBUFS CAPTURE") < 0)
					return 1;
				held.clear();
				last_shown = -1;
				for (unsigned i = 0; i < cr.count; i++) {
					if (i >= ncap) { // a frame buffer, given to vrcompositor once
						ion_allocation_data al = {};
						al.len = size, al.align = 4096, al.heap_id_mask = 1u << 25;
						ion_fd_data fdd = {};
						if (ioctl(ion, ION_IOC_ALLOC, &al) < 0) {
							perror("ION alloc");
							return 1;
						}
						fdd.handle = al.handle;
						ioctl(ion, ION_IOC_SHARE, &fdd);
						ioctl(ion, ION_IOC_FREE, &al.handle);
						capfd[i] = fdd.fd;
						caplen[i] = size;
						DmabufAttributes_t at = {};
						at.unWidth = g.fmt.pix_mp.width, at.unHeight = g.fmt.pix_mp.height;
						at.unDepth = at.unMipLevels = at.unArrayLayers = at.unSampleCount = 1;
						at.unFormat = DRM_NV12, at.ulModifier = MOD_QCOM_COMPRESSED;
						at.unPlaneCount = 2; // as vrlink gives them (vrcompositor's layer: "pitch 1024, UV at 0")
						at.plane[0] = {0, stride, capfd[i]};
						at.plane[1] = {0, stride, capfd[i]};
						if (!rm->ImportDmabuf(VRApplication_Scene, &at, &handles[i])) {
							fprintf(stderr, "streamsim: ImportDmabuf of frame buffer %u failed\n", i);
							return 1;
						}
						ncap = i + 1;
					}
					v4l2_plane p = {};
					p.m.fd = capfd[i], p.length = caplen[i];
					v4l2_buffer b = {};
					b.index = i, b.type = ct, b.memory = V4L2_MEMORY_DMABUF, b.m.planes = &p, b.length = 1;
					if (x(VIDIOC_QBUF, &b, "QBUF CAPTURE") < 0)
						return 1;
				}
				if (x(VIDIOC_STREAMON, &ct, "STREAMON CAPTURE") < 0)
					return 1;
				printf("streamsim: %u frame buffers imported into vrcompositor\n", ncap);
			}
			for (;;) { // packet buffers back
				v4l2_plane p = {};
				v4l2_buffer b = {};
				b.type = ot, b.memory = V4L2_MEMORY_MMAP, b.m.planes = &p, b.length = 1;
				if (!(got[k].events & EPOLLOUT) || ioctl(dev, VIDIOC_DQBUF, &b) < 0)
					break;
				infree[b.index] = true;
			}
			for (;;) { // decoded frames
				v4l2_plane p = {};
				v4l2_buffer b = {};
				b.type = ct, b.memory = V4L2_MEMORY_DMABUF, b.m.planes = &p, b.length = 1;
				if (!ncap || !(got[k].events & EPOLLIN) || ioctl(dev, VIDIOC_DQBUF, &b) < 0)
					break;
				if (p.bytesused) {
					held.push_back(b.index);
					decoded++;
				} else {
					p.m.fd = capfd[b.index], p.length = caplen[b.index];
					x(VIDIOC_QBUF, &b, "QBUF CAPTURE (empty)");
				}
			}
		}
		// frames older than the last KEEP go back to the decoder (vrcompositor shows the newest)
		while (held.size() > KEEP) {
			unsigned i = held.front();
			held.pop_front();
			v4l2_plane p = {};
			p.m.fd = capfd[i], p.length = caplen[i];
			v4l2_buffer b = {};
			b.index = i, b.type = ct, b.memory = V4L2_MEMORY_DMABUF, b.m.planes = &p, b.length = 1;
			x(VIDIOC_QBUF, &b, "QBUF CAPTURE (again)");
		}
		if (held.empty()) {
			// no picture yet: an empty submit, as vrlink sends them (the shim's decoder sets the client's CAPTURE up
			// at once, at the size of the last session, only once the client has submitted: quest1_vdec.c boot_check)
			submit_set(client, 0, 0, nullptr, nullptr, nullptr, nullptr, nullptr, 0, t);
			continue;
		}
		const int32_t show = (int32_t)held.back();
		frames_shown += show != last_shown;
		last_shown = show;
		for (int k = 0; k < 2; k++) {
			eye[k].handle = handles[show];
			memcpy(eye[k].pose, &poses[k_unTrackedDeviceIndex_Hmd].mDeviceToAbsoluteTracking, sizeof(eye[k].pose));
		}
		uint32_t r = submit_set(client, show, ncap, handles, &eye[0], &eye[1], &BOUNDS[0], &BOUNDS[1], flags, t);
		if (r && submits < 5)
			fprintf(stderr, "streamsim: submit: %u\n", r);
		submits++;
		if (submits % 720 == 0)
			printf("streamsim: %.0f s: %llu packets, %llu frames decoded, %llu submits, %llu new pictures, %llu stalls\n",
			       t, (unsigned long long)sent, (unsigned long long)decoded, (unsigned long long)submits,
			       (unsigned long long)frames_shown, (unsigned long long)stalls);
	}
	printf("streamsim: done: %llu packets, %llu frames decoded, %llu submits, %llu new pictures, %llu packet stalls\n",
	       (unsigned long long)sent, (unsigned long long)decoded, (unsigned long long)submits,
	       (unsigned long long)frames_shown, (unsigned long long)stalls);
	VR_Shutdown();
	return 0;
}
