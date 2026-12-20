// vrdash [show|hide] [--wait S]: open or close the SteamVR dashboard without a controller.
// Build: see build.sh / tools/build-native.sh. Run as the SteamVR user with steamvr-q1 (LD_LIBRARY_PATH to
// libopenvr_api.so).
//
// show --wait S (2026-12-10): the units used to open the dashboard a fixed 25-30 s after vrdashboard started, the
// time Steam's VR UI took to come up on the slowest boot. With --wait, vrdash opens it as soon as Steam's main VR page
// has its overlay (key valve.steam.gamepadui.main: the "SteamVR" CEF target, docs/steam-quick-menu.md), checking once a
// second, and at the latest after S seconds (then as before: shown whatever is there).
#include <openvr.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

static const char *kSteamMain = "valve.steam.gamepadui.main";

int main(int argc, char **argv)
{
	bool hide = false;
	int wait_s = 0;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "hide") == 0)
			hide = true;
		else if (strcmp(argv[i], "--wait") == 0 && i + 1 < argc)
			wait_s = atoi(argv[++i]);
	}
	auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(wait_s);

	vr::EVRInitError err = vr::VRInitError_None;
	vr::VR_Init(&err, vr::VRApplication_Overlay);
	// vrserver may still be starting: with --wait, try again until the deadline
	while (err != vr::VRInitError_None && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::seconds(1));
		vr::VR_Init(&err, vr::VRApplication_Overlay);
	}
	if (err != vr::VRInitError_None) {
		fprintf(stderr, "vrdash: VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(err));
		return 1;
	}
	vr::IVROverlay *ov = vr::VROverlay();
	if (!hide && wait_s > 0) {
		int waited = 0;
		vr::VROverlayHandle_t h = vr::k_ulOverlayHandleInvalid;
		while (ov->FindOverlay(kSteamMain, &h) != vr::VROverlayError_None &&
		       std::chrono::steady_clock::now() < deadline) {
			std::this_thread::sleep_for(std::chrono::seconds(1));
			waited++;
		}
		printf("vrdash: Steam's VR page %s after %d s\n", h != vr::k_ulOverlayHandleInvalid ? "found" : "not found",
		       waited);
	}
	printf("vrdash: dashboard visible: %d\n", ov->IsDashboardVisible());
	if (hide) {
		// the dashboard closes when a scene app asks for focus or on the system button; an overlay
		// app can only toggle it through the same call with a null key
		if (ov->IsDashboardVisible())
			ov->ShowDashboard(nullptr);
	} else {
		ov->ShowDashboard("");
		// with --wait, vrdashboard may not take the call yet: ask again once a second until it shows
		while (wait_s > 0 && !ov->IsDashboardVisible() && std::chrono::steady_clock::now() < deadline) {
			std::this_thread::sleep_for(std::chrono::seconds(1));
			ov->ShowDashboard("");
		}
	}
	printf("vrdash: dashboard visible: %d\n", ov->IsDashboardVisible());
	vr::VR_Shutdown();
	return 0;
}