// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_panels.c: part of comp_window_mdp.c (included there, not built alone):
// brightness, the panels' factory calibration, the panels' power and the proximity sensor.

/*
 * Brightness and the panels' factory calibration.
 *
 * The user's brightness is SteamVR's display brightness (steamvr/analogGain: the dashboard's Video settings, Steam's
 * quick menu), which driver_quest1 writes to MDP_BRIGHTNESS_FILE in percent (linear light, 2-100). It used to drive
 * the backlight, but the two OLED panels drift apart at low backlight levels (user, 2026-11-07: the right eye
 * dimmer), while they match at full drive, where Meta calibrated them. So the backlight stays at QUEST1_BRIGHTNESS
 * (default 255) and the brightness is a gain in each panel's display engine colour stage (DSPP PCC, one per
 * DSI/panel, applied by the MDP to every frame at no GPU cost).
 *
 * The same per-panel PCC gains also equalise the two panels' white (colour and luminance) from Meta's factory data,
 * /persist/calibration/display/<left|right>/<panel serial>.uniformity (read only): "UNIF" then 23 floats, of which
 * [0..8] are the panel's RGB -> XYZ matrix (rows X, Y, Z, linear light, full drive) and [9] its white luminance
 * (cd/m2). Both panels are driven to the same white, the mean of their native whites, scaled so no channel exceeds
 * full drive: per-channel gains of 1-2 %. A diagonal gain is exact in linear light and in the panels' gamma-encoded
 * space alike (g^(1/2.2)), which is where PCC works. The rest of the calibration (the per-pixel .mura files) would
 * need a GPU pass on every frame, which frames shown without re-projection don't get.
 */
#define MDP_BRIGHTNESS_FILE "/tmp/quest1-brightness"
//! "on" to lift the darkest levels (quest1_black_lift.h), written by driver_quest1 from its setting reduceBlackSmear
#define MDP_BLACK_LIFT_FILE "/tmp/quest1-black-lift"
#define MDP_CALIB_DIR "/persist/calibration/display"
#define MDP_PCC_ONE 32768.0f //!< PCC coefficient for a gain of 1 (MDSS v1.7)

static float panel_gain[2][3] = {{1, 1, 1}, {1, 1, 1}}; //!< per-channel linear gain, [0] left eye, [1] right eye
static float brightness_set = -1.0f;                    //!< the brightness percent last applied
static uint32_t tone_hz;                                //!< the rate whose tones the panels have (apply_tone), 0 none yet

//! Reads one panel's uniformity file: its RGB -> XYZ matrix scaled by its white luminance.
static bool
read_uniformity(const char *side, double m[9])
{
	char dir[96];
	snprintf(dir, sizeof(dir), MDP_CALIB_DIR "/%s", side);
	DIR *d = opendir(dir);
	if (d == NULL) {
		return false;
	}
	bool ok = false;
	struct dirent *e;
	while (!ok && (e = readdir(d)) != NULL) {
		size_t n = strlen(e->d_name);
		if (n < 12 || strcmp(e->d_name + n - 11, ".uniformity") != 0) {
			continue;
		}
		char path[384];
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		unsigned char b[96];
		FILE *f = fopen(path, "rb");
		if (f == NULL) {
			continue;
		}
		size_t got = fread(b, 1, sizeof(b), f);
		fclose(f);
		if (got != sizeof(b) || memcmp(b, "UNIF", 4) != 0) {
			continue;
		}
		float v[23];
		memcpy(v, b + 4, sizeof(v));
		if (!(v[9] > 10.0f && v[9] < 1000.0f)) {
			continue;
		}
		for (int i = 0; i < 9; i++) {
			m[i] = (double)v[i] * v[9];
		}
		ok = true;
	}
	closedir(d);
	return ok;
}

static bool
invert3(const double m[9], double r[9])
{
	double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
	             m[2] * (m[3] * m[7] - m[4] * m[6]);
	if (fabs(det) < 1e-9) {
		return false;
	}
	r[0] = (m[4] * m[8] - m[5] * m[7]) / det;
	r[1] = (m[2] * m[7] - m[1] * m[8]) / det;
	r[2] = (m[1] * m[5] - m[2] * m[4]) / det;
	r[3] = (m[5] * m[6] - m[3] * m[8]) / det;
	r[4] = (m[0] * m[8] - m[2] * m[6]) / det;
	r[5] = (m[2] * m[3] - m[0] * m[5]) / det;
	r[6] = (m[3] * m[7] - m[4] * m[6]) / det;
	r[7] = (m[1] * m[6] - m[0] * m[7]) / det;
	r[8] = (m[0] * m[4] - m[1] * m[3]) / det;
	return true;
}

//! panel_gain from the factory calibration (left at 1 when it is missing or looks wrong).
static void
load_panel_calibration(void)
{
	static const char *sides[2] = {"left", "right"};
	double m[2][9], inv[2][9], w[3] = {0, 0, 0}, g[2][3], top = 0;
	for (int p = 0; p < 2; p++) {
		if (!read_uniformity(sides[p], m[p]) || !invert3(m[p], inv[p])) {
			U_LOG_W("mdp: no panel calibration for the %s eye: panels not equalised", sides[p]);
			return;
		}
		for (int r = 0; r < 3; r++) {
			w[r] += 0.5 * (m[p][r * 3] + m[p][r * 3 + 1] + m[p][r * 3 + 2]);
		}
	}
	for (int p = 0; p < 2; p++) {
		for (int c = 0; c < 3; c++) {
			g[p][c] = inv[p][c * 3] * w[0] + inv[p][c * 3 + 1] * w[1] + inv[p][c * 3 + 2] * w[2];
			top = fmax(top, g[p][c]);
		}
	}
	for (int p = 0; p < 2; p++) {
		for (int c = 0; c < 3; c++) {
			if (!(g[p][c] / top > 0.8 && g[p][c] / top <= 1.0)) {
				U_LOG_W("mdp: panel calibration out of range (%s %d: %.3f): panels not equalised", sides[p], c,
				        g[p][c] / top);
				return;
			}
		}
	}
	for (int p = 0; p < 2; p++) {
		for (int c = 0; c < 3; c++) {
			panel_gain[p][c] = (float)(g[p][c] / top);
		}
	}
	U_LOG_W("mdp: panel calibration: left eye gains %.4f %.4f %.4f, right eye %.4f %.4f %.4f", panel_gain[0][0],
	        panel_gain[0][1], panel_gain[0][2], panel_gain[1][0], panel_gain[1][1], panel_gain[1][2]);
}

/*
 * Files the vsync thread used to read or write itself (the brightness and standby flags, the test knobs, the
 * snapshot trigger, the pose age for driver_quest1), now read and written by a normal thread of their own: under
 * Steam's load a plain unlink() of the snapshot trigger in /tmp took 4-5 ms now and then in the middle of a tick,
 * and the commit came after the vsync (2026-11-09, late-commit log). The vsync thread only reads this memory.
 */
#define MDP_FILES_PERIOD_MS 100
#define MDP_SNAP_TRIGGER "/tmp/quest1-snap-monado"
//! Remote Play spectator: q1apps asks for the copies with this file (see spect_tick)
#define SPECT_TRIGGER "/tmp/quest1-spectator"
static struct
{
	pthread_mutex_t lock; //!< perf and reproj; the vsync thread only try-locks it
	char perf[64], reproj[160];
	bool reproj_exists;
	int standby;           //!< MDP_STANDBY exists (atomic)
	int brightness_x100;   //!< the brightness setting * 100 (atomic)
	int black_lift;        //!< MDP_BLACK_LIFT_FILE says "on" (atomic)
	int snap;              //!< the snapshot trigger exists (atomic)
	int spect;             //!< SPECT_TRIGGER exists (atomic)
	unsigned long age_seq; //!< pose age for driver_quest1: the vsync thread sets age_ms, then bumps this
	double age_ms;
} mdp_files = {.lock = PTHREAD_MUTEX_INITIALIZER, .brightness_x100 = 10000};

static float
brightness_from_file(void);

static void
read_text(const char *path, char *buf, size_t size, bool *exists)
{
	buf[0] = 0;
	FILE *f = fopen(path, "r");
	if (exists != NULL) {
		*exists = f != NULL;
	}
	if (f != NULL) {
		size_t n = fread(buf, 1, size - 1, f);
		fclose(f);
		buf[n] = 0;
	}
}

//! For driver_quest1's pose prediction, written by the files thread
static void
pose_age_tell(double ms)
{
	mdp_files.age_ms = ms;
	__atomic_add_fetch(&mdp_files.age_seq, 1, __ATOMIC_RELEASE);
}

//! What the big cores' floor stands at: the panels are lit, a Quest game runs (set_cpu_floor)
static struct
{
	pthread_mutex_t lock;
	bool on, game;
} cpu_floor = {.lock = PTHREAD_MUTEX_INITIALIZER};

//! The big cores' lowest clock while the panels show the VR stack, and a Quest game's (quest1_cpu_floor.h)
static void
set_cpu_floor(const bool *on, const bool *game)
{
	pthread_mutex_lock(&cpu_floor.lock);
	const bool was_on = cpu_floor.on, had_game = cpu_floor.game;
	cpu_floor.on = on != NULL ? *on : was_on;
	cpu_floor.game = game != NULL ? *game : had_game;
	// the panels' own changes always write: whatever else wrote there meanwhile
	if ((on != NULL || (cpu_floor.on && cpu_floor.game != had_game)) &&
	    q1_cpu_floor("/sys/devices/system/cpu", cpu_floor.on, cpu_floor.game) < 0) {
		U_LOG_W("mdp: cannot set the big cores' lowest clock: %s", strerror(errno));
	}
	pthread_mutex_unlock(&cpu_floor.lock);
}

static void
mdp_files_poll(void)
{
	char perf[sizeof(mdp_files.perf)], reproj[sizeof(mdp_files.reproj)], lift[8];
	bool reproj_exists;
	read_text("/tmp/quest1-perf", perf, sizeof(perf), NULL);
	read_text("/tmp/quest1-reproj", reproj, sizeof(reproj), &reproj_exists);
	pthread_mutex_lock(&mdp_files.lock);
	memcpy(mdp_files.perf, perf, sizeof(perf));
	memcpy(mdp_files.reproj, reproj, sizeof(reproj));
	mdp_files.reproj_exists = reproj_exists;
	pthread_mutex_unlock(&mdp_files.lock);
	__atomic_store_n(&mdp_files.standby, access(MDP_STANDBY, F_OK) == 0, __ATOMIC_RELAXED);
	__atomic_store_n(&mdp_files.brightness_x100, (int)(brightness_from_file() * 100.0f + 0.5f), __ATOMIC_RELAXED);
	read_text(MDP_BLACK_LIFT_FILE, lift, sizeof(lift), NULL);
	__atomic_store_n(&mdp_files.black_lift, strncmp(lift, "on", 2) == 0, __ATOMIC_RELAXED);
	__atomic_store_n(&mdp_files.snap, access(MDP_SNAP_TRIGGER, F_OK) == 0, __ATOMIC_RELAXED);
	__atomic_store_n(&mdp_files.spect, access(SPECT_TRIGGER, F_OK) == 0, __ATOMIC_RELAXED);
	refresh_poll();
	const bool game = q1_quest_game(MDP_QUEST_GAME, "/proc");
	set_cpu_floor(NULL, &game);
	static unsigned long written;
	unsigned long seq = __atomic_load_n(&mdp_files.age_seq, __ATOMIC_ACQUIRE);
	if (seq != written) {
		// for driver_quest1's pose prediction (ReadPoseAge): "<sequence> <ms>", replaced atomically
		written = seq;
		FILE *af = fopen("/run/monado/quest1-pose-age.tmp", "w");
		if (af != NULL) {
			fprintf(af, "%lu %.2f\n", seq, mdp_files.age_ms);
			fclose(af);
			chmod("/run/monado/quest1-pose-age.tmp", 0644);
			rename("/run/monado/quest1-pose-age.tmp", "/run/monado/quest1-pose-age");
		}
	}
}

static void *
mdp_files_thread(void *arg)
{
	(void)arg;
	struct sched_param sp = {0};
	pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
	pthread_setname_np(pthread_self(), "Quest1 files");
	for (;;) {
		os_nanosleep(MDP_FILES_PERIOD_MS * U_TIME_1MS_IN_NS);
		mdp_files_poll();
	}
	return NULL;
}

static void
mdp_files_start(void)
{
	mdp_files_poll();
	pthread_t th;
	if (pthread_create(&th, NULL, mdp_files_thread, NULL) == 0) {
		pthread_detach(th);
	} else {
		U_LOG_E("mdp: cannot start the files thread");
	}
}

//! The brightness setting in percent (1-100), 100 without one (mdp_files' copy).
static float
brightness_wanted(void)
{
	return (float)__atomic_load_n(&mdp_files.brightness_x100, __ATOMIC_RELAXED) / 100.0f;
}

static float
brightness_from_file(void)
{
	FILE *f = fopen(MDP_BRIGHTNESS_FILE, "r");
	if (f != NULL) {
		float pct = 0;
		int n = fscanf(f, "%f", &pct);
		fclose(f);
		if (n == 1 && pct >= 1.0f && pct <= 100.0f) {
			return pct;
		}
	}
	return 100.0f;
}

static void
write_backlight(int level)
{
	int fd = open("/sys/class/leds/lcd-backlight/brightness", O_WRONLY | O_CLOEXEC);
	if (fd < 0) {
		return;
	}
	char buf[8];
	int n = snprintf(buf, sizeof(buf), "%d", level);
	if (write(fd, buf, n) < 0) {
		U_LOG_W("mdp: cannot set the backlight: %s", strerror(errno));
	}
	close(fd);
}

//! Programs both panels' PCC: their calibration gains times the brightness (taken at the next commit).
static void
apply_pcc(struct mdp_target *t, float pct)
{
	float k = powf(pct / 100.0f, 1.0f / 2.2f); // PCC works on gamma-encoded values
	if (t->fade_ns != 0) { // SteamVR's first picture comes up after the boot logo
		const int64_t now = os_monotonic_get_ns();
		if (t->fade_dark && q1_fade_dark(now - t->fade_ns, __atomic_load_n(&mdp_refresh.hz, __ATOMIC_RELAXED),
		                                 __atomic_load_n(&mdp_refresh.want, __ATOMIC_RELAXED))) {
			// (still dark)
		} else if (t->fade_dark) {
			t->fade_dark = false;
			t->fade_ns = now;
		}
		const int64_t since = now - t->fade_ns;
		k *= t->fade_dark ? 0 : q1_fade_in(since);
		if (!t->fade_dark && since >= Q1_FADE_IN_NS) {
			t->fade_ns = 0;
		}
	}
	// The left DSPP drives the framebuffer's left half, which is the right eye's panel (the fb is turned by 180
	// degrees).
	static const uint32_t split[2] = {MDSS_PP_SPLIT_RIGHT_ONLY, MDSS_PP_SPLIT_LEFT_ONLY};
	for (int eye = 0; eye < 2; eye++) {
		struct mdp_pcc_data_v1_7 d;
		struct msmfb_mdp_pp pp;
		memset(&d, 0, sizeof(d));
		memset(&pp, 0, sizeof(pp));
		d.r.r = (uint32_t)lroundf(MDP_PCC_ONE * k * powf(panel_gain[eye][0], 1.0f / 2.2f));
		d.g.g = (uint32_t)lroundf(MDP_PCC_ONE * k * powf(panel_gain[eye][1], 1.0f / 2.2f));
		d.b.b = (uint32_t)lroundf(MDP_PCC_ONE * k * powf(panel_gain[eye][2], 1.0f / 2.2f));
		pp.op = mdp_op_pcc_cfg;
		pp.data.pcc_cfg_data.version = mdp_pcc_v1_7;
		pp.data.pcc_cfg_data.block = MDP_LOGICAL_BLOCK_DISP_0;
		pp.data.pcc_cfg_data.ops = MDP_PP_OPS_WRITE | MDP_PP_OPS_ENABLE | split[eye];
		pp.data.pcc_cfg_data.cfg_payload = &d;
		if (ioctl(t->fb_fd, MSMFB_MDP_PP, &pp) < 0) {
			U_LOG_W("mdp: cannot set the panels' colour gains: %s", strerror(errno));
			return;
		}
	}
	brightness_set = pct;
}

//! Programs both panels' last table (PGC) with the tones of the rate they run at (quest1_tone.h): the light of 72 Hz (taken at the
//! next commit). After the PCC, so the brightness and the colour gains are in what it is given.
static void
apply_tone(struct mdp_target *t)
{
	const uint32_t hz = __atomic_load_n(&mdp_refresh.tones, __ATOMIC_RELAXED) != 0
	                        ? __atomic_load_n(&mdp_refresh.hz, __ATOMIC_RELAXED)
	                        : Q1D_HZ_BASE;
	if (hz == tone_hz) {
		return;
	}
	tone_hz = hz;
	static uint32_t table[3][Q1_TONE_LEN];
	const bool on = q1_tone_table(hz, table);
	// (the display engine's order: green, blue, red. The driver copies the table even to turn it off)
	struct mdp_pgc_lut_data_v1_7 d = {.len = Q1_TONE_LEN, .c0_data = table[1], .c1_data = table[2], .c2_data = table[0]};
	struct msmfb_mdp_pp pp;
	memset(&pp, 0, sizeof(pp));
	pp.op = mdp_op_lut_cfg;
	pp.data.lut_cfg_data.lut_type = mdp_lut_pgc;
	pp.data.lut_cfg_data.data.pgc_lut_data.version = mdp_pgc_v1_7;
	pp.data.lut_cfg_data.data.pgc_lut_data.block = MDP_LOGICAL_BLOCK_DISP_0;
	pp.data.lut_cfg_data.data.pgc_lut_data.flags = MDP_PP_OPS_WRITE | (on ? MDP_PP_OPS_ENABLE : MDP_PP_OPS_DISABLE);
	pp.data.lut_cfg_data.data.pgc_lut_data.cfg_payload = &d;
	if (ioctl(t->fb_fd, MSMFB_MDP_PP, &pp) < 0) {
		U_LOG_W("mdp: cannot set the panels' tones for %u Hz: %s", hz, strerror(errno));
		return;
	}
	U_LOG_W("mdp: the panels' tones: %u Hz, %s", hz, on ? "made those of 72" : "as they are");
}

/*!
 * mdss brings the panels back at its default backlight (127 of 255) on every unblank, while the
 * LED class keeps showing the last value written: rewriting that same value does nothing. Write
 * a different level first, then QUEST1_BRIGHTNESS (default 255). One level drives both panels
 * (the dual-DSI panel's backlight DCS command is broadcast). Then the PCC gains (brightness).
 */
static void
set_brightness(struct mdp_target *t)
{
	const char *e = getenv("QUEST1_BRIGHTNESS");
	int level = e ? atoi(e) : 255;
	if (level <= 0 || level > 255) {
		level = 255;
	}
	write_backlight(level > 1 ? level - 1 : 2);
	write_backlight(level);
	apply_pcc(t, brightness_wanted());
	tone_hz = 0; // (the display engine was off: once more)
	apply_tone(t);
}

//! Follows the setting while the panels are on (twice a second), and their rate at once. Call with vsync_thread's mutex held.
static void
poll_brightness_locked(struct mdp_target *t)
{
	static int64_t last_ns;
	int64_t now = os_monotonic_get_ns();
	if (t->unblanked) {
		apply_tone(t);
	}
	if (t->unblanked && t->fade_ns != 0) {
		apply_pcc(t, brightness_wanted());
		return;
	}
	if (!t->unblanked || now - last_ns < 500 * U_TIME_1MS_IN_NS) {
		return;
	}
	last_ns = now;
	float pct = brightness_wanted();
	if (pct != brightness_set) {
		apply_pcc(t, pct);
		U_LOG_W("mdp: brightness %.0f %%", pct);
	}
}

//! The MDP's display kernel thread ("mdss_fb0") to MDP_DISPLAY_KTHREAD_RT_PRIO. The kernel starts it when the panels
//! are powered on, at FIFO 16, so this runs after each unblank.
static void
boost_display_kthread(void)
{
	DIR *d = opendir("/proc");
	if (d == NULL) {
		return;
	}
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] < '1' || e->d_name[0] > '9') {
			continue;
		}
		char path[300], comm[32] = {0};
		snprintf(path, sizeof(path), "/proc/%s/comm", e->d_name);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			continue;
		}
		ssize_t n = read(fd, comm, sizeof(comm) - 1);
		close(fd);
		if (n > 0 && strcmp(comm, "mdss_fb0\n") == 0) {
			struct sched_param sp = {.sched_priority = MDP_DISPLAY_KTHREAD_RT_PRIO};
			int r = sched_setscheduler(atoi(e->d_name), SCHED_FIFO, &sp);
			U_LOG_W("mdp: display kernel thread %s: SCHED_FIFO %d %s", e->d_name, MDP_DISPLAY_KTHREAD_RT_PRIO,
			        r == 0 ? "ok" : strerror(errno));
		}
	}
	closedir(d);
}

/*!
 * Panels on while frames come in, off otherwise: when the last app goes away
 * the compositor stops presenting and the display engine would keep scanning
 * out the last frame (OLED burn-in). The GPU runs at full clock only while
 * showing frames; msm-adreno-tz never ramps up without Android's services.
 * Call with vsync_thread's mutex held.
 */
static void
set_panels_locked(struct mdp_target *t, bool on);

static bool
commit_black_locked(struct mdp_target *t);

/*!
 * Take the panels over from the boot animation's held frame (MDP_SPLASH_HOLD), if it still holds them: they stay
 * lit for our first frame, or are blanked here (@p blank: the headset is not worn).
 * Call with vsync_thread's mutex held.
 */
static void
take_splash_locked(struct mdp_target *t, bool blank)
{
	if (t->splash_done) {
		return;
	}
	t->splash_done = true;
	int fd = open(MDP_SPLASH_HOLD, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		return;
	}
	struct stat st;
	bool faded = false;
	if (!blank) {
		// the logo goes dark first (quest1_splash_fade.h)
		int f = open(Q1_FADE_FILE, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (f >= 0) {
			close(f);
			for (int ms = 0; !faded && ms < Q1_FADE_WAIT_MS; ms += 4) {
				os_nanosleep(4 * U_TIME_1MS_IN_NS);
				faded = access(Q1_FADE_FILE, F_OK) != 0;
			}
			unlink(Q1_FADE_FILE);
		}
	}
	// q1splash holds the lock during playback and while changing panel power.
	if (flock(fd, LOCK_EX) == 0 && fstat(fd, &st) == 0 && st.st_nlink > 0) {
		unlink(MDP_SPLASH_HOLD);
		unlink(MDP_SPLASH_OFF);
		U_LOG_W("mdp: panels taken over from the boot animation%s", blank ? ", headset not worn: off" : "");
		if (faded) {
			// Powered down here, up again by set_panels_locked, both in the dark. Since the bootloader the panels run on its timings: the kernel
			// took them over lit (its "continuous splash") and writes its own, prefetch included, with the first change of rate: an
			// underrun of both interfaces 33 ms after it, and the owner saw the whole screen flash white, at that one only (2026-12-27).
			// After a power-up they are the kernel's from the start.
			if (ioctl(t->fb_fd, FBIOBLANK, FB_BLANK_HSYNC_SUSPEND) < 0) {
				U_LOG_E("mdp: FBIOBLANK after the boot logo: %s", strerror(errno));
			}
			t->fade_ns = os_monotonic_get_ns();
			t->fade_dark = true;
		}
		if (blank) {
			t->unblanked = true; // lit by q1splash
			set_panels_locked(t, false);
		}
	}
	close(fd);
}

//! The boot animation still holds the panels (MDP_SPLASH_HOLD exists). Call with vsync_thread's mutex held.
static bool
splash_held_locked(struct mdp_target *t)
{
	if (t->splash_done) {
		return false;
	}
	if (access(MDP_SPLASH_HOLD, F_OK) == 0) {
		return true;
	}
	t->splash_done = true;
	return false;
}

static void
set_panels_locked(struct mdp_target *t, bool on)
{
	if (on && !t->unblanked) {
		take_splash_locked(t, false);
	}
	if (on == t->unblanked) {
		// Off already, never lit by us: q1splash blanks the panels itself when SteamVR shows nothing in time (a boot
		// with nobody wearing the headset). MDP_PANELS_OFF was then never made, and vrcompositor's layer rendered 72
		// frames a second for nobody until the first put-on (2026-11-30).
		if (!on && access(MDP_PANELS_OFF, F_OK) != 0) {
			int flag = open(MDP_PANELS_OFF, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
			if (flag >= 0) {
				close(flag);
			}
		}
		return;
	}
	int gov = open("/sys/class/kgsl/kgsl-3d0/devfreq/governor", O_WRONLY | O_CLOEXEC);
	if (gov >= 0) {
		const char *g = on ? "performance" : "msm-adreno-tz";
		if (write(gov, g, strlen(g)) < 0) {
			U_LOG_W("mdp: cannot set the GPU governor: %s", strerror(errno));
		}
		close(gov);
	}
	set_cpu_floor(&on, NULL);
	// An external scanout (MDP_EXTERNAL_SCANOUT) must not commit while the panels power down: a
	// commit queued then never completes and wedges mdss (every later FBIOBLANK times out). So
	// MDP_PANELS_OFF tells it to stop first, and gives its last commit time to complete.
	if (!on) {
		int flag = open(MDP_PANELS_OFF, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (flag >= 0) {
			close(flag);
		}
		os_nanosleep(60 * U_TIME_1MS_IN_NS);
	}
	// Off: dark first (black on powered panels, MDP_DARK_HOLD_NS), powered down later by the vsync thread
	// (panels_power_down_locked), at once in standby. Back on from dark is a commit away; from powered down it is mdss's
	// ~300 ms power-on sequence.
	bool was_dark = t->dark;
	if (!on && !t->standby && commit_black_locked(t)) {
		unsigned int vsync_off = 0; // (no vsync events while nothing is shown)
		ioctl(t->fb_fd, MSMFB_OVERLAY_VSYNC_CTRL, &vsync_off);
		t->dark = true;
		t->dark_since_ns = os_monotonic_get_ns();
	} else if (!(on && was_dark)) {
		// Off with HSYNC_SUSPEND: mdss powers the panels off as for POWERDOWN, but the fan driver
		// (drivers/platform/oculus/vs1-board.c) only stops the fan on POWERDOWN or VSYNC_SUSPEND,
		// so it keeps cooling the SoC, which may still be busy, while the headset is off the head.
		if (ioctl(t->fb_fd, FBIOBLANK, on ? FB_BLANK_UNBLANK : FB_BLANK_HSYNC_SUSPEND) < 0) {
			U_LOG_E("mdp: FBIOBLANK %s: %s", on ? "unblank" : "powerdown", strerror(errno));
		}
		t->dark = false;
	}
	if (on) {
		t->dark = false;
		unlink(MDP_PANELS_OFF);
		unsigned int vsync_on = 1;
		ioctl(t->fb_fd, MSMFB_OVERLAY_VSYNC_CTRL, &vsync_on);
		set_brightness(t);
		boost_display_kthread();
	}
	t->unblanked = on;
	U_LOG_W("mdp: panels %s", on ? (was_dark ? "on (were dark)" : "on") : t->dark ? "dark" : "off");
}

//! The panels went dark MDP_DARK_HOLD_NS ago, or the headset sleeps: powered down. Call with vsync_thread's mutex held.
static void
panels_power_down_locked(struct mdp_target *t)
{
	if (ioctl(t->fb_fd, FBIOBLANK, FB_BLANK_HSYNC_SUSPEND) < 0) {
		U_LOG_E("mdp: FBIOBLANK powerdown: %s", strerror(errno));
	}
	U_LOG_W("mdp: panels off (dark for %.0f s)", (double)(os_monotonic_get_ns() - t->dark_since_ns) / 1e9);
	t->dark = false;
}

/*!
 * The panels powered down and up again at once, for a refresh rate they only take then (fb0/power_on_fps, 104 Hz and back):
 * ~0.5 s of black. No frame is committed meanwhile: this is the thread that commits them. An older one may still be on its
 * way to the panels: it gets the time to arrive, as in set_panels_locked. Panels that are dark or off only have to be off,
 * the next put-on powers them up. Call with vsync_thread's mutex held.
 */
static void
panels_repower_locked(struct mdp_target *t)
{
	if (!t->unblanked) {
		if (t->dark) {
			panels_power_down_locked(t);
		}
		return;
	}
	const int64_t t0 = os_monotonic_get_ns();
	os_nanosleep(60 * U_TIME_1MS_IN_NS);
	if (ioctl(t->fb_fd, FBIOBLANK, FB_BLANK_HSYNC_SUSPEND) < 0) {
		U_LOG_E("mdp: FBIOBLANK powerdown: %s", strerror(errno));
	}
	if (ioctl(t->fb_fd, FBIOBLANK, FB_BLANK_UNBLANK) < 0) {
		U_LOG_E("mdp: FBIOBLANK unblank: %s", strerror(errno));
	}
	unsigned int vsync_on = 1;
	ioctl(t->fb_fd, MSMFB_OVERLAY_VSYNC_CTRL, &vsync_on);
	set_brightness(t);
	boost_display_kthread();
	__atomic_store_n(&mdp_refresh.changed, 1, __ATOMIC_RELEASE); // the picture again at the next tick
	U_LOG_W("mdp: panels powered down and up in %.0f ms", (double)(os_monotonic_get_ns() - t0) / 1e6);
}

//! QUEST1_IGNORE_PROX=1: no proximity sensor (benches), also not after a standby.
static bool
prox_ignored(void)
{
	const char *ignore = getenv("QUEST1_IGNORE_PROX");
	return ignore != NULL && strcmp(ignore, "1") == 0;
}

static void
update_worn_locked(struct mdp_target *t);

/*!
 * Read the pending powerstate messages and track whether the headset is worn.
 * Call with vsync_thread's mutex held.
 */
static void
read_prox_locked(struct mdp_target *t)
{
	uint8_t buf[256];
	ssize_t n;
	while ((n = read(t->prox_fd, buf, sizeof(buf))) > 0) {
		for (ssize_t off = 0; off + (ssize_t)sizeof(struct syncboss_driver_message) <= n;) {
			struct syncboss_driver_message m;
			memcpy(&m, buf + off, sizeof(m));
			off += m.header_length ? m.header_length : sizeof(m);
			if (m.type != SYNCBOSS_DRIVER_MESSAGE_POWERSTATE_MSG ||
			    (m.data != SYNCBOSS_PROX_EVENT_PROX_ON && m.data != SYNCBOSS_PROX_EVENT_PROX_OFF)) {
				continue;
			}
			bool covered = m.data == SYNCBOSS_PROX_EVENT_PROX_ON;
			if (covered && !t->prox_covered && t->prox_worn) {
				U_LOG_W("mdp: proximity uncovered for %.0f ms while worn: ignored",
				        (double)(os_monotonic_get_ns() - t->prox_off_ns) / 1e6);
			}
			if (!covered && t->prox_covered) {
				t->prox_off_ns = os_monotonic_get_ns();
			}
			t->prox_covered = covered;
			if (covered && !t->prox_worn) { // put on: at once
				U_LOG_W("mdp: headset worn");
				t->prox_worn = true;
				unlink(MDP_UNWORN);
			}
		}
	}
	update_worn_locked(t);
}

/*!
 * worn = proximity covered and not in standby; panels off when it turns false.
 * Call with vsync_thread's mutex held.
 */
static void
update_worn_locked(struct mdp_target *t)
{
	bool standby = __atomic_load_n(&mdp_files.standby, __ATOMIC_RELAXED) != 0;
	if (standby != t->standby) {
		U_LOG_W("mdp: standby %s", standby ? "on" : "off");
		t->standby = standby;
		// 2026-12-15 (not run on the headset): an open powerstate handle keeps the SyncBoss MCU's proximity wake on, which
		// wakes a suspended headset and keeps the MCU from sleeping (docs/sleep.md). Closed while the headset sleeps, opened
		// again at the wake: the driver reports its last proximity state to a new handle.
		if (standby) {
			close_fd(&t->prox_fd);
		} else if (t->prox_fd < 0 && !prox_ignored()) {
			t->prox_fd = open("/dev/syncboss_powerstate0", O_RDONLY | O_CLOEXEC | O_NONBLOCK);
		}
	}
	// Taken off: only once the sensor has stayed uncovered MDP_PROX_OFF_HOLD_NS (2026-12-04). Worn, it reported the
	// headset removed for 0.3 s at a time, and each time the panels went off: a black flash, then a few frames shown
	// late as they came back (Monado's late commits). Put on: at once (read_prox_locked).
	if (t->prox_worn && !t->prox_covered && os_monotonic_get_ns() - t->prox_off_ns >= MDP_PROX_OFF_HOLD_NS) {
		U_LOG_W("mdp: headset removed");
		t->prox_worn = false;
		int flag = open(MDP_UNWORN, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (flag >= 0) {
			close(flag);
		}
	}
	bool was_worn = t->worn;
	t->worn = t->prox_worn && !standby;
	if (t->worn && !was_worn) {
		t->worn_ns = os_monotonic_get_ns();
		// vrcompositor's layer goes back to every frame as soon as MDP_PANELS_OFF is gone (it looks every 50 ms): its
		// first fresh frame is the first the panels show (direct_tick, MDP_PUTON_WAIT_NS). Only with the layer's direct
		// connection (Monado commits its frames; an external scanout must not commit to panels powered down).
		if (!t->unblanked && t->direct.client_fd >= 0) {
			unlink(MDP_PANELS_OFF);
		}
	}
	// While the boot animation holds the panels (SteamVR has not shown anything yet), q1splash powers them down
	// and up itself, so the Steam logo comes back when the headset is put on again: taken over here, they would
	// light up black until SteamVR's first frame (2026-11-11).
	if (splash_held_locked(t)) {
		if (!t->worn) {
			int fd = open(MDP_SPLASH_OFF, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
			if (fd >= 0) {
				close(fd);
			}
		} else {
			unlink(MDP_SPLASH_OFF);
		}
		return;
	}
	if (!t->worn) {
		take_splash_locked(t, true);
		set_panels_locked(t, false);
	}
}
