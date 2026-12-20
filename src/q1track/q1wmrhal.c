/*
 * q1wmrhal: the Windows Mixed Reality controllers as controllers of Meta's tracking (issue #76,
 * docs/wmr-controllers.md). A bionic library in the sensors HAL's LD_PRELOAD, built like q1trackd (build.sh).
 *
 * Meta's sensors HAL knows its controllers through libsyncboss' C functions only (docs/controllers-native.md). This
 * library stands in front of those: while q1wmrd has a WMR controller connected (/dev/shm/quest1-wmr), it takes the
 * place of the Touch controller of its hand, under that one's id: its LEDs are given as the calibration and its IMU as
 * the stream records. Meta's constellation tracking then follows it in the camera images like a Touch controller. The
 * frames it is seen in are exposed for its LEDs meanwhile (q1wmr_hal_exposure). Meta's files are not changed, and every
 * call about another controller goes to libsyncboss as it is.
 *
 * The Touch controller is put to sleep meanwhile (its LEDs off) and its records are dropped: the tracking has one
 * place a hand. It is back once the WMR controller is off.
 *
 * Cost: no thread of its own. The records are handed out by the HAL's stream thread, which comes by for every headset
 * IMU sample (1000 a second); without a WMR controller that is one load.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "q1wmrhal.h"

#define EXPORT __attribute__((visibility("default")))
#define LOG(...) fprintf(stderr, "q1wmrhal: " __VA_ARGS__)
#define REAL(ret, name, ...) \
	static ret (*real)(__VA_ARGS__); \
	if (!real) \
	*(void **)&real = dlsym(RTLD_NEXT, name)
#define STALE_NS 1000000000ll /* a controller without a sample for this long is gone (q1wmrd died) */
#define INPUT_NS 20000000ll   /* an input record every 20 ms */

static int64_t mono_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000ll + t.tv_nsec;
}

/* ---- q1wmrd's shared memory: mapped by the device thread, read by the stream thread -------------------------------- */

static struct q1wmr_shm *g_shm; /* never unmapped: the stream thread may be reading the last one */
static dev_t g_dev;
static ino_t g_ino;

static void shm_check(void)
{
	struct stat st;
	if (stat(Q1WMR_SHM_PATH, &st) || (size_t)st.st_size < sizeof(struct q1wmr_shm) ||
	    (g_shm && st.st_dev == g_dev && st.st_ino == g_ino))
		return;
	int fd = open(Q1WMR_SHM_PATH, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	void *p = mmap(NULL, sizeof(struct q1wmr_shm), PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return;
	struct q1wmr_shm *s = p;
	if (__atomic_load_n(&s->magic, __ATOMIC_ACQUIRE) != Q1WMR_SHM_MAGIC || s->version != Q1WMR_SHM_VERSION) {
		munmap(p, sizeof(struct q1wmr_shm));
		return;
	}
	g_dev = st.st_dev;
	g_ino = st.st_ino;
	__atomic_store_n(&g_shm, s, __ATOMIC_RELEASE);
}

/* ---- the virtual controllers: set by the device thread ------------------------------------------------------------ */

static uint64_t g_id[2] = {Q1WMR_HAL_ID_LEFT, Q1WMR_HAL_ID_RIGHT}; /* each hand's id: its Touch controller's if any */
static int g_on[2];          /* the WMR controller is the one of its hand */
static int g_asleep[2];      /* and it rests (q1wmr_controller::asleep): asleep for Meta too, as a Touch put down */
static int64_t g_gap[2];     /* until then neither is connected: the HAL reads the calibration at a connection */
/* The HAL has been given a list with the hand disconnected since the gap began: the gap ends only then. Until 2026-12-20
 * it ended by the clock alone, and a HAL that did not enumerate during those 0.5 s never saw the disconnection: it kept
 * the Touch controller's calibration for the WMR one (the sandbox on GitHub's slow macOS runner, and its "HAL busy"
 * scenario since). */
static int g_gap_shown[2];
static uint32_t g_vgen;      /* changes of those */
static uint32_t g_seen_vgen; /* g_vgen in the generation the caller got last */
#define VGEN_SHIFT 20
#define GAP_NS 500000000ll
/* where the sensors HAL keeps each controller's calibration, by its id */
#ifndef CAL_CACHE /* a test sets its own (test_q1wmrhal_sim.c) */
#define CAL_CACHE "/data/vendor/misc/sensors/controllercal/%016llx"
#endif

/* the hand whose WMR controller has this id now, else -1 */
static int wmr_hand(uint64_t id)
{
	for (int h = 0; h < 2; h++)
		if (__atomic_load_n(&g_on[h], __ATOMIC_ACQUIRE) && __atomic_load_n(&g_id[h], __ATOMIC_ACQUIRE) == id)
			return h;
	return -1;
}

/* The calibration the HAL keeps under the hand's id is dropped when it is the other controller's, or one of an older
 * shim's (Q1WMR_HAL_MARK's version): it reads it again. */
static void cal_check(int h, int wmr)
{
	static char buf[8192]; /* the device thread only */
	char path[96];
	snprintf(path, sizeof(path), CAL_CACHE, (unsigned long long)g_id[h]);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	const ssize_t n = read(fd, buf, sizeof(buf));
	close(fd);
	if (n <= 0)
		return;
	const int ours = memmem(buf, (size_t)n, Q1WMR_HAL_MARK, strlen(Q1WMR_HAL_MARK)) != NULL;
	const int older = !ours && memmem(buf, (size_t)n, Q1WMR_HAL_MARK_ANY, strlen(Q1WMR_HAL_MARK_ANY)) != NULL;
	if (older || ours != wmr)
		unlink(path);
}

/* The HAL has had a controller on this hand (the device thread only): its id is that hand's for good. trackingservice
 * gives each hand's place once, to the first controller it is shown there, and ignores any other ("Device slot already
 * populated", "state change for unknown controller", 2026-12-19): a WMR controller listed under another id later would
 * get no place, and its IMU records would be for nobody. */
static int g_given[2];

/* the ids libsyncboss lists, before anything is decided from them */
static void ids_learn(const struct sb_device *dev, int n)
{
	static int known[2];
	for (int i = 0; i < n; i++) {
		const int h = (int)dev[i].subtype - 1;
		if (dev[i].type != 2 || h < 0 || h > 1 || g_given[h] || (known[h] && g_id[h] == dev[i].id))
			continue;
		if (known[h] && !dev[i].connected)
			continue; /* two paired on this hand: the one in use */
		__atomic_store_n(&g_id[h], dev[i].id, __ATOMIC_RELEASE);
		known[h] = 1;
		cal_check(h, g_on[h]);
	}
}

static void exposure_update(void *hal);

static int g_ids_busy; /* ids_update runs in the device thread and in the stream thread: one at a time */

static void ids_update_one(void *hal);
static void ids_update(void *hal)
{
	if (__atomic_exchange_n(&g_ids_busy, 1, __ATOMIC_ACQUIRE))
		return; /* the other thread is at it */
	ids_update_one(hal);
	__atomic_store_n(&g_ids_busy, 0, __ATOMIC_RELEASE);
}

static void ids_update_one(void *hal)
{
	shm_check();
	const struct q1wmr_shm *s = g_shm;
	const int64_t now = mono_ns();
	for (int h = 0; h < 2; h++) {
		int fresh = 0, resting = 0;
		if (s) {
			const struct q1wmr_controller *c = &s->hand[h];
			fresh = __atomic_load_n(&c->connected, __ATOMIC_ACQUIRE) && c->led_count >= 8 &&
				now - __atomic_load_n(&c->time_ns, __ATOMIC_ACQUIRE) < STALE_NS;
			/* hidden by the driver (wmr_acquire.h): its LEDs only. Listed asleep and without IMU records (2026-12-19
			 * evening), it lost its 6DoF and attitude filters in Meta's tracker each time: they start again after a
			 * gap of 1 s and 0.25 s, and the attitude needs 0.6 s more (read in libtrackingengines, 2026-12-20). The
			 * driver hid one controller every 3 s, so neither had an attitude long enough to be found. */
			resting = __atomic_load_n(&c->asleep, __ATOMIC_ACQUIRE);
		}
		/* asleep: Meta's tracker goes on looking for an awake controller that sends nothing: with both left at rest it
		 * took 1.5 cores from the rest, and the head's map tracking was lost all the time (2026-12-19) */
		int asleep;
		const int on = q1wmr_hal_presence(fresh, resting, &asleep);
		if (asleep != g_asleep[h]) {
			__atomic_store_n(&g_asleep[h], asleep, __ATOMIC_RELEASE);
			g_vgen++;
		}
		if (on != g_on[h]) {
			cal_check(h, on);
			LOG("%s hand: %s\n", h ? "right" : "left", on ? "the WMR controller" : "the Touch controller again");
			__atomic_store_n(&g_on[h], on, __ATOMIC_RELEASE);
			__atomic_store_n(&g_gap_shown[h], 0, __ATOMIC_RELEASE);
			__atomic_store_n(&g_gap[h], now + GAP_NS, __ATOMIC_RELEASE);
			g_vgen++;
		} else if (g_gap[h] && now >= g_gap[h] && __atomic_load_n(&g_gap_shown[h], __ATOMIC_ACQUIRE)) {
			__atomic_store_n(&g_gap[h], 0, __ATOMIC_RELEASE);
			g_vgen++;
		}
	}
	exposure_update(hal);
}

/* libsyncboss' list (n devices, capacity cap) with the WMR controllers in their Touch controllers' places. How many. */
static int list_edit(void *hal, struct sb_device *out, int n, int cap)
{
	REAL(int, "syncboss_input_sleep", void *, uint64_t);
	for (int h = 0; h < 2; h++) {
		struct sb_device *d = NULL;
		for (int i = 0; i < n; i++) {
			if (out[i].type != 2 || out[i].subtype != (uint32_t)h + 1)
				continue;
			if (out[i].id == g_id[h])
				d = &out[i];
			/* the hand's controller, or another one paired there (which Meta's tracking ignores): its LEDs off while the
			 * WMR controller has the hand */
			if (g_on[h] && out[i].connected && !out[i].asleep && real)
				real(hal, out[i].id);
		}
		if (!d && g_on[h] && n < cap) {
			d = &out[n++];
			memset(d, 0, sizeof(*d));
			d->id = g_id[h];
			d->type = 2;
			d->subtype = (uint32_t)h + 1;
			snprintf(d->desc, sizeof(d->desc), "WMR");
		}
		const int gap = __atomic_load_n(&g_gap[h], __ATOMIC_ACQUIRE) != 0;
		if (!d) {
			if (gap) /* nothing listed on this hand: nothing for the HAL to see disconnected */
				__atomic_store_n(&g_gap_shown[h], 1, __ATOMIC_RELEASE);
			continue;
		}
		g_given[h] = 1;
		if (g_on[h]) {
			d->connected = d->fw_up_to_date = 1;
			d->asleep = (uint8_t)g_asleep[h];
			/* empty until a Touch controller has connected, and trackingservice aborts on an empty one ("Serial number
			 * is unexpectedly empty", 2026-12-19) */
			if (!d->serial[0])
				snprintf(d->serial, sizeof(d->serial), h ? "WMR-RIGHT" : "WMR-LEFT");
			if (!d->pcb_serial[0])
				snprintf(d->pcb_serial, sizeof(d->pcb_serial), h ? "WMR-RIGHT" : "WMR-LEFT");
			/* the Touch firmware this libsyncboss expects: anything else asks for an update */
			snprintf(d->fw_version, sizeof(d->fw_version), "1.17.2");
			snprintf(d->fw_expected, sizeof(d->fw_expected), "1.17.2");
			d->accel_scale = 1.0f / 2048;
			d->gyro_scale = 2000.0f / 32768;
			d->gyro_range = 2000;
			d->battery_percent = 100.0;
		}
		if (gap) {
			d->connected = 0;
			__atomic_store_n(&g_gap_shown[h], 1, __ATOMIC_RELEASE);
		}
	}
	return n;
}

EXPORT int syncboss_input_enumerate(void *hal, struct sb_device *out, int *count, uint32_t *gen)
{
	REAL(int, "syncboss_input_enumerate", void *, struct sb_device *, int *, uint32_t *);
	if (!real)
		return -ENOSYS;
	const int cap = count ? *count : 0;
	uint32_t g = 0;
	int r = real(hal, out, count, &g);
	if (!r && out && count)
		ids_learn(out, *count);
	ids_update(hal);
	if (!r && out && count)
		*count = list_edit(hal, out, *count, cap);
	if (gen) {
		*gen = g + (g_vgen << VGEN_SHIFT);
		g_seen_vgen = g_vgen;
	}
	return r;
}

/* The caller waits for a generation other than its own: libsyncboss' changes and ours are one number to it. The wait
 * goes to libsyncboss in slices, with a look at q1wmrd's controllers between them. libsyncboss' wait returns 0 when its
 * time is up, as when the generation changed (-110 only for no time at all; read from its code 2026-12-19): a slice that
 * ends with the same generation is one more slice, not a change. (The HAL waits 1000 ms at a time and calls again at once,
 * read in its binary 2026-12-20: taking that 0 for a change only made it come back sooner.) */
EXPORT int syncboss_input_wait_for_device_change_and_enumerate(void *hal, uint32_t *gen, uint32_t timeout_ms,
                                                               struct sb_device *out, int *count)
{
	REAL(int, "syncboss_input_wait_for_device_change_and_enumerate", void *, uint32_t *, uint32_t, struct sb_device *,
	     int *);
	if (!real)
		return -ENOSYS;
	const int cap = count ? *count : 0;
	uint32_t left = timeout_ms;
	for (;;) {
		ids_update(hal);
		if (g_vgen != g_seen_vgen) {
			if (count)
				*count = cap; /* a slice's enumeration left libsyncboss' own count there: with none on a hand (no Touch
				               * controller paired) the WMR one found no room, and never reached Meta's tracking */
			return syncboss_input_enumerate(hal, out, count, gen);
		}
		const uint32_t slice = left < 250 ? left : 250;
		const uint32_t want = *gen - (g_seen_vgen << VGEN_SHIFT);
		uint32_t g = want;
		if (count)
			*count = cap;
		int r = real(hal, &g, slice, out, count);
		const int slice_over = r == -ETIMEDOUT || (r == 0 && g == want);
		if (!slice_over || left <= slice) {
			if (!r && out && count) {
				ids_learn(out, *count);
				*count = list_edit(hal, out, *count, cap);
			}
			*gen = g + (g_seen_vgen << VGEN_SHIFT);
			return r;
		}
		left -= slice;
	}
}

/* ---- what is asked about one controller ---------------------------------------------------------------------------- */

EXPORT int syncboss_input_get_calibration_data(void *hal, uint64_t id, uint16_t *version, char *buf, size_t *len)
{
	REAL(int, "syncboss_input_get_calibration_data", void *, uint64_t, uint16_t *, char *, size_t *);
	const int h = wmr_hand(id);
	if (h < 0)
		return real ? real(hal, id, version, buf, len) : -ENOSYS;
	const struct q1wmr_shm *s = __atomic_load_n(&g_shm, __ATOMIC_ACQUIRE);
	if (!s || s->hand[h].led_count < 8)
		return -ENODEV; /* never connected yet: no model to give */
	const size_t n = q1wmr_hal_calibration(&s->hand[h], buf, *len);
	LOG("%s WMR controller: calibration given, %u LEDs, %zu of %zu bytes\n", h ? "right" : "left",
	    s->hand[h].led_count, n, *len);
	if (!n)
		return -ENOMEM;
	if (version)
		*version = 0;
	*len = n;
	return 0;
}

EXPORT int syncboss_input_get_led_config(void *hal, uint64_t id, uint32_t *cfg)
{
	REAL(int, "syncboss_input_get_led_config", void *, uint64_t, uint32_t *);
	if (wmr_hand(id) < 0)
		return real ? real(hal, id, cfg) : -ENOSYS;
	cfg[0] = 0;  /* period, us */
	cfg[1] = 35; /* on time, us: q1wmrd times the WMR LEDs itself (q1wmr_ledsync.h) */
	return 0;
}

#define OURS_OR_REAL(name, params, types, args) \
	EXPORT int name params \
	{ \
		REAL(int, #name, types); \
		return wmr_hand(id) >= 0 ? 0 : real ? real args : -ENOSYS; \
	}
#define T(...) __VA_ARGS__
/* vibrations go from SteamVR's driver to q1wmrd; a WMR controller sleeps by itself */
OURS_OR_REAL(syncboss_input_set_haptic, (void *hal, uint64_t id, uint8_t amp), T(void *, uint64_t, uint8_t), (hal, id, amp))
OURS_OR_REAL(syncboss_input_send_haptic_syncbuffer, (void *hal, uint64_t id, void *b), T(void *, uint64_t, void *), (hal, id, b))
OURS_OR_REAL(syncboss_input_append_haptic_syncbuffer, (void *hal, uint64_t id, void *b), T(void *, uint64_t, void *), (hal, id, b))
OURS_OR_REAL(syncboss_input_sleep, (void *hal, uint64_t id), T(void *, uint64_t), (hal, id))
OURS_OR_REAL(syncboss_input_wake, (void *hal, uint64_t id), T(void *, uint64_t), (hal, id))

/* ---- the CONTROLLER frames' exposure --------------------------------------------------------------------------------- */

static struct sb_exposure g_exp;     /* the HAL's own */
static int g_exp_have, g_exp_wide;   /* it has asked for one; ours is the one set */

static int wmr_awake(void) { return (g_on[0] && !g_asleep[0]) || (g_on[1] && !g_asleep[1]); }

static int exposure_set(void *hal, int wide)
{
	REAL(int, "syncboss_camera_set_controller_exposure_gain_tag", void *, const struct sb_exposure *);
	if (!real)
		return -ENOSYS;
	struct sb_exposure e = g_exp;
	if (wide)
		q1wmr_hal_exposure(&e, Q1WMR_HAL_EXPOSURE_US, Q1WMR_HAL_GAIN16);
	const int r = real(hal, &e);
	LOG("CONTROLLER frames: %u us, gain %.1f (%d)\n", e.cam[0].us, e.cam[0].gain16 / 16.0, r);
	__atomic_store_n(&g_exp_wide, wide, __ATOMIC_RELEASE);
	return r;
}

/* a camera thread of the HAL, when the camera starts and when trackingservice asks for another exposure */
EXPORT int syncboss_camera_set_controller_exposure_gain_tag(void *hal, const struct sb_exposure *e)
{
	if (!e)
		return -EINVAL;
	g_exp = *e;
	__atomic_store_n(&g_exp_have, 1, __ATOMIC_RELEASE);
	return exposure_set(hal, wmr_awake());
}

/* the device thread: a WMR controller came, went, fell asleep or woke */
static void exposure_update(void *hal)
{
	const int wide = wmr_awake();
	if (__atomic_load_n(&g_exp_have, __ATOMIC_ACQUIRE) && wide != __atomic_load_n(&g_exp_wide, __ATOMIC_ACQUIRE))
		exposure_set(hal, wide);
}

/* ---- the stream ----------------------------------------------------------------------------------------------------- */

static struct {
	struct sb_clock clock;
	struct q1wmr_feed feed[2];
	int on[2];
	uint64_t seq;
	int64_t input_at[2];
	uint64_t last_us[2];
	uint64_t head_us; /* the last headset IMU record's time */
} st; /* the HAL's stream thread only */

/* One record of ours into rec, 0 when none is due. */
static int stream_next(struct sb_record *rec)
{
	const struct q1wmr_shm *s = __atomic_load_n(&g_shm, __ATOMIC_ACQUIRE);
	if (!s || !st.clock.have)
		return 0;
	for (int h = 0; h < 2; h++) {
		/* asleep: no IMU, as a Touch controller put down; hidden by the driver: on (ids_update_one) */
		const int on = __atomic_load_n(&g_on[h], __ATOMIC_ACQUIRE) && !__atomic_load_n(&g_asleep[h], __ATOMIC_ACQUIRE);
		const uint64_t id = __atomic_load_n(&g_id[h], __ATOMIC_ACQUIRE);
		if (on != st.on[h]) {
			st.on[h] = on;
			memset(&st.feed[h], 0, sizeof(st.feed[h]));
			st.last_us[h] = 0;
		}
		if (!on)
			continue;
		int64_t t;
		float a[3], g[3];
		if (q1wmr_feed_next(&st.feed[h], &s->hand[h], mono_ns(), &t, a, g)) {
			const uint64_t us = (uint64_t)((t - sb_clock_offset(&st.clock)) / 1000);
			if (us <= st.last_us[h])
				continue; /* the clock was corrected backwards: skip until it has caught up */
			/* never ahead of the headset's own records: a record from the future ends the controller's IMU in Meta's
			 * tracker for good (q1wmr_feed_next); a SyncBoss time read wrong in sb_clock would do it */
			if (st.head_us && us > st.head_us + Q1WMR_HAL_AHEAD_NS / 1000)
				continue;
			st.last_us[h] = us;
			struct sb_imu d = {.id = id, .ts_us = us};
			memcpy(d.accel, a, sizeof(a));
			memcpy(d.gyro, g, sizeof(g));
			rec->type = SB_REC_CTRL_IMU;
			memset(rec->data, 0, sizeof(rec->data));
			memcpy(rec->data, &d, sizeof(d));
			return 1;
		}
		if (st.last_us[h] && st.feed[h].next - st.input_at[h] >= INPUT_NS) {
			st.input_at[h] = st.feed[h].next;
			struct sb_input d = {.id = id, .ts_us = st.last_us[h], .grip_raw = 1, .trigger_raw = 1, .battery = 100};
			rec->type = SB_REC_CTRL_INPUT; /* the buttons go to SteamVR from q1wmrd: released here */
			memset(rec->data, 0, sizeof(rec->data));
			memcpy(rec->data, &d, sizeof(d));
			return 1;
		}
	}
	return 0;
}

EXPORT int syncboss_wait_on_stream_data_exclusive(void *hal, int timeout_ms, struct sb_record *rec)
{
	REAL(int, "syncboss_wait_on_stream_data_exclusive", void *, int, struct sb_record *);
	if (!real)
		return -ENOSYS;
	/* q1wmrd's controllers, every 250 ms: the HAL's device thread comes by once a minute only. A controller turned back on
	 * stayed a missing Touch controller for Meta's tracking until then (no IMU, the Touch exposure: never tracked), and
	 * both did after a moment without samples (21:38:20, 2026-12-19). */
	static int64_t ids_at;
	const int64_t now = mono_ns();
	if (now - ids_at >= 250000000ll) {
		ids_at = now;
		ids_update(hal);
	}
	if (rec && stream_next(rec)) {
		rec->seq = st.seq;
		rec->pad = 0;
		return 0;
	}
	for (;;) {
		int r = real(hal, timeout_ms, rec);
		if (r || !rec)
			return r;
		st.seq = rec->seq;
		uint64_t id;
		memcpy(&id, rec->data, sizeof(id));
		if (rec->type == SB_REC_HEADSET_IMU) {
			uint64_t ts;
			memcpy(&ts, rec->data + 8, sizeof(ts));
			sb_clock_push(&st.clock, ts, mono_ns());
			st.head_us = ts;
		} else if ((rec->type == SB_REC_CTRL_IMU || rec->type == SB_REC_CTRL_INPUT || rec->type == SB_REC_CTRL_LOSS ||
		            rec->type == SB_REC_CTRL_ADC) &&
		           wmr_hand(id) >= 0) {
			continue; /* the Touch controller a WMR one stands in for */
		}
		return r;
	}
}
