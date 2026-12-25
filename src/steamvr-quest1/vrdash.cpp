// vrdash [show|hide] [--wait S]: open or close the SteamVR dashboard without a controller.
// vrdash steam: open it on Steam's page. vrdash app NAME: on the window of that name (its overlay is q1apps', src/q1desktop).
// vrdash close: close it if it is open, as the system button does. For Encore, at a game's first frame (2026-12-24: the dashboard
// the game was started from stayed over it, and the game ran at 7 to 12 fps). `hide` no longer closes it since SteamVR 2.19
// (tools/headset-dev/README.md): the button is pressed, through our driver (controllers_xr.cpp, /tmp/quest1-ctrl-press).
// vrdash identify PID KEY MANIFEST: the process PID, which has not connected yet, is the application KEY of that manifest.
// vrdash manifest PATH: SteamVR reads our manifest again (its entries for Encore's games), or forgets it when it has none.
// vrdash forget KEY: the refresh rate that SteamVR keeps for that application goes (an uninstalled game's: driver_quest1 wrote it).
// Build: see build.sh / tools/build-native.sh. Run as the SteamVR user with steamvr-q1 (LD_LIBRARY_PATH to
// libopenvr_api.so).
//
// show --wait S (2026-12-10): the units used to open the dashboard a fixed 25-30 s after vrdashboard started, the
// time Steam's VR UI took to come up on the slowest boot. With --wait, vrdash opens it as soon as Steam's main VR page
// has its overlay (key valve.steam.gamepadui.main: the "SteamVR" CEF target, docs/steam-quick-menu.md), and at the latest
// after S seconds (then as before: shown whatever is there). Looked at every 50 ms since 2026-12-21 (once a second
// before, up to 1 s more of the boot's black); the dashboard is still asked for once a second at most.
#include <openvr.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#ifndef Q1_CTRL_PRESS
#define Q1_CTRL_PRESS "/tmp/quest1-ctrl-press"
#endif

static const char *kSteamMain = "valve.steam.gamepadui.main";
static constexpr std::chrono::milliseconds kLook{50};

static bool has_apps(const char *manifest)
{
	std::ifstream in(manifest);
	const std::string text{std::istreambuf_iterator<char>(in), {}};
	return text.find("\"app_key\"") != std::string::npos;
}

// identify and manifest: a utility's connection, which does not start SteamVR
static int applications(const char *manifest, const char *key, uint32_t pid)
{
	vr::EVRInitError err = vr::VRInitError_None;
	vr::VR_Init(&err, vr::VRApplication_Utility);
	if (err != vr::VRInitError_None) {
		fprintf(stderr, "vrdash: VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(err));
		return 1;
	}
	vr::IVRApplications *apps = vr::VRApplications();
	int failed = 0;
	// SteamVR reads a manifest when it is added: again when this one is new to it or changed
	if (!key || !apps->IsApplicationInstalled(key)) {
		apps->RemoveApplicationManifest(manifest);
		if (has_apps(manifest))
			failed = apps->AddApplicationManifest(manifest, false) != vr::VRApplicationError_None;
	}
	if (key) {
		const vr::EVRApplicationError e = apps->IdentifyApplication(pid, key);
		failed = e != vr::VRApplicationError_None;
		printf("vrdash: process %u is %s: %d\n", pid, key, int(e));
	}
	vr::VR_Shutdown();
	return failed;
}

static int forget_rate(const char *key)
{
	vr::EVRInitError err = vr::VRInitError_None;
	vr::VR_Init(&err, vr::VRApplication_Utility);
	if (err != vr::VRInitError_None) {
		fprintf(stderr, "vrdash: VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(err));
		return 1;
	}
	vr::EVRSettingsError e = vr::VRSettingsError_None;
	vr::VRSettings()->RemoveKeyInSection(key, "preferredRefreshRate", &e);
	vr::VR_Shutdown();
	return e != vr::VRSettingsError_None;
}

static int close_dashboard()
{
	vr::EVRInitError err = vr::VRInitError_None;
	vr::VR_Init(&err, vr::VRApplication_Background);
	if (err != vr::VRInitError_None) {
		fprintf(stderr, "vrdash: VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(err));
		return 1;
	}
	vr::IVROverlay *ov = vr::VROverlay();
	bool open = ov->IsDashboardVisible();
	printf("vrdash: dashboard visible: %d\n", open);
	// only when it is open: the button would open a closed one
	if (open) {
		FILE *f = fopen(Q1_CTRL_PRESS, "w");
		if (!f) {
			perror("vrdash: " Q1_CTRL_PRESS);
		} else {
			// the right one: while a Quest game runs the left button is the game's (quest_game.h)
			fputs("right connected 2\nright system 1 0.2\n", f);
			fclose(f);
			const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
			while ((open = ov->IsDashboardVisible()) && std::chrono::steady_clock::now() < until)
				std::this_thread::sleep_for(kLook);
			printf("vrdash: dashboard visible: %d\n", open);
		}
	}
	vr::VR_Shutdown();
	return open;
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "close"))
		return close_dashboard();
	if (argc == 5 && !strcmp(argv[1], "identify"))
		return applications(argv[4], argv[3], uint32_t(strtoul(argv[2], nullptr, 10)));
	if (argc == 3 && !strcmp(argv[1], "manifest"))
		return applications(argv[2], nullptr, 0);
	if (argc == 3 && !strcmp(argv[1], "forget"))
		return forget_rate(argv[2]);
	bool hide = false, steam = false;
	const char *app = nullptr;
	int wait_s = 0;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "hide") == 0)
			hide = true;
		else if (strcmp(argv[i], "steam") == 0)
			steam = true;
		else if (strcmp(argv[i], "app") == 0 && i + 1 < argc)
			app = argv[++i];
		else if (strcmp(argv[i], "--wait") == 0 && i + 1 < argc)
			wait_s = atoi(argv[++i]);
	}
	auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(wait_s);

	vr::EVRInitError err = vr::VRInitError_None;
	vr::VR_Init(&err, vr::VRApplication_Overlay);
	// vrserver may still be starting: with --wait, try again until the deadline
	while (err != vr::VRInitError_None && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		vr::VR_Init(&err, vr::VRApplication_Overlay);
	}
	if (err != vr::VRInitError_None) {
		fprintf(stderr, "vrdash: VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(err));
		return 1;
	}
	vr::IVROverlay *ov = vr::VROverlay();
	if (!hide && wait_s > 0) {
		const auto from = std::chrono::steady_clock::now();
		vr::VROverlayHandle_t h = vr::k_ulOverlayHandleInvalid;
		while (ov->FindOverlay(kSteamMain, &h) != vr::VROverlayError_None &&
		       std::chrono::steady_clock::now() < deadline)
			std::this_thread::sleep_for(kLook);
		printf("vrdash: Steam's VR page %s after %.1f s\n", h != vr::k_ulOverlayHandleInvalid ? "found" : "not found",
		       std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count());
	}
	if (steam || app) {
		std::string key = steam ? kSteamMain : "";
		for (int i = 0; app && i < 32 && key.empty(); i++) {
			const std::string k = "quest1.app." + std::to_string(i);
			char name[vr::k_unVROverlayMaxNameLength] = "";
			vr::VROverlayHandle_t h;
			if (ov->FindOverlay(k.c_str(), &h) == vr::VROverlayError_None &&
			    ov->GetOverlayName(h, name, sizeof(name)) && strcmp(name, app) == 0)
				key = k;
		}
		if (!key.empty())
			ov->ShowDashboard(key.c_str());
		printf("vrdash: %s\n", key.empty() ? "no such window" : key.c_str());
		vr::VR_Shutdown();
		return key.empty();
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
		auto asked = std::chrono::steady_clock::now();
		while (wait_s > 0 && !ov->IsDashboardVisible() && std::chrono::steady_clock::now() < deadline) {
			std::this_thread::sleep_for(kLook);
			if (std::chrono::steady_clock::now() - asked < std::chrono::seconds(1))
				continue;
			asked = std::chrono::steady_clock::now();
			if (!ov->IsDashboardVisible())
				ov->ShowDashboard("");
		}
	}
	printf("vrdash: dashboard visible: %d\n", ov->IsDashboardVisible());
	vr::VR_Shutdown();
	return 0;
}