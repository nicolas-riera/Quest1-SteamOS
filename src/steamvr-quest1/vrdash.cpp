// vrdash [show|hide] [--wait S]: open or close the SteamVR dashboard without a controller.
// vrdash steam: open it on Steam's page. vrdash app NAME [--wait S]: on the window of that name (its overlay is q1apps', src/q1desktop),
// which may take S seconds to come.
// vrdash close: close it if it is open, as the system button does. For Encore, at a game's first frame (2026-12-24: the dashboard
// the game was started from stayed over it, and the game ran at 7 to 12 fps). `hide` no longer closes it since SteamVR 2.19
// (tools/headset-dev/README.md): the button is pressed, through our driver (controllers_xr.cpp, /tmp/quest1-ctrl-press).
// vrdash identify PID KEY MANIFEST: the process PID, which has not connected yet, is the application KEY of that manifest.
// vrdash launch KEY MANIFEST: SteamVR is told that this application starts now, as Steam tells it of its own games: it ends the app that is
// there, closes the dashboard and shows "Up next" with the name and the picture of the manifest until the application's first frame.
// vrdash hold KEY PID: says so again until the application's picture is there, as long as the process PID lives. SteamVR takes an application for
// started as soon as its process connects, and "Up next" went 5 s later: a Quest game connects 8 to 14 s before its first frame.
// vrdash end KEY: that start is over, or did not come to a picture ("Up next" would stay for a minute); the dashboard opens if no other
// application is there. SteamVR does so by itself 10 s after an app that destroyed its session before its process ended (2026-12-25).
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
#include "../memguard/q1_menuhold.h"
#include "dash_close.h"

#include <openvr.h>
#include <signal.h>
#include <sys/types.h>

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

// The manifest is given to SteamVR when it does not know this application, or when no application is named.
static bool add_manifest(vr::IVRApplications *apps, const char *manifest, const char *key)
{
	if (key && apps->IsApplicationInstalled(key))
		return true;
	apps->RemoveApplicationManifest(manifest);
	return !has_apps(manifest) || apps->AddApplicationManifest(manifest, false) == vr::VRApplicationError_None;
}

// The public call that a launcher makes before it starts an application (openvr.h). It asks the application that is there to end, and says
// so until it has; then SteamVR waits 60 s for the new one.
static int launch(vr::IVRApplications *apps, const char *manifest, const char *key)
{
	add_manifest(apps, manifest, key);
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(8);
	vr::EVRApplicationError e;
	do {
		e = apps->PerformApplicationPrelaunchCheck(key);
		if (e != vr::VRApplicationError_OldApplicationQuitting && e != vr::VRApplicationError_ApplicationAlreadyRunning)
			break;
		std::this_thread::sleep_for(kLook);
	} while (std::chrono::steady_clock::now() < until);
	printf("vrdash: %s starts: %d (%s)\n", key, int(e), apps->GetApplicationsErrorNameFromEnum(e));
	return e != vr::VRApplicationError_None;
}

// Ends by itself: at the first picture, with the process PID, with SteamVR, after 30 s, and after five answers that did not last (a SteamVR
// that decides otherwise some day is not argued with).
static int hold(vr::IVRApplications *apps, const char *key, pid_t pid)
{
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
	for (int said = 0; kill(pid, 0) == 0 && std::chrono::steady_clock::now() < until; std::this_thread::sleep_for(kLook)) {
		vr::VREvent_t event;
		while (vr::VRSystem() && vr::VRSystem()->PollNextEvent(&event, sizeof(event)))
			if (event.eventType == vr::VREvent_Quit)
				return 0;
		const vr::EVRSceneApplicationState state = apps->GetSceneApplicationState();
		if (state == vr::EVRSceneApplicationState_Starting)
			continue;
		if (state != vr::EVRSceneApplicationState_None || ++said > 5 ||
		    apps->PerformApplicationPrelaunchCheck(key) != vr::VRApplicationError_None)
			break;
	}
	return 0;
}

//! Its pages may stand still beside a PC game (q1_menuhold.h), again 15 s after somebody woke them: so right before each time it is asked for.
static void show(vr::IVROverlay *ov, const char *key)
{
	menuhold_wake();
	ov->ShowDashboard(key);
}

static int app_ended(vr::IVRApplications *apps, const char *key)
{
	apps->CancelApplicationLaunch(key);
	// its process is gone and SteamVR sees that a moment later, or it was asked to end and does so now
	const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	vr::EVRSceneApplicationState state;
	while (((state = apps->GetSceneApplicationState()) == vr::EVRSceneApplicationState_Quitting ||
		state == vr::EVRSceneApplicationState_Running || state == vr::EVRSceneApplicationState_Waiting) &&
	       std::chrono::steady_clock::now() < until)
		std::this_thread::sleep_for(kLook);
	printf("vrdash: %s ended, state %d\n", key, int(state));
	vr::IVROverlay *ov = vr::VROverlay(); // none: SteamVR went at the same time (it crashed here, 2026-12-26)
	if (ov && state == vr::EVRSceneApplicationState_None && !ov->IsDashboardVisible())
		show(ov, "");
	return 0;
}

// A connection to a SteamVR that runs: none of these two kinds starts it.
static vr::IVRApplications *connect(vr::EVRApplicationType type)
{
	vr::EVRInitError err = vr::VRInitError_None;
	vr::VR_Init(&err, type);
	if (err != vr::VRInitError_None) {
		fprintf(stderr, "vrdash: VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(err));
		return nullptr;
	}
	return vr::VRApplications();
}

static int identify(vr::IVRApplications *apps, const char *manifest, const char *key, uint32_t pid)
{
	const bool added = add_manifest(apps, manifest, key);
	if (!key)
		return !added;
	const vr::EVRApplicationError e = apps->IdentifyApplication(pid, key);
	printf("vrdash: process %u is %s: %d\n", pid, key, int(e));
	return e != vr::VRApplicationError_None;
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
	vr::IVRSettings *settings = vr::VRSettings();
	if (!settings)
		return 1;
	settings->RemoveKeyInSection(key, "preferredRefreshRate", &e);
	vr::VR_Shutdown();
	return e != vr::VRSettingsError_None;
}

// What our driver takes for a controller's (controllers_xr.cpp)
static bool simulate(const char *what)
{
	FILE *f = fopen(Q1_CTRL_PRESS, "w");
	if (!f) {
		perror("vrdash: " Q1_CTRL_PRESS);
		return false;
	}
	fputs(what, f);
	fclose(f);
	return true;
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
	if (!ov)
		return 1;
	bool open = ov->IsDashboardVisible();
	printf("vrdash: dashboard visible: %d\n", open);
	// only when it is open: the button would open a closed one
	if (open) {
		vr::IVRSystem *sys = vr::VRSystem();
		int presses = 0;
		// the right one: while a Quest game runs the left button is the game's (quest_game.h)
		open = !q1dash::Close(
		    [ov] { return ov->IsDashboardVisible(); },
		    [sys] {
			    const vr::TrackedDeviceIndex_t i = sys ? sys->GetTrackedDeviceIndexForControllerRole(vr::TrackedControllerRole_RightHand)
			                                           : vr::k_unTrackedDeviceIndexInvalid;
			    return i != vr::k_unTrackedDeviceIndexInvalid && sys->IsTrackedDeviceConnected(i);
		    },
		    [] { return simulate("right connected 6\n"); }, [&presses] { return simulate("right system 1 0.2\n") && ++presses; },
		    [](std::chrono::milliseconds t) { std::this_thread::sleep_for(t); }, [] { return std::chrono::steady_clock::now(); });
		printf("vrdash: dashboard visible: %d, after %d presses\n", open, presses);
	}
	vr::VR_Shutdown();
	return open;
}

int main(int argc, char **argv)
{
	// SteamVR's client takes a program with these for one of Steam's and waits 2.1 s for its key ("Timed out waiting for a good app key"),
	// each time that a game started from Steam called us (2026-12-25)
	for (const char *name : {"SteamAppId", "SteamGameId", "SteamOverlayGameId"})
		unsetenv(name);
	if (argc == 2 && !strcmp(argv[1], "close"))
		return close_dashboard();
	const std::string what = argc > 1 ? argv[1] : "";
	if ((what == "identify" && argc == 5) || (what == "manifest" && argc == 3) || (what == "launch" && argc == 4) ||
	    (what == "hold" && argc == 4) || (what == "end" && argc == 3)) {
		vr::IVRApplications *apps = connect(what == "end" ? vr::VRApplication_Background : vr::VRApplication_Utility);
		if (!apps)
			return 1;
		const int failed = what == "identify" ? identify(apps, argv[4], argv[3], uint32_t(strtoul(argv[2], nullptr, 10)))
				 : what == "manifest" ? identify(apps, argv[2], nullptr, 0)
				 : what == "launch"   ? launch(apps, argv[3], argv[2])
				 : what == "hold"     ? hold(apps, argv[2], pid_t(strtol(argv[3], nullptr, 10)))
						      : app_ended(apps, argv[2]);
		vr::VR_Shutdown();
		return failed;
	}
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
	if (!ov)
		return 1;
	if (!hide)
		menuhold_wake(); // (they may stand still beside a game)
	if (!hide && !app && wait_s > 0) {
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
		while (app && key.empty()) {
			for (int i = 0; i < 32 && key.empty(); i++) {
				const std::string k = "quest1.app." + std::to_string(i);
				char name[vr::k_unVROverlayMaxNameLength] = "";
				vr::VROverlayHandle_t h;
				if (ov->FindOverlay(k.c_str(), &h) == vr::VROverlayError_None &&
				    ov->GetOverlayName(h, name, sizeof(name)) && strcmp(name, app) == 0)
					key = k;
			}
			if (std::chrono::steady_clock::now() >= deadline)
				break;
			if (key.empty())
				std::this_thread::sleep_for(kLook);
		}
		if (!key.empty())
			show(ov, key.c_str());
		printf("vrdash: %s\n", key.empty() ? "no such window" : key.c_str());
		vr::VR_Shutdown();
		return key.empty();
	}
	printf("vrdash: dashboard visible: %d\n", ov->IsDashboardVisible());
	if (hide) {
		// the dashboard closes when a scene app asks for focus or on the system button; an overlay
		// app can only toggle it through the same call with a null key
		if (ov->IsDashboardVisible())
			show(ov, nullptr);
	} else {
		show(ov, "");
		// with --wait, vrdashboard may not take the call yet: ask again once a second until it shows
		auto asked = std::chrono::steady_clock::now();
		while (wait_s > 0 && !ov->IsDashboardVisible() && std::chrono::steady_clock::now() < deadline) {
			std::this_thread::sleep_for(kLook);
			if (std::chrono::steady_clock::now() - asked < std::chrono::seconds(1))
				continue;
			asked = std::chrono::steady_clock::now();
			if (!ov->IsDashboardVisible())
				show(ov, "");
		}
	}
	printf("vrdash: dashboard visible: %d\n", ov->IsDashboardVisible());
	vr::VR_Shutdown();
	return 0;
}