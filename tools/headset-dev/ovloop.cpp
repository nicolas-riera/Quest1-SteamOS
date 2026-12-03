// ovloop (test tool): makes and destroys dashboard overlays the way q1apps does, to find which call sequence makes
// vrcompositor 2.19.3 crash (docs/todo.md, "vrcompositor crashes after a few apps opened and closed through q1apps").
// Each cycle: CreateDashboardOverlay + overlay_setup + ShowDashboard, a Vulkan texture uploaded at ~30 Hz,
// optionally a thumbnail with SetOverlayRaw after 2 s (as q1apps' icon), then DestroyOverlay after LIFE seconds.
// Usage (as steamos, SteamVR running): ovloop CYCLES LIFE_S [thumb] [notex]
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
	bool thumb = false, tex = true;
	for (int i = 3; i < argc; i++) {
		thumb = thumb || !strcmp(argv[i], "thumb");
		tex = tex && strcmp(argv[i], "notex");
	}
	EVRInitError e = VRInitError_None;
	VR_Init(&e, VRApplication_Overlay);
	if (e != VRInitError_None) {
		fprintf(stderr, "ovloop: VR_Init: %d\n", (int)e);
		return 1;
	}
	const uint32_t W = 1280, H = 720;
	Gfx gfx;
	gfx_init(gfx, (VkDeviceSize)W * H * 4);
	std::vector<uint8_t> px((size_t)W * H * 4);
	std::vector<uint8_t> icon(64 * 64 * 4);
	for (size_t i = 0; i < icon.size(); i += 4)
		icon[i] = 200, icon[i + 1] = 80, icon[i + 2] = 40, icon[i + 3] = 255;
	for (int c = 0; c < cycles; c++) {
		char key[64];
		snprintf(key, sizeof(key), "quest1.ovloop.%d.%d", (int)getpid(), c);
		VROverlayHandle_t ov = k_ulOverlayHandleInvalid, th = k_ulOverlayHandleInvalid;
		EVROverlayError oe = VROverlay()->CreateDashboardOverlay(key, "ovloop", &ov, &th);
		if (oe != VROverlayError_None) {
			fprintf(stderr, "ovloop: cycle %d: CreateDashboardOverlay: %d\n", c, (int)oe);
			break;
		}
		overlay_setup(ov, 2.0f, W, H);
		Surface s;
		surface_init(gfx, s, W, H, true);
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
		VROverlay()->DestroyOverlay(ov);
		surface_destroy(gfx, s);
		fprintf(stderr, "ovloop: cycle %d done (%d uploads)\n", c, frame);
		usleep(2000000);
	}
	VR_Shutdown();
	return 0;
}
