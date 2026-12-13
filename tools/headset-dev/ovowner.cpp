// ovowner (test tool): can a dashboard overlay be owned by one process and driven by another (docs/todo.md, q1apps'
// parking: "a helper process per app that owns its overlay and exits with the app")? Each cycle, this process (the
// driver, long-lived as q1apps) starts a holder (`ovowner hold KEY`: CreateDashboardOverlay, then waits for its stdin
// to close and exits without DestroyOverlay, so SteamVR destroys the overlay at the disconnect), finds the overlay by
// its key, sets it up, shows the dashboard on it, uploads a texture at ~30 Hz and polls its events for LIFE seconds,
// then closes the holder's stdin. Every call's error is printed once per cycle, and the events seen by type.
// Usage (as steamos, SteamVR running): ovowner CYCLES LIFE_S
// Build on the headset: g++ -std=c++17 -O2 -I<openvr headers> -I../../src/q1desktop -o ovowner ovowner.cpp
//   /opt/steamvr/bin/linuxarm64/libopenvr_api.so -ldl -lX11 -lXtst
#include "q1overlay.h"
#include <map>
#include <signal.h>
#include <sys/wait.h>

static int hold(const char *key)
{
	EVRInitError e = VRInitError_None;
	VR_Init(&e, VRApplication_Overlay);
	if (e != VRInitError_None) {
		fprintf(stderr, "ovowner hold: VR_Init: %d\n", (int)e);
		return 1;
	}
	VROverlayHandle_t ov = k_ulOverlayHandleInvalid, th = k_ulOverlayHandleInvalid;
	EVROverlayError oe = VROverlay()->CreateDashboardOverlay(key, "ovowner", &ov, &th);
	// textures (SetOverlayTexture, SetOverlayRaw) are refused to another process (PermissionDenied) unless it is the
	// overlay's rendering process; flags, name, size and ShowDashboard are not
	if (oe == VROverlayError_None && getenv("OVRPID")) {
		uint32_t pid = (uint32_t)getppid();
		EVROverlayError r1 = VROverlay()->SetOverlayRenderingPid(ov, pid);
		EVROverlayError r2 = VROverlay()->SetOverlayRenderingPid(th, pid);
		fprintf(stderr, "ovowner hold: rendering pid %u: %d %d\n", pid, (int)r1, (int)r2);
	}
	printf("%d %llx %llx\n", (int)oe, (unsigned long long)ov, (unsigned long long)th);
	fflush(stdout);
	char c;
	while (read(0, &c, 1) > 0) {
	}
	if (getenv("OVRAW")) {
		// OVRAW: the driver's texture replaced by a 1x1 raw picture of this process before it exits
		static const uint8_t clear_px[4] = {0, 0, 0, 0};
		EVROverlayError r = VROverlay()->SetOverlayRaw(ov, (void *)clear_px, 1, 1, 4);
		fprintf(stderr, "ovowner hold: raw 1x1 before the exit: %d\n", (int)r);
		usleep(1500000);
	}
	fprintf(stderr, "ovowner hold: %s exits\n", key);
	_exit(0); // no DestroyOverlay, no VR_Shutdown: SteamVR destroys the overlay at the disconnect
}

#define CHECK(call) \
	do { \
		EVROverlayError _r = (call); \
		if (_r != VROverlayError_None && !errs[#call]++) \
			fprintf(stderr, "ovowner: cycle %d: %s: %s\n", c, #call, VROverlay()->GetOverlayErrorNameFromEnum(_r)); \
	} while (0)

int main(int argc, char **argv)
{
	g_prog = "ovowner";
	if (argc == 3 && !strcmp(argv[1], "hold"))
		return hold(argv[2]);
	if (argc < 3) {
		fprintf(stderr, "usage: ovowner CYCLES LIFE_S | ovowner hold KEY\n");
		return 2;
	}
	signal(SIGPIPE, SIG_IGN);
	int cycles = atoi(argv[1]);
	double life = atof(argv[2]);
	EVRInitError e = VRInitError_None;
	VR_Init(&e, VRApplication_Overlay);
	if (e != VRInitError_None) {
		fprintf(stderr, "ovowner: VR_Init: %d\n", (int)e);
		return 1;
	}
	const uint32_t W = 1280, H = 720;
	Gfx gfx;
	gfx_init(gfx, (VkDeviceSize)W * H * 4);
	std::vector<uint8_t> px((size_t)W * H * 4);
	std::vector<uint8_t> icon(64 * 64 * 4);
	for (size_t i = 0; i < icon.size(); i += 4)
		icon[i] = 40, icon[i + 1] = 80, icon[i + 2] = 200, icon[i + 3] = 255;
	for (int c = 0; c < cycles; c++) {
		std::map<std::string, int> errs;
		char key[64];
		snprintf(key, sizeof(key), "quest1.ovowner.%d.%d", (int)getpid(), c);
		int in[2], out[2];
		if (pipe(in) || pipe(out))
			die("pipe");
		pid_t pid = fork();
		if (pid == 0) {
			dup2(in[0], 0);
			dup2(out[1], 1);
			close(in[1]);
			close(out[0]);
			execl("/proc/self/exe", "ovowner", "hold", key, (char *)nullptr);
			_exit(127);
		}
		close(in[0]);
		close(out[1]);
		char line[128] = {0};
		ssize_t n = read(out[0], line, sizeof(line) - 1);
		close(out[0]);
		int oe = -1;
		unsigned long long hov = 0, hth = 0;
		if (n <= 0 || sscanf(line, "%d %llx %llx", &oe, &hov, &hth) != 3 || oe != 0) {
			fprintf(stderr, "ovowner: cycle %d: holder failed (%s)\n", c, line);
			break;
		}
		VROverlayHandle_t ov = k_ulOverlayHandleInvalid, th = k_ulOverlayHandleInvalid;
		CHECK(VROverlay()->FindOverlay(key, &ov));
		th = (VROverlayHandle_t)hth; // the thumbnail has no key of its own: the holder's handle
		fprintf(stderr, "ovowner: cycle %d: holder %d made %llx (found %llx), thumb %llx\n", c, (int)pid, hov,
		        (unsigned long long)ov, hth);
		CHECK(VROverlay()->SetOverlayWidthInMeters(ov, 2.0f));
		CHECK(VROverlay()->SetOverlayInputMethod(ov, VROverlayInputMethod_Mouse));
		HmdVector2_t scale = {(float)W, (float)H};
		CHECK(VROverlay()->SetOverlayMouseScale(ov, &scale));
		CHECK(VROverlay()->SetOverlayFlag(ov, VROverlayFlags_SendVRDiscreteScrollEvents, true));
		CHECK(VROverlay()->SetOverlayName(ov, "ovowner driven"));
		CHECK(VROverlay()->SetOverlayRaw(th, icon.data(), 64, 64, 4));
		VROverlay()->ShowDashboard(key);
		Surface s;
		surface_init(gfx, s, W, H, true);
		std::map<uint32_t, int> evs;
		double t0 = now_s(), last = 0;
		int frame = 0;
		while (now_s() - t0 < life) {
			double t = now_s();
			if (t - last >= 1.0 / 30) {
				memset(px.data(), 0, px.size());
				uint32_t y0 = (frame * 7) % (H - 40);
				for (uint32_t y = y0; y < y0 + 40; y++)
					memset(px.data() + (size_t)y * W * 4, 0x80, (size_t)W * 4);
				if (upload(gfx, s, px.data(), W * 4, 0, H)) {
					VRVulkanTextureData_t vk;
					Texture_t tx = surface_texture(gfx, s, vk);
					CHECK(VROverlay()->SetOverlayTexture(ov, &tx));
				}
				frame++;
				last = t;
			}
			VREvent_t ev;
			while (VROverlay()->PollNextOverlayEvent(ov, &ev, sizeof(ev)))
				evs[ev.eventType]++;
			usleep(5000);
		}
		std::string el;
		for (auto &kv : evs)
			el += " " + std::string(VRSystem()->GetEventTypeNameFromEnum((EVREventType)kv.first)) + "x" +
			      std::to_string(kv.second);
		fprintf(stderr, "ovowner: cycle %d: %d uploads, events:%s\n", c, frame, el.empty() ? " none" : el.c_str());
		close(in[1]); // the holder exits: SteamVR destroys the overlay
		int st;
		waitpid(pid, &st, 0);
		usleep(1500000);
		VROverlayHandle_t again = k_ulOverlayHandleInvalid;
		EVROverlayError fe = VROverlay()->FindOverlay(key, &again);
		fprintf(stderr, "ovowner: cycle %d: holder gone, overlay %s\n", c,
		        fe == VROverlayError_None ? "STILL THERE" : "gone");
		direct_wait(gfx);
		surface_destroy(gfx, s); // the texture SteamVR may still hold: what q1apps would do with a closed app's image
		usleep(1000000);
	}
	VR_Shutdown();
	return 0;
}
