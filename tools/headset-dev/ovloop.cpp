// ovloop (test tool): makes and destroys dashboard overlays the way q1apps does, to find which call sequence makes
// vrcompositor 2.19.3 crash (docs/todo.md, "vrcompositor crashes after a few apps opened and closed through q1apps").
// Each cycle: CreateDashboardOverlay + overlay_setup + ShowDashboard, a Vulkan texture uploaded at ~30 Hz,
// optionally a thumbnail with SetOverlayRaw after 2 s (as q1apps' icon), then DestroyOverlay after LIFE seconds.
// Usage (as steamos, SteamVR running): ovloop CYCLES LIFE_S [thumb] [notex] [keepimg] [oneimg] [clear]
//   keepimg: the cycle's image is never destroyed (a new one each cycle); oneimg: one image for every cycle;
//   clear: ClearOverlayTexture, then 1 s, before DestroyOverlay; nodestroy: overlays left alive; noshow: no ShowDashboard;
//   sizes: each overlay's texture 8 px wider than the last; park: one overlay, its tab hidden (NoDashboardTab) between
//   cycles instead of destroyed; unshow: taken out of the dashboard (flags, hidden) 1 s before DestroyOverlay;
//   hide: HideOverlay (refused for a dashboard overlay: PermissionDenied) instead of DestroyOverlay, the overlay left to
//   the process exit (what src/v4l2shim/quest1_streamovr.c does in Steam's stream client); noshutdown: exit without
//   VR_Shutdown (as SDL's OpenVR driver)
// Build on the headset: g++ -std=c++17 -O2 -I<openvr headers> -I../../src/q1desktop -o ovloop ovloop.cpp
//   /opt/steamvr/bin/linuxarm64/libopenvr_api.so -ldl -lX11 -lXtst
#include "q1overlay.h"

int main(int argc, char **argv)
{
	g_prog = "ovloop";
	if (argc < 3) {
		fprintf(stderr, "usage: ovloop CYCLES LIFE_S [thumb] [notex]\n");
		return 2;
	}
	int cycles = atoi(argv[1]);
	double life = atof(argv[2]);
	bool thumb = false, tex = true, keepimg = false, oneimg = false, clear = false, nodestroy = false, noshow = false, sizes = false, park = false, unshow = false, hide = false, noshutdown = false;
	for (int i = 3; i < argc; i++) {
		thumb = thumb || !strcmp(argv[i], "thumb");
		tex = tex && strcmp(argv[i], "notex");
		keepimg = keepimg || !strcmp(argv[i], "keepimg");
		oneimg = oneimg || !strcmp(argv[i], "oneimg");
		clear = clear || !strcmp(argv[i], "clear");
		nodestroy = nodestroy || !strcmp(argv[i], "nodestroy");
		noshow = noshow || !strcmp(argv[i], "noshow");
		sizes = sizes || !strcmp(argv[i], "sizes");
		park = park || !strcmp(argv[i], "park");
		unshow = unshow || !strcmp(argv[i], "unshow");
		hide = hide || !strcmp(argv[i], "hide");
		noshutdown = noshutdown || !strcmp(argv[i], "noshutdown");
	}
	EVRInitError e = VRInitError_None;
	VR_Init(&e, VRApplication_Overlay);
	if (e != VRInitError_None) {
		fprintf(stderr, "ovloop: VR_Init: %d\n", (int)e);
		return 1;
	}
	const uint32_t W0 = 1280, H = 720;
	uint32_t W = W0;
	Gfx gfx;
	gfx_init(gfx, (VkDeviceSize)(W0 + 64) * H * 4);
	std::vector<uint8_t> px((size_t)(W0 + 64) * H * 4);
	std::vector<uint8_t> icon(64 * 64 * 4);
	for (size_t i = 0; i < icon.size(); i += 4)
		icon[i] = 200, icon[i + 1] = 80, icon[i + 2] = 40, icon[i + 3] = 255;
	std::vector<Surface> kept;
	Surface one;
	if (oneimg)
		surface_init(gfx, one, W, H, true);
	for (int c = 0; c < cycles; c++) {
		static char key[64];
		static VROverlayHandle_t ov = k_ulOverlayHandleInvalid, th = k_ulOverlayHandleInvalid;
		EVROverlayError oe = VROverlayError_None;
		if (park && ov != k_ulOverlayHandleInvalid) {
			// park: the overlay parked at the end of the last cycle comes back with a tab
			VROverlay()->SetOverlayFlag(ov, VROverlayFlags_NoDashboardTab, false);
			VROverlay()->SetOverlayName(ov, "ovloop again");
		} else {
			snprintf(key, sizeof(key), "quest1.ovloop.%d.%d", (int)getpid(), c);
			oe = VROverlay()->CreateDashboardOverlay(key, "ovloop", &ov, &th);
		}
		if (oe != VROverlayError_None) {
			fprintf(stderr, "ovloop: cycle %d: CreateDashboardOverlay: %d\n", c, (int)oe);
			break;
		}
		W = sizes ? W0 + 8 * (uint32_t)(c % 8) : W0; // sizes: each overlay's texture a little wider
		overlay_setup(ov, 2.0f, W, H);
		Surface fresh;
		if (!oneimg)
			surface_init(gfx, fresh, W, H, true);
		Surface &s = oneimg ? one : fresh;
		fprintf(stderr, "ovloop: cycle %d: overlay %llx, image %llx\n", c, (unsigned long long)ov,
		        (unsigned long long)(uint64_t)s.image);
		if (!noshow)
			VROverlay()->ShowDashboard(key);
		double t0 = now_s(), last = 0;
		bool thumbed = false;
		int frame = 0;
		while (now_s() - t0 < life) {
			double t = now_s();
			if (tex && t - last >= 1.0 / 30) {
				// a moving band, so rows change every upload as an app's would
				memset(px.data(), 0, px.size());
				uint32_t y0 = (frame * 7) % (H - 40);
				for (uint32_t y = y0; y < y0 + 40; y++)
					memset(px.data() + (size_t)y * W * 4, 0x80, (size_t)W * 4);
				if (upload(gfx, s, px.data(), W * 4, 0, H)) {
					VRVulkanTextureData_t vk;
					Texture_t tx = surface_texture(gfx, s, vk);
					VROverlay()->SetOverlayTexture(ov, &tx);
				}
				frame++;
				last = t;
			}
			if (thumb && !thumbed && t - t0 > 2) {
				EVROverlayError r = VROverlay()->SetOverlayRaw(th, icon.data(), 64, 64, 4);
				fprintf(stderr, "ovloop: cycle %d: thumbnail %d\n", c, (int)r);
				thumbed = true;
			}
			VREvent_t ev;
			while (VROverlay()->PollNextOverlayEvent(ov, &ev, sizeof(ev))) {
			}
			usleep(5000);
		}
		if (clear) {
			VROverlay()->ClearOverlayTexture(ov);
			usleep(1000000);
		}
		if (unshow) {
			// unshow: out of the dashboard (no tab, not visible in it, hidden), then 1 s, before DestroyOverlay
			VROverlay()->SetOverlayFlag(ov, VROverlayFlags_NoDashboardTab, true);
			VROverlay()->SetOverlayFlag(ov, VROverlayFlags_VisibleInDashboard, false);
			VROverlay()->HideOverlay(ov);
			usleep(1000000);
		}
		if (park) {
			// park: no tab, kept for the next cycle instead of destroyed
			VROverlay()->SetOverlayFlag(ov, VROverlayFlags_NoDashboardTab, true);
		} else if (hide) {
			VROverlay()->HideOverlay(ov);
		} else if (!nodestroy) {
			VROverlay()->DestroyOverlay(ov);
			ov = k_ulOverlayHandleInvalid;
		}
		if (keepimg || nodestroy || park || hide)
			kept.push_back(fresh);
		else if (!oneimg)
			surface_destroy(gfx, fresh);
		fprintf(stderr, "ovloop: cycle %d done (%d uploads)\n", c, frame);
		usleep(getenv("OVGAP") ? (useconds_t)(atof(getenv("OVGAP")) * 1e6) : 2000000); // between overlays
	}
	if (noshutdown)
		_exit(0);
	VR_Shutdown();
	return 0;
}
