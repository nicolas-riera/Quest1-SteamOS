// Performance overlay for Steam's quick menu ("Performance Overlay Level"), as a head-locked SteamVR overlay.
// On the Steam Frame that setting drives mangoapp inside gamescope (Steam writes <Steam>/config/mangohud.conf and runs
// `mangohudctl toggle reload_config`). gamescope does not run here (it needs Vulkan 1.3, docs/desktop.md): this reads the same
// file and shows the Frame's mangoapp itself (mangoapp.h), or, where it is not there or does not start, numbers of its own. Levels follow mangohud's presets, which Steam asks for when the
// client runs with STEAM_USE_MANGOAPP=1 STEAM_MANGOAPP_PRESETS_SUPPORTED=1 (device/holo-frame-perf.sh sets them):
//   0 hidden   1 FPS   2 + a frame's time and the GPU's in it, reprojection   3 + GPU/CPU load, clocks, temperatures   4 + RAM, battery, drops
// Without an application the frames are SteamVR's own, and what only an application has is left out.
// Where it is: over an application's window in VR (a flat game, q1apps), with that one's pictures, as gamescope lays it over a game on the Frame;
// anywhere else before the eyes, and there only with the quick menu's switch for it in VR on (SteamVR's setting perfcheck/perfGraphInHMD).
// Data: SteamVR's cumulative compositor stats (frames the application submitted, reprojected), its last frames' times and the
// kernel's own files (KGSL, cpufreq, thermal zones, /proc). Text is drawn with a 5x7 bitmap font into a small
// texture, the same one each time (src/q1desktop/q1gfx.h). Until 2026-12-29 it went to SteamVR as a file, which it keeps: 1.8 GB in an hour.
// Usage: q1-perfhud (as steamos, SteamVR running; retried by systemd). Env: PERFHUD_CONF (mangohud.conf path),
// PERFHUD_DIST (m, 1.0), PERFHUD_X, PERFHUD_Y (m, -0.28 / 0.22: top left of the view), PERFHUD_WIDTH (m, 0.26),
// PERFHUD_LEVEL (fixed level, ignores the file), PERFHUD_DEBUG=1.
// It also ends game launches that died before connecting to SteamVR (launch_watch.h): of our tools it is the one always
// connected, so this costs no process.
#include "frame_gpu.h"
#include "launch_watch.h"
#include "mangoapp.h"
#include "on_window.h"
#include "../q1desktop/app_frames.h"
#include "../q1desktop/q1gfx.h"

#include <openvr.h>

#include <dirent.h>
#include <signal.h>
#include <spawn.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// 5x7 glyphs, one byte per row (bit 4 = leftmost column): digits, capitals and the few signs the lines use
struct Glyph {
	char c;
	unsigned char r[7];
};
static const Glyph kFont[] = {
	{'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
	{'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
	{'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
	{'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
	{'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
	{'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}}, {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
	{'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}}, {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
	{'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}}, {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
	{'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}}, {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
	{'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}}, {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
	{'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}}, {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
	{'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}}, {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
	{'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
	{'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}}, {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
	{'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}}, {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
	{'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
	{'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}}, {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
	{'Y', {0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04}}, {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
	{'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}}, {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
	{'%', {0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03}}, {'/', {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}},
	{'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}}, {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
};

static const unsigned char *GlyphFor(char c)
{
	if (c >= 'a' && c <= 'z')
		c -= 32;
	for (const Glyph &g : kFont)
		if (g.c == c)
			return g.r;
	return nullptr; // space and anything else: blank
}

static const int kScale = 2, kCols = 24, kCellW = 6 * kScale, kCellH = 9 * kScale, kPad = 4, kMostLines = 16;

// BGRA, top-down
static void Render(const std::vector<std::string> &lines, int W, int H, std::vector<uint8_t> &px)
{
	px.assign((size_t)W * H * 4, 0);
	for (size_t i = 0; i < px.size(); i += 4) { // translucent black
		px[i + 3] = 150;
	}
	for (size_t li = 0; li < lines.size(); li++)
		for (size_t ci = 0; ci < lines[li].size() && (int)ci < kCols; ci++) {
			const unsigned char *g = GlyphFor(lines[li][ci]);
			if (!g)
				continue;
			for (int row = 0; row < 7; row++)
				for (int col = 0; col < 5; col++) {
					if (!(g[row] & (0x10 >> col)))
						continue;
					for (int sy = 0; sy < kScale; sy++)
						for (int sx = 0; sx < kScale; sx++) {
							int x = kPad + (int)ci * kCellW + col * kScale + sx;
							int y = kPad + (int)li * kCellH + row * kScale + sy;
							uint8_t *p = &px[((size_t)y * W + x) * 4];
							p[0] = p[1] = p[2] = p[3] = 255;
						}
				}
		}
}

static std::string ReadFile(const std::string &p)
{
	std::string s;
	if (FILE *f = fopen(p.c_str(), "r")) {
		char buf[256];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
			s.append(buf, n);
		fclose(f);
	}
	return s;
}

static double ReadNum(const std::string &p, double def = -1)
{
	std::string s = ReadFile(p);
	return s.empty() ? def : atof(s.c_str());
}

// Steam's level out of mangohud.conf: "preset=N" (presets supported), else guessed from what it enables
static int LevelFromConf(const std::string &conf, bool *exists)
{
	if (conf.empty()) {
		*exists = false;
		return 0;
	}
	*exists = true;
	int level = -1;
	size_t pos = 0;
	while (pos < conf.size()) {
		size_t e = conf.find('\n', pos);
		std::string line = conf.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
		pos = e == std::string::npos ? conf.size() : e + 1;
		if (line.compare(0, 7, "preset=") == 0)
			level = std::max(-1, atoi(line.c_str() + 7)); // the last one wins
		else if (line == "no_display")
			return 0;
	}
	if (level >= 0)
		return std::min(level, 4);
	if (conf.find("cpu_temp") != std::string::npos)
		return 4;
	if (conf.find("gpu_stats") != std::string::npos || conf.find("frame_timing=1") != std::string::npos)
		return 3;
	if (conf.find("fps_only") != std::string::npos)
		return 1;
	return 2;
}

struct Cpu {
	double idle = 0, total = 0;
};

static bool ReadCpu(Cpu &c)
{
	FILE *f = fopen("/proc/stat", "r");
	if (!f)
		return false;
	unsigned long long v[8] = {};
	int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
		       &v[7]);
	fclose(f);
	if (n < 4)
		return false;
	c.idle = v[3] + v[4];
	c.total = 0;
	for (int i = 0; i < 8; i++)
		c.total += v[i];
	return true;
}

static double Now()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// The GPU's busy share since the last call, in %.
// gpu_busy_percentage, read until 2026-12-15, is only refreshed by devfreq's polling: under the performance governor
// Monado sets while the panels are on it read 0 %, and with the panels off a random 0 or ~50 % (measured over 90 s at
// the panels' 56 %). The sum of gpu_clock_stats' levels reads the GPU's busy counters (busy microseconds since boot),
// as src/ksysgpu does.
static double GpuLoad()
{
	static double busy0 = -1, t0;
	std::string s = ReadFile("/sys/class/kgsl/kgsl-3d0/gpu_clock_stats");
	double busy = 0;
	for (const char *p = s.c_str();;) {
		char *e;
		double v = strtod(p, &e);
		if (e == p)
			break;
		busy += v;
		p = e;
	}
	double t = Now(), pct = 0;
	if (busy0 >= 0 && t > t0 && busy >= busy0)
		pct = std::min(100.0, (busy - busy0) / ((t - t0) * 1e4));
	busy0 = busy, t0 = t;
	return pct;
}

static std::string Fmt(const char *f, ...) __attribute__((format(printf, 1, 2)));
static std::string Fmt(const char *f, ...)
{
	char b[96];
	va_list ap;
	va_start(ap, f);
	vsnprintf(b, sizeof(b), f, ap);
	va_end(ap);
	return b;
}

// q1-perfhud --end-launch KEY PID: takes a dead launch's application over and leaves. The dashboard closes a launch with
// CancelApplicationLaunch, which ends "Starting" but keeps the dead pid (then the game still shows as running); vrserver
// drops an application's pid when that process disconnects, so a short-lived process of ours has to be that process.
static int EndLaunch(const char *key, uint32_t pid)
{
	EVRInitError err = VRInitError_None;
	VR_Init(&err, VRApplication_Background);
	if (err != VRInitError_None)
		return 1;
	IVRApplications *apps = VRApplications();
	if (apps->GetApplicationProcessId(key) == pid) { // nothing else started it meanwhile
		apps->CancelApplicationLaunch(key);
		EVRApplicationError e = apps->IdentifyApplication(getpid(), key);
		fprintf(stderr, "perfhud: %s ended before connecting to SteamVR (pid %u): closed (%d)\n", key, pid, (int)e);
	}
	VR_Shutdown();
	return 0;
}

static void WatchLaunches(LaunchWatch &w)
{
	static bool look = true; // the first time too: a launch may be older than this process
	VREvent_t ev;
	while (VRSystem()->PollNextEvent(&ev, sizeof(ev)))
		look |= ev.eventType == VREvent_SceneApplicationStateChanged;
	if (!look && w.key.empty())
		return;
	look = false;
	IVRApplications *apps = VRApplications();
	char starting[k_unMaxApplicationKeyLength] = "";
	if (apps->GetSceneApplicationState() == EVRSceneApplicationState_Starting)
		apps->GetStartingApplication(starting, sizeof(starting));
	const std::string key = *starting ? starting : w.key;
	if (!w.Step(starting, [&](const std::string &k) { return apps->GetApplicationProcessId(k.c_str()); },
	            [](uint32_t p) { return access(("/proc/" + std::to_string(p)).c_str(), F_OK) == 0; }))
		return;
	const std::string pid = std::to_string(w.pid);
	const char *argv[] = {"q1-perfhud", "--end-launch", key.c_str(), pid.c_str(), nullptr};
	pid_t child;
	if (posix_spawn(&child, "/proc/self/exe", nullptr, nullptr, (char **)argv, environ) != 0)
		perror("perfhud: --end-launch");
}

//! A tsens zone or the GPU's: 0.1 C
static double HottestOf(const std::vector<std::string> &zones)
{
	double t = 0;
	for (const std::string &z : zones)
		t = std::max(t, ReadNum(z, 0) / 10.0);
	return t;
}

//! What mangoapp reads of the chip, in the units of an AMD one
static void TellMangoApp(const std::vector<std::string> &socZones)
{
	const std::string gpu = "/sys/class/kgsl/kgsl-3d0/";
	MangoApp::Tell("gpu/gpu_busy_percent", (long long)(GpuLoad() + 0.5));
	MangoApp::Tell("gpu/hwmon/hwmon0/temp1_input", (long long)ReadNum(gpu + "temp", 0) * 100);
	MangoApp::Tell("gpu/hwmon/hwmon0/freq1_input", (long long)ReadNum(gpu + "devfreq/cur_freq", 0));
	MangoApp::Tell("gpu/mem_info_vram_used", (long long)ReadNum("/sys/class/kgsl/kgsl/page_alloc", 0));
	MangoApp::Tell("cpu_temp", (long long)(HottestOf(socZones) * 1000));
}

//! Where the overlay is, from the eyes: its top left corner, or for the bar of level 2 the middle of its upper edge
static void Place(VROverlayHandle_t ov, int level, float w, float h, float x, float y, float dist)
{
	const float left = level == 2 ? -w / 2 : x;
	const HmdMatrix34_t m = {{{1, 0, 0, left + w / 2}, {0, 1, 0, y - h / 2}, {0, 0, 1, -dist}}};
	VROverlay()->SetOverlayWidthInMeters(ov, w);
	VROverlay()->SetOverlayTransformTrackedDeviceRelative(ov, k_unTrackedDeviceIndex_Hmd, &m);
}

//! The quick menu's switch for the overlay in VR
static bool OverVr()
{
	static double asked = -9;
	static bool on;
	if (Now() - asked > 1) {
		asked = Now();
		EVRSettingsError e = VRSettingsError_None;
		const bool v = VRSettings()->GetBool(k_pch_Perf_Section, k_pch_Perf_PerfGraphInHMD_Bool, &e);
		on = e == VRSettingsError_None && v;
	}
	return on;
}

static void Show(Gfx &gfx, Surface &surf, VROverlayHandle_t ov, const uint8_t *px, int stride, int w, int h, VkDeviceSize most)
{
	if (!gfx.device)
		gfx_init(gfx, most);
	if (surf.width != (uint32_t)w || surf.height != (uint32_t)h) {
		direct_wait(gfx); // SteamVR's copy of the one before
		surface_destroy(gfx, surf);
		surface_init(gfx, surf, w, h, true);
		surf.see_through = true;
	}
	if (upload(gfx, surf, px, stride, 0, h)) {
		VRVulkanTextureData_t vk;
		Texture_t tex = surface_texture(gfx, surf, vk);
		VROverlay()->SetOverlayTexture(ov, &tex);
		direct_fence(gfx);
	}
}

int main(int argc, char **argv)
{
	g_prog = "perfhud";
	if (argc == 4 && !strcmp(argv[1], "--end-launch"))
		return EndLaunch(argv[2], (uint32_t)strtoul(argv[3], nullptr, 10));
	signal(SIGCHLD, SIG_IGN); // --end-launch's exit status is not needed
	// wait for SteamVR (a Background app starts nothing: VRApplication_Overlay would start vrserver in this cgroup)
	for (;;) {
		bool server = false, comp = false;
		if (DIR *d = opendir("/proc")) {
			while (dirent *de = readdir(d)) {
				char path[64], name[32] = "";
				snprintf(path, sizeof(path), "/proc/%s/comm", de->d_name);
				if (FILE *f = fopen(path, "r")) {
					if (fscanf(f, "%31s", name) == 1) {
						server |= !strcmp(name, "vrserver");
						comp |= !strcmp(name, "vrcompositor");
					}
					fclose(f);
				}
			}
			closedir(d);
		}
		if (server && comp)
			break;
		sleep(3);
	}
	sleep(10);
	EVRInitError err = VRInitError_None;
	VR_Init(&err, VRApplication_Background);
	if (err != VRInitError_None) {
		fprintf(stderr, "VR_Init: %s\n", VR_GetVRInitErrorAsEnglishDescription(err));
		return 1;
	}
	const bool debug = getenv("PERFHUD_DEBUG") != nullptr;
	const std::string confPath = getenv("PERFHUD_CONF") ? getenv("PERFHUD_CONF")
							    : "/home/steamos/.local/share/Steam/config/mangohud.conf";
	const int fixedLevel = getenv("PERFHUD_LEVEL") ? atoi(getenv("PERFHUD_LEVEL")) : -1;
	const float dist = getenv("PERFHUD_DIST") ? atof(getenv("PERFHUD_DIST")) : 1.0f;
	const float ox = getenv("PERFHUD_X") ? atof(getenv("PERFHUD_X")) : -0.28f;
	const float oy = getenv("PERFHUD_Y") ? atof(getenv("PERFHUD_Y")) : 0.22f;
	const float width = getenv("PERFHUD_WIDTH") ? atof(getenv("PERFHUD_WIDTH")) : 0.26f;

	VROverlayHandle_t ov;
	VROverlay()->CreateOverlay("quest1.perfhud", "Performance overlay", &ov);
	const int W = kCols * kCellW + 2 * kPad;
	VROverlay()->SetOverlayFlag(ov, VROverlayFlags_SortWithNonSceneOverlays, true);
	VROverlay()->SetOverlaySortOrder(ov, 90);
	VROverlay()->SetOverlayAlpha(ov, 1.0f);

	// sensors: the SoC's tsens zones (0.1 C) and the GPU's own (0.1 C). Not from /sys/class, where the unit shows mangoapp's
	std::vector<std::string> socZones;
	for (int z = 0; z < 64; z++) {
		const std::string zone = "/sys/devices/virtual/thermal/thermal_zone" + std::to_string(z);
		if (ReadFile(zone + "/type").compare(0, 14, "tsens_tz_senso") == 0)
			socZones.push_back(zone + "/temp");
	}

	bool shown = false, hidden = false; // hidden: for now, all of it is kept
	int level = 0, was = 0;
	size_t shownLines = 0;
	MangoApp mango;
	bool theirs = MangoApp::There(); // the Frame's overlay; false: ours
	int part[4] = {}, told = 0; // its window's part with something in it, since the level began
	uint32_t seen = 0;
	Cpu cpu0;
	ReadCpu(cpu0);
	Compositor_CumulativeStats prev = {};
	bool havePrev = false;
	uint32_t lastFrame = 0;
	double prevT = Now();
	std::string lastText;
	std::vector<uint8_t> px;
	Gfx gfx; // only once the overlay is shown: a graphics driver is a lot of memory for a program that mostly waits
	Surface surf;
	LaunchWatch launches;
	AppFramesReader apps;
	AppFramesReader::Window win;
	bool overVr = false;
	double nowhere = 0; // since when there is no place for it
	AppHudWriter onWindow; // q1apps shows it there
	for (;;) {
		// (mangoapp draws once for the frames of this time: 5 a second, as ours changed twice)
		usleep(level > 0 && theirs ? 200000 : 500000);
		WatchLaunches(launches);
		std::string conf;
		if (fixedLevel >= 0) {
			level = fixedLevel;
		} else {
			bool exists;
			conf = ReadFile(confPath);
			int nl = LevelFromConf(conf, &exists);
			(void)exists;
			if (nl != level) {
				fprintf(stderr, "perfhud: %s -> level %d\n", confPath.c_str(), nl);
				if (debug)
					fprintf(stderr, "%s\n", conf.c_str());
			}
			level = nl;
		}
		const AppFramesReader::Window before = win;
		win = level > 0 ? apps.Now() : AppFramesReader::Window();
		overVr = level > 0 && OverVr();
		const bool place = !win.overlay.empty() || overVr;
		if (place)
			nowhere = 0;
		else if (!nowhere)
			nowhere = Now();
		if (win.change != before.change || win.overlay != before.overlay) { // another window, or from one to the eyes: placed again, with its own frames
			std::fill(part, part + 4, 0);
			shownLines = 0, lastText.clear();
			told = 0, seen = 0;
			onWindow.Put(nullptr, 0, 0, 0, 0, 0, 0);
			if (shown && !hidden)
				VROverlay()->HideOverlay(ov);
			hidden = true;
		}
		if (!place && level > 0 && (shown || was) && Now() - nowhere < 10) { // (the dashboard closed for a moment: it is not started again for that)
			if (shown && !hidden)
				VROverlay()->HideOverlay(ov);
			hidden = true;
			continue;
		}
		if (level <= 0 || !place) {
			if (shown || was) {
				// from the start again, without the graphics driver and its memory
				onWindow.Put(nullptr, 0, 0, 0, 0, 0, 0);
				mango.Stop();
				VR_Shutdown();
				execv("/proc/self/exe", argv);
				return 1;
			}
			havePrev = false;
			continue;
		}

		if (theirs) {
			if (fixedLevel >= 0)
				conf = Fmt("preset=%d", level);
			if (level != was) {
				if (was)
					mango.Level(level), mango.Conf(conf);
				else
					theirs = mango.Start(conf, level);
				was = level, told = 0;
				std::fill(part, part + 4, 0);
			}
			if (theirs && !mango.Runs()) {
				fprintf(stderr, "perfhud: the Frame's overlay ended\n");
				theirs = false;
			}
			if (!theirs) {
				mango.Stop();
				VROverlay()->SetOverlayFlag(ov, VROverlayFlags_IsPremultiplied, false);
				continue;
			}
			if (told++ % 3 == 0)
				TellMangoApp(socZones);
			static Compositor_FrameTiming t[96];
			static MangoSeen f[96];
			t[0].m_nSize = sizeof(t[0]);
			const int n = VRCompositor() ? (int)std::min<uint32_t>(96, VRCompositor()->GetFrameTimings(t, 96)) : 0;
			for (int i = 0; i < n; i++)
				f[i] = {t[i].m_nFrameIndex, t[i].m_nNumFramePresents};
			const double hz = VRSystem()->GetFloatTrackedDeviceProperty(k_unTrackedDeviceIndex_Hmd, Prop_DisplayFrequency_Float);
			const uint32_t rate = (uint32_t)(hz + 0.5);
			if (told % 15 == 1)
				mango.Rate(rate);
			if (!win.overlay.empty()) {
				mango.Frames(apps.Frames(), win.pid ? win.pid : (uint32_t)getpid(), rate);
			} else {
				const uint32_t pid = VRApplications()->GetCurrentSceneProcessId();
				mango.Frames(MangoFrames(f, n, seen, hz), pid ? pid : (uint32_t)getpid(), rate);
			}
			usleep(50000); // (its picture for them)
			int w, h, stride, x0, y0, x1, y1;
			const uint8_t *p = mango.Picture(w, h, stride);
			if (told < 4 || !p || !MangoPart(p, stride, w, h, x0, y0, x1, y1)) // (its first ones may be the level's before, in this one's window)
				continue;
			if (!win.overlay.empty()) {
				int x, y;
				OnWindow(level, x1 - x0, win.w, x0, y0, x, y);
				onWindow.Put(p + (size_t)y0 * stride + x0 * 4, stride, x1 - x0, y1 - y0, x, y, win.change);
				if (debug)
					fprintf(stderr, "perfhud: %d x %d on %s at %d, %d\n", x1 - x0, y1 - y0, win.overlay.c_str(), x, y);
				continue;
			}
			// as large as it has been: a number with a digit less does not move the rest
			if (!part[2] || x0 < part[0] || y0 < part[1] || x1 > part[2] || y1 > part[3]) {
				const int all[4] = {part[2] ? std::min(x0, part[0]) : x0, part[2] ? std::min(y0, part[1]) : y0, std::max(x1, part[2]),
				                    std::max(y1, part[3])};
				std::copy(all, all + 4, part);
				const float m = level == 2 ? 0.0006f : 0.0009f;
				Place(ov, level, (part[2] - part[0]) * m, (part[3] - part[1]) * m, ox, oy, dist);
			}
			if (!shown)
				VROverlay()->SetOverlayFlag(ov, VROverlayFlags_IsPremultiplied, true);
			Show(gfx, surf, ov, p + (size_t)part[1] * stride + part[0] * 4, stride, part[2] - part[0], part[3] - part[1],
			     (VkDeviceSize)MangoSize(4).w * MangoSize(4).h * 4);
			if (!shown || hidden)
				VROverlay()->ShowOverlay(ov);
			shown = true, hidden = false;
			if (debug)
				fprintf(stderr, "perfhud: %d x %d at %d, %d; %d frames known\n", part[2] - part[0], part[3] - part[1], part[0], part[1], n);
			continue;
		}

		std::vector<std::string> L;
		double t = Now(), dt = t - prevT;
		prevT = t;
		Compositor_CumulativeStats st = {};
		bool haveStats = false;
		if (VRCompositor()) {
			VRCompositor()->GetCumulativeStats(&st, sizeof(st));
			haveStats = true;
		}
		// half a second at 104 Hz, and what a late turn of this loop needs more
		static Compositor_FrameTiming timing[96];
		static FrameAt frame[96];
		int frames = 0;
		if (haveStats) {
			timing[0].m_nSize = sizeof(timing[0]);
			frames = (int)std::min<uint32_t>(96, VRCompositor()->GetFrameTimings(timing, 96));
		}
		for (int i = 0; i < frames; i++)
			frame[i] = {timing[i].m_nFrameIndex, timing[i].m_flSystemTimeInSeconds};
		const double rate = RateOf(frame, frames, lastFrame), busy = GpuLoad();
		double fps = 0, reproj = 0, drops = 0;
		if (haveStats && havePrev && dt > 0 && st.m_nPid == prev.m_nPid) {
			double sub = (double)(st.m_nNumFrameSubmits - prev.m_nNumFrameSubmits);
			double pres = (double)(st.m_nNumFramePresents - prev.m_nNumFramePresents);
			fps = sub / dt;
			if (pres > 0)
				reproj = 100.0 * (st.m_nNumReprojectedFrames - prev.m_nNumReprojectedFrames) / pres;
			drops = (double)(st.m_nNumDroppedFrames - prev.m_nNumDroppedFrames);
		}
		const bool app = win.overlay.empty() && haveStats && st.m_nPid != 0;
		if (!app)
			fps = rate;
		if (!win.overlay.empty()) {
			const std::vector<uint64_t> f = apps.Frames();
			uint64_t all = 0;
			for (uint64_t ns : f)
				all += ns;
			fps = all ? f.size() * 1e9 / all : 0;
		}
		prev = st;
		havePrev = haveStats;
		L.push_back(Fmt("FPS %.0f", fps));
		if (level >= 2) {
			L.push_back(Fmt("FRAME %.1f MS", fps > 0 ? 1000.0 / fps : 0.0));
			L.push_back(Fmt("GPU %.1f MS", GpuMsAFrame(busy, fps)));
			if (app)
				L.push_back(Fmt("REPROJ %.0f%%", reproj));
		}
		if (level >= 3) {
			Cpu c1;
			double load = 0;
			if (ReadCpu(c1) && c1.total > cpu0.total)
				load = 100.0 * (1.0 - (c1.idle - cpu0.idle) / (c1.total - cpu0.total));
			cpu0 = c1;
			double gpuTemp = ReadNum("/sys/class/kgsl/kgsl-3d0/temp") / 10.0;
			L.push_back(Fmt("GPU %.0f%% %.0fMHZ %.0fC", busy,
					ReadNum("/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq", 0) / 1e6, gpuTemp));
			L.push_back(Fmt("CPU %.0f%% %.1f/%.1fGHZ %.0fC", load,
					ReadNum("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", 0) / 1e6,
					ReadNum("/sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq", 0) / 1e6, HottestOf(socZones)));
		}
		if (level >= 4) {
			double total = 0, avail = 0;
			if (FILE *f = fopen("/proc/meminfo", "r")) {
				char k[64];
				unsigned long v;
				while (fscanf(f, "%63s %lu kB", k, &v) == 2) {
					if (!strcmp(k, "MemTotal:"))
						total = v;
					else if (!strcmp(k, "MemAvailable:"))
						avail = v;
				}
				fclose(f);
			}
			L.push_back(Fmt("RAM %.0f/%.0f MB", (total - avail) / 1024, total / 1024));
			L.push_back(Fmt("BAT %.0f%% %.0fC", ReadNum("/sys/class/power_supply/battery/capacity", 0),
					ReadNum("/sys/class/power_supply/battery/temp", 0) / 10.0));
			L.push_back(Fmt("DROPPED %.0f", drops));
		}
		std::string text;
		for (const std::string &s : L)
			text += s + "\n";
		if (text != lastText) {
			lastText = text;
			L.resize(std::min<size_t>(L.size(), kMostLines));
			const int H = (int)L.size() * kCellH + 2 * kPad;
			Render(L, W, H, px);
			if (!win.overlay.empty()) {
				for (size_t i = 0; i < px.size(); i += 4) // the colours times their alpha: white on see-through black
					for (int k = 0; k < 3; k++)
						px[i + k] = px[i + k] * px[i + 3] / 255;
				onWindow.Put(px.data(), W * 4, W, H, 10, 10, win.change);
				continue;
			}
			Show(gfx, surf, ov, px.data(), W * 4, W, H, (VkDeviceSize)W * (kMostLines * kCellH + 2 * kPad) * 4);
			if (L.size() != shownLines) {
				shownLines = L.size();
				Place(ov, 0, width, width * H / W, ox, oy, dist);
			}
		}
		if (win.overlay.empty() && (!shown || hidden)) {
			VROverlay()->ShowOverlay(ov);
			shown = true, hidden = false;
		}
		if (debug)
			fprintf(stderr, "perfhud: level %d\n%s", level, text.c_str());
	}
}
