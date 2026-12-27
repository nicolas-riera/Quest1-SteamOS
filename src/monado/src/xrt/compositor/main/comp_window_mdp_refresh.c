// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_refresh.c: part of comp_window_mdp.c (included there, not built alone):
// the panels' refresh rate, 72 Hz or, on panels that take them, 60, 80, 90 and 104 (quest1_refresh.h has the rules).

/*
 * vrcompositor's layer says with each frame which rate vrcompositor presents for (q1d_msg::hz, from the display mode
 * SteamVR's refresh rate setting chose). The files thread writes it to the kernel: that write waits for the display
 * engine's lock, which a change of rate holds for a vsync or two, so the vsync thread never does it. 104 Hz needs the
 * panels powered down and up, which only the vsync thread may do (it is the one that commits: a commit to panels being
 * powered down wedges mdss): panels_repower_locked. The vsync thread measures the period, and everything it times follows
 * mdp_period_ns().
 */
#define MDP_FB_SYSFS "/sys/class/graphics/fb0/"
#define MDP_STAT "/sys/kernel/debug/mdp/stat"
#define MDP_PANEL_TE "/sys/bus/spi/devices/spi12.0/control/te_timestamp" //!< CLOCK_MONOTONIC ns
#define MDP_REFRESH_DIR "/var/lib/q1-refresh"
//! There while the panels are on trial at a rate (quest1_refresh.h), which it names; quest1-frame-settings starts SteamVR at 72 then
#define MDP_REFRESH_TRIAL MDP_REFRESH_DIR "/trial"
//! There once this headset has been worn at the rate in its name
#define MDP_REFRESH_GOOD MDP_REFRESH_DIR "/good-%u"

static struct
{
	struct q1_refresh r; //!< the files thread's
	uint32_t want;       //!< by vrcompositor's layer (atomic)
	uint32_t hz;         //!< measured by the vsync thread (atomic)
	uint32_t rates[Q1D_RATES]; //!< the rates the panels take, 72 first, without those that failed (atomic)
	int on, worn;        //!< the panels are lit; the headset is worn (atomic)
	int changed;         //!< written to the kernel, which takes it after the next commit: one is needed (atomic)
	int tones;           //!< the panels are those quest1_tone.h was measured on (atomic)
	int repower;         //!< the vsync thread is to power the panels down and up (atomic, back to 0 once it has)
} mdp_refresh = {.hz = Q1D_HZ_BASE, .rates = {Q1D_HZ_BASE}};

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
refresh_mark(const char *path, uint32_t hz)
{
	mkdir(MDP_REFRESH_DIR, 0755);
	char v[8];
	const int n = snprintf(v, sizeof(v), "%u\n", hz);
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0 || write(fd, v, (size_t)n) != n || fsync(fd) != 0) {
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
refresh_good_path(char path[64], uint32_t hz)
{
	snprintf(path, 64, MDP_REFRESH_GOOD, hz);
}

static bool
refresh_write(const char *file, uint32_t hz)
{
	char v[8];
	const int n = snprintf(v, sizeof(v), "%u", hz);
	int fd = open(file, O_WRONLY | O_CLOEXEC);
	const bool ok = fd >= 0 && write(fd, v, (size_t)n) == n;
	U_LOG_W("mdp: refresh rate: %u Hz asked for (%s)%s%s", hz, strrchr(file, '/') + 1, ok ? "" : ": ",
	        ok ? "" : strerror(errno));
	close_fd(&fd);
	return ok;
}

//! For SteamVR's side, with the vsyncs: the rates left
static void
refresh_offer(const struct q1_refresh *r)
{
	uint32_t k = 0;
	for (uint32_t i = 0; i < r->n; i++) {
		if ((r->failed & 1u << i) == 0) {
			__atomic_store_n(&mdp_refresh.rates[k++], r->rates[i], __ATOMIC_RELAXED);
		}
	}
	for (; k < Q1D_RATES; k++) {
		__atomic_store_n(&mdp_refresh.rates[k], 0, __ATOMIC_RELAXED);
	}
}

static void
refresh_init(void)
{
	char info[2048], b[64], path[64];
	refresh_read(MDP_FB_SYSFS "msm_fb_panel_info", info, sizeof(info));
	// the panels keep their rate when Monado starts again. dynamic_fps says nothing while they are off: then the one they will
	// come up with
	refresh_read(MDP_FB_SYSFS "dynamic_fps", b, sizeof(b));
	if (atoi(b) <= 0) {
		refresh_read(MDP_FB_SYSFS "power_on_fps", b, sizeof(b));
	}
	__atomic_store_n(&mdp_refresh.tones, q1_tone_known(info), __ATOMIC_RELAXED);
	struct q1_refresh *r = &mdp_refresh.r;
	q1_refresh_start(r, info, (uint32_t)atoi(b), 0);
	for (uint32_t i = 1; i < r->n; i++) {
		refresh_good_path(path, r->rates[i]);
		r->trusted |= access(path, F_OK) == 0 ? 1u << i : 0;
	}
	refresh_offer(r);
	__atomic_store_n(&mdp_refresh.hz, q1_refresh_hz(r), __ATOMIC_RELAXED);
	U_LOG_W("mdp: refresh rate: %u Hz now, the panels take %u rate%s: %u %u %u %u %u", q1_refresh_hz(r), r->n, r->n > 1 ? "s" : "",
	        r->rates[0], r->rates[1], r->rates[2], r->rates[3], r->rates[4]);
}

//! Ten times a second, on the files thread.
static void
refresh_poll(void)
{
	struct q1_refresh *r = &mdp_refresh.r;
	if (r->n < 2) {
		return;
	}
	char b[2048], path[64];
	refresh_read(MDP_PANEL_TE, b, sizeof(b));
	const int64_t te = strtoll(b, NULL, 10);
	refresh_read(MDP_STAT, b, sizeof(b));
	const int64_t underruns = q1_refresh_underruns(b);
	const int64_t now = os_monotonic_get_ns();
	const uint32_t hz = __atomic_load_n(&mdp_refresh.hz, __ATOMIC_RELAXED), was = q1_refresh_hz(r);
	// (being powered down and up is being off)
	const bool on = __atomic_load_n(&mdp_refresh.repower, __ATOMIC_ACQUIRE) == 0 &&
	                __atomic_load_n(&mdp_refresh.on, __ATOMIC_RELAXED) != 0;
	const int todo = q1_refresh_step(r, now, __atomic_load_n(&mdp_refresh.want, __ATOMIC_RELAXED), hz, on,
	                                 __atomic_load_n(&mdp_refresh.worn, __ATOMIC_RELAXED) != 0, underruns, te);
	if (todo & Q1_REFRESH_TRIAL) {
		refresh_mark(MDP_REFRESH_TRIAL, q1_refresh_hz(r));
	}
	if (todo & Q1_REFRESH_FAIL) {
		U_LOG_E("mdp: refresh rate: %u Hz does not hold (the vsyncs come at %u Hz, %lld underruns, the panel's own signal %lld ms "
		        "ago): back to 72",
		        was, hz, (long long)underruns, (long long)((now - te) / U_TIME_1MS_IN_NS));
		refresh_good_path(path, was);
		unlink(path);
		refresh_offer(r);
	}
	if (todo & Q1_REFRESH_RESET) {
		U_LOG_E("mdp: refresh rate: the panels came up wrong at %u Hz (%lld underruns in all): down and up again, time %u", was,
		        (long long)underruns, r->misses > 0 ? r->misses : r->resets);
	}
	if (todo & Q1_REFRESH_REST) {
		U_LOG_E("mdp: refresh rate: no vsync at %u Hz after %d power-ups: 72 for %d s, then again (time %u of %d)", was,
		        Q1_REFRESH_MISSES + 1, (int)(Q1_REFRESH_REST_NS / U_TIME_1S_IN_NS), r->rests, Q1_REFRESH_RESTS);
	}
	if (todo & Q1_REFRESH_WRITE) {
		refresh_write(MDP_FB_SYSFS "dynamic_fps", q1_refresh_hz(r));
		__atomic_store_n(&mdp_refresh.changed, 1, __ATOMIC_RELEASE);
	}
	if (todo & Q1_REFRESH_POWER) {
		refresh_write(MDP_FB_SYSFS "power_on_fps", q1_refresh_hz(r));
		__atomic_store_n(&mdp_refresh.repower, 1, __ATOMIC_RELEASE);
	}
	if (todo & Q1_REFRESH_TRUST) {
		refresh_good_path(path, q1_refresh_hz(r));
		refresh_mark(path, q1_refresh_hz(r));
		unlink(MDP_REFRESH_TRIAL);
		U_LOG_W("mdp: refresh rate: %u Hz kept", q1_refresh_hz(r));
	}
}
