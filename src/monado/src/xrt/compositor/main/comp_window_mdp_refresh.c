// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_refresh.c: part of comp_window_mdp.c (included there, not built alone):
// the panels' refresh rate, 72 Hz or, on panels that take it, 90 (quest1_refresh.h has the rules).

/*
 * vrcompositor's layer says with each frame which rate vrcompositor presents for (q1d_msg::hz, from the display mode
 * SteamVR's refresh rate setting chose). The files thread writes it to the kernel: that write waits for the display
 * engine's lock, which a change of rate holds for a vsync or two, so the vsync thread never does it. The vsync thread
 * measures the period and everything it times follows mdp_period_ns().
 */
#define MDP_FB_SYSFS "/sys/class/graphics/fb0/"
#define MDP_STAT "/sys/kernel/debug/mdp/stat"
#define MDP_PANEL_TE "/sys/bus/spi/devices/spi12.0/control/te_timestamp" //!< CLOCK_MONOTONIC ns
#define MDP_REFRESH_DIR "/var/lib/q1-refresh"
//! There while the panels are on trial at 90 Hz (quest1_refresh.h); quest1-frame-settings starts SteamVR at 72 then
#define MDP_REFRESH_TRIAL MDP_REFRESH_DIR "/trial"
//! There once this headset has been worn at 90 Hz
#define MDP_REFRESH_GOOD MDP_REFRESH_DIR "/good"

static struct
{
	struct q1_refresh r; //!< the files thread's
	uint32_t want;       //!< by vrcompositor's layer (atomic)
	uint32_t hz;         //!< measured by the vsync thread (atomic)
	uint32_t high;       //!< the other rate the panels take, 0: none (atomic)
	int on, worn;        //!< the panels are lit; the headset is worn (atomic)
	int changed;         //!< written to the kernel, which takes it after the next commit: one is needed (atomic)
} mdp_refresh = {.hz = Q1D_HZ_BASE};

//! A period of the rate the panels run at, by its name (13.9 ms at 72 Hz, 11.1 at 90)
static int64_t
mdp_period_ns(void)
{
	return U_TIME_1S_IN_NS / __atomic_load_n(&mdp_refresh.hz, __ATOMIC_RELAXED);
}

//! A time measured at 72 Hz that is a share of the period, at the rate the panels run at
static float
mdp_of_period(float ms_at_72)
{
	return ms_at_72 * (float)Q1D_HZ_BASE / (float)__atomic_load_n(&mdp_refresh.hz, __ATOMIC_RELAXED);
}

static void
refresh_read(const char *path, char *buf, size_t size)
{
	ssize_t n = -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		n = read(fd, buf, size - 1);
		close(fd);
	}
	buf[n > 0 ? n : 0] = 0;
}

//! On the disk at once: what follows may be a hard power-off
static void
refresh_mark(const char *path)
{
	mkdir(MDP_REFRESH_DIR, 0755);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0 || fsync(fd) != 0) {
		U_LOG_W("mdp: refresh rate: cannot write %s: %s", path, strerror(errno));
	}
	close_fd(&fd);
	int dir = open(MDP_REFRESH_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dir >= 0) {
		fsync(dir);
	}
	close_fd(&dir);
}

static void
refresh_init(void)
{
	char b[2048];
	refresh_read(MDP_FB_SYSFS "msm_fb_panel_info", b, sizeof(b));
	const uint32_t high = q1_refresh_high(b);
	// the panels keep their rate when Monado starts again (empty while they are off)
	refresh_read(MDP_FB_SYSFS "dynamic_fps", b, sizeof(b));
	const uint32_t now = high != 0 && (uint32_t)atoi(b) == high ? high : Q1D_HZ_BASE;
	q1_refresh_start(&mdp_refresh.r, high, now, access(MDP_REFRESH_GOOD, F_OK) == 0);
	__atomic_store_n(&mdp_refresh.high, high, __ATOMIC_RELAXED);
	__atomic_store_n(&mdp_refresh.hz, now, __ATOMIC_RELAXED);
	U_LOG_W("mdp: refresh rate: %u Hz now, %s", now, high ? "90 can be asked for" : "the panels take no other");
}

//! Ten times a second, on the files thread.
static void
refresh_poll(void)
{
	struct q1_refresh *r = &mdp_refresh.r;
	if (r->high == 0) {
		return;
	}
	int64_t underruns = -1;
	char b[2048];
	refresh_read(MDP_PANEL_TE, b, sizeof(b));
	const int64_t te = strtoll(b, NULL, 10);
	if (r->asked == r->high) {
		refresh_read(MDP_STAT, b, sizeof(b));
		underruns = q1_refresh_underruns(b);
	}
	const int64_t now = os_monotonic_get_ns();
	const uint32_t hz = __atomic_load_n(&mdp_refresh.hz, __ATOMIC_RELAXED);
	const int todo = q1_refresh_step(r, now, __atomic_load_n(&mdp_refresh.want, __ATOMIC_RELAXED), hz,
	                                 __atomic_load_n(&mdp_refresh.on, __ATOMIC_RELAXED) != 0,
	                                 __atomic_load_n(&mdp_refresh.worn, __ATOMIC_RELAXED) != 0, underruns, te);
	if (todo & Q1_REFRESH_TRIED) {
		refresh_mark(MDP_REFRESH_TRIAL);
	}
	if (todo & Q1_REFRESH_FAIL) {
		U_LOG_E("mdp: refresh rate: %u Hz does not hold (the vsyncs come at %u Hz, %lld underruns, the panel's own signal %lld ms "
		        "ago): back to 72",
		        r->high, hz, (long long)underruns, (long long)((now - te) / U_TIME_1MS_IN_NS));
		unlink(MDP_REFRESH_GOOD);
		__atomic_store_n(&mdp_refresh.high, 0, __ATOMIC_RELAXED); // told to SteamVR's side with the vsyncs
	}
	if (todo & Q1_REFRESH_WRITE) {
		char v[8];
		const int n = snprintf(v, sizeof(v), "%u", r->asked);
		int fd = open(MDP_FB_SYSFS "dynamic_fps", O_WRONLY | O_CLOEXEC);
		const bool ok = fd >= 0 && write(fd, v, (size_t)n) == n;
		U_LOG_W("mdp: refresh rate: %s Hz asked for%s%s", v, ok ? "" : ": ", ok ? "" : strerror(errno));
		close_fd(&fd);
		__atomic_store_n(&mdp_refresh.changed, 1, __ATOMIC_RELEASE);
	}
	if (todo & Q1_REFRESH_TRUST) {
		refresh_mark(MDP_REFRESH_GOOD);
		unlink(MDP_REFRESH_TRIAL);
		U_LOG_W("mdp: refresh rate: %u Hz kept", r->high);
	}
}
