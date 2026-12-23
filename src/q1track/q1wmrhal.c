/*
 * q1wmrhal: the CONTROLLER frames exposed for the Windows Mixed Reality controllers' LEDs while one is awake (issue #76,
 * docs/wmr-controllers.md). A bionic library in the sensors HAL's LD_PRELOAD, built like q1trackd (build.sh).
 *
 * The Touch controller whose place a WMR one has taken is no longer put to sleep from here. 2026-12-20: syncboss_input_sleep()
 * was called on the HAL's stream thread, again every 2 s while the right Touch stayed awake. Within a minute of it the
 * SyncBoss stream FIFO overflowed, camera frames came "too old or before frame sync" (50 a minute, none before) and
 * Meta's head tracking reset again and again: the headset flew away, worn (user). Without the calls: none in the next
 * minutes. Putting it to sleep again needs a thread of its own and a measure of what the call blocks first.
 *
 * And a WMR controller in use stands for its hand's Touch controller in Meta's tracking (src/q1wmr/q1vtouch_shm.h,
 * while driver_quest1 says so), for Meta's tracker to carry it on when the driver's loses it (user, 2026-12-20: "make it
 * pass for a Touch and use Meta's prediction"). Under the Touch controller's own id and with its own calibration: Meta's
 * tracker sees that Touch controller connected and awake, its IMU records the WMR controller's (in the Touch IMU's axes),
 * and camtap draws its LEDs where the WMR controller is. The real one's records are kept from Meta meanwhile, and it is
 * put to sleep if it is awake (its LEDs would be a second one of the same model). From 2026-12-19 to 2026-12-20 this
 * library gave the WMR controllers to Meta's tracking on their own LED model instead: its tracker took one for the
 * other, and once they were switched off it went on with their model for the Touch controllers, which were then not
 * tracked until it was restarted (user, 2026-12-20). The WMR controllers' own tracking is driver_quest1's
 * (src/steamvr-quest1/wmr_track.h) all the same.
 *
 * Cost: no thread of its own. The HAL's stream thread comes by for every headset IMU sample (1000 a second): four times a
 * second it looks at q1wmrd's and the driver's shared memory; a WMR controller standing in gives 500 records a second.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../q1wmr/q1vtouch_shm.h"
#include "q1wmrhal.h"

#define EXPORT __attribute__((visibility("default")))
#ifndef LOG /* test_q1wmrhal_wait.c counts the lines */
#define LOG(...) fprintf(stderr, "q1wmrhal: " __VA_ARGS__)
#endif
#ifndef REAL_SYM /* test_q1wmrhal_wait.c gives its own libsyncboss */
#define REAL_SYM(name) dlsym(RTLD_NEXT, name)
#endif
#define REAL(ret, name, ...) \
	static ret (*real)(__VA_ARGS__); \
	if (!real) \
	*(void **)&real = REAL_SYM(name)

static int64_t mono_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000ll + t.tv_nsec;
}

/* q1wmrd's shared memory, mapped again when q1wmrd made a new one (the stream thread only); never unmapped: the camera
 * thread may be reading the last one */
static struct q1wmr_shm *g_shm;

static void shm_check(void)
{
	static dev_t dev;
	static ino_t ino;
	struct stat st;
	if (stat(Q1WMR_SHM_PATH, &st) || (size_t)st.st_size < sizeof(struct q1wmr_shm) ||
	    (g_shm && st.st_dev == dev && st.st_ino == ino))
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
	dev = st.st_dev;
	ino = st.st_ino;
	__atomic_store_n(&g_shm, s, __ATOMIC_RELEASE);
}

static struct sb_exposure g_exp;   /* the HAL's own */
static int g_exp_have, g_exp_wide; /* it has asked for one; ours is the one set */

static int exposure_set(void *hal, int wide)
{
	REAL(int, "syncboss_camera_set_controller_exposure_gain_tag", void *, const struct sb_exposure *);
	if (!real)
		return -ENOSYS;
	struct sb_exposure e = g_exp;
	if (wide)
		q1wmr_hal_exposure(&e, Q1WMR_HAL_EXPOSURE_US, Q1WMR_HAL_GAIN16);
	const int r = real(hal, &e);
	/* the HAL asks about twice a second and its own exposure wanders: a line when ours takes over or leaves, or the
	 * result changes (2026-12-23: 39 315 lines in 6 h, all the sensors HAL wrote) */
	static int logged_wide = -1, logged_r;
	if (wide != logged_wide || r != logged_r) {
		logged_wide = wide, logged_r = r;
		LOG("CONTROLLER frames: %u us, gain %.1f (%d)\n", e.cam[0].us, e.cam[0].gain16 / 16.0, r);
	}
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
	return exposure_set(hal, q1wmr_hal_awake(__atomic_load_n(&g_shm, __ATOMIC_ACQUIRE), mono_ns()));
}

/* ---- the Touch controllers, and the WMR ones standing in for them ---- */

#define PADS 4
static struct { uint64_t id; int hand, awake; int64_t awake_since; } g_pad[PADS]; /* libsyncboss' last list, before ours */

/* the driver's file (q1vtouch_shm.h), mapped again when it made a new one; never unmapped */
static const struct q1vtouch_shm *g_vt_map;

static void vt_check(void)
{
	static dev_t dev;
	static ino_t ino;
	struct stat st;
	if (stat(Q1VTOUCH_SHM_PATH, &st) || (size_t)st.st_size < sizeof(struct q1vtouch_shm) ||
	    (g_vt_map && st.st_dev == dev && st.st_ino == ino))
		return;
	int fd = open(Q1VTOUCH_SHM_PATH, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	void *p = mmap(NULL, sizeof(struct q1vtouch_shm), PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return;
	const struct q1vtouch_shm *v = p;
	if (__atomic_load_n(&v->magic, __ATOMIC_ACQUIRE) != Q1VTOUCH_MAGIC || v->version != Q1VTOUCH_VERSION) {
		munmap(p, sizeof(struct q1vtouch_shm));
		return;
	}
	dev = st.st_dev, ino = st.st_ino;
	__atomic_store_n(&g_vt_map, v, __ATOMIC_RELEASE);
}

/* Each Touch controller's information (q1wmr_hal_info_keep), kept in a file that outlives a restart of Meta's stack:
 * the Touch controllers put to sleep for the stand-ins (vt_sleep_real) come back listed without it. The device thread's
 * only. */
#ifndef PAD_INFO_PATH
#define PAD_INFO_PATH "/dev/shm/quest1-vtouch-pads"
#endif
static struct sb_device g_info[PADS];
static int g_vt_info[2]; /* the hand's Touch controller's information is known (set by the device thread) */

static void info_load(void)
{
	static int loaded;
	if (loaded)
		return;
	loaded = 1;
	struct sb_device t[PADS];
	const int fd = open(PAD_INFO_PATH, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	if (read(fd, t, sizeof(t)) == (ssize_t)sizeof(t))
		memcpy(g_info, t, sizeof(t));
	close(fd);
}

static void info_learn(const struct sb_device *d, int n)
{
	info_load();
	int changed = 0;
	for (int i = 0; i < n; i++)
		if (d[i].connected)
			changed |= q1wmr_hal_info_keep(g_info, PADS, &d[i]);
	if (!changed)
		return;
	const int fd = open(PAD_INFO_PATH ".new", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	const int ok = write(fd, g_info, sizeof(g_info)) == (ssize_t)sizeof(g_info);
	close(fd);
	if (ok && !rename(PAD_INFO_PATH ".new", PAD_INFO_PATH))
		LOG("a Touch controller's information kept for a stand-in\n");
}

/* Each hand's stand-in, decided by vt_update (the device and the stream threads, one at a time) */
static struct {
	int on, asleep;           /* the WMR controller stands in; at rest (listed asleep, as a Touch put down) */
	uint64_t id;              /* the Touch controller's id it stands in for */
	uint64_t cal_id;          /* whose IMU calibration cal is */
	struct q1wmr_imucal cal;  /* that Touch controller's (q1wmr_hal_imucal) */
	int64_t slept_at;         /* when the real one was last put to sleep */
	int64_t off_since;        /* since when it would be off (vt_update) */
	int64_t gone_until;       /* listed disconnected until then, as it begins (vt_update) */
} g_vt[2];
static uint32_t g_vgen;      /* changes of on / asleep */
static uint32_t g_seen_vgen; /* g_vgen in the generation the caller got last */
#define VGEN_SHIFT 20

#ifndef CAL_CACHE /* where the sensors HAL keeps each controller's calibration, by its id */
#define CAL_CACHE "/data/vendor/misc/sensors/controllercal/%016llx"
#endif

static void cal_load(int h, uint64_t id)
{
	static char buf[16384]; /* vt_update's only */
	char path[96];
	g_vt[h].cal_id = id;
	memset(&g_vt[h].cal, 0, sizeof(g_vt[h].cal));
	snprintf(path, sizeof(path), CAL_CACHE, (unsigned long long)id);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	const ssize_t n = read(fd, buf, sizeof(buf));
	close(fd);
	if (n > 0 && q1wmr_hal_imucal(buf, (size_t)n, &g_vt[h].cal))
		LOG("%s Touch controller's IMU calibration read\n", h ? "right" : "left");
}

/* The real Touch controller of a hand standing in is put to sleep once it has been awake for 3 s: its LEDs would be a
 * second one of the same model in Meta's frames. Not at once: a press on it wakes it, and takes it back from the WMR one
 * (driver_quest1's hotswap, wmr_mode.h), which needs its buttons (they go on to Meta's software). Once in 10 s at most,
 * from the HAL's device thread (2026-12-20: called every 2 s from the stream thread, it stalled the stream and the
 * head's tracking broke). */
static void vt_sleep_real(void *hal, int64_t now)
{
	REAL(int, "syncboss_input_sleep", void *, uint64_t);
	for (int k = 0; real && k < PADS; k++) {
		const int h = g_pad[k].hand;
		if (!__atomic_load_n(&g_pad[k].awake, __ATOMIC_ACQUIRE) || !g_vt[h].on || g_pad[k].id != g_vt[h].id ||
		    now - g_pad[k].awake_since < 3000000000ll || now - g_vt[h].slept_at < 10000000000ll)
			continue;
		g_vt[h].slept_at = now;
		const int r = real(hal, g_pad[k].id);
		LOG("%s Touch controller put to sleep, the WMR one stands in for it (%d, %.1f ms)\n", h ? "right" : "left", r,
		    (mono_ns() - now) * 1e-6);
	}
}

/* device: from the HAL's device thread (it may read a file); else the stream thread, which must never wait */
static int g_vt_busy;
static void vt_update(int device)
{
	if (__atomic_exchange_n(&g_vt_busy, 1, __ATOMIC_ACQUIRE))
		return;
	shm_check();
	vt_check();
	const int64_t now = mono_ns();
	static struct q1vtouch_shm v; /* the header only (q1vtouch_read_head); vt_update's only */
	static int64_t read_at;
	const int have = g_vt_map && q1vtouch_read_head(g_vt_map, &v, 4);
	if (have)
		read_at = now;
	/* a copy that crossed the driver's write: the last one holds, judged as when it was read */
	const int fresh_copy = have || q1vtouch_keep(have, now, read_at);
	for (int h = 0; h < 2; h++) {
		uint64_t id = 0;
		for (int k = 0; k < PADS; k++)
			if (g_pad[k].id && g_pad[k].hand == h && (!id || __atomic_load_n(&g_pad[k].awake, __ATOMIC_ACQUIRE)))
				id = g_pad[k].id;
		if (device && id && id != g_vt[h].cal_id)
			cal_load(h, id);
		const struct q1wmr_controller *c = g_shm ? &g_shm->hand[h] : NULL;
		const int fresh = c && __atomic_load_n(&c->connected, __ATOMIC_ACQUIRE) &&
		                  now - __atomic_load_n(&c->time_ns, __ATOMIC_ACQUIRE) < Q1WMR_HAL_STALE_NS;
		/* without a paired Touch controller on that hand there is no place in Meta's tracking to stand in */
		if (device) {
			info_load();
			g_vt_info[h] = q1wmr_hal_info_of(g_info, PADS, id) != 0;
		}
		/* nor without its information: listed connected without it, Meta's HAL aborts (q1wmr_hal_info_full) */
		const int why = (fresh_copy && q1vtouch_on(&v, h, read_at) ? 0 : 1) | (fresh ? 0 : 2) | (id ? 0 : 4) |
		                (g_vt[h].cal.have ? 0 : 8) | (g_vt_info[h] ? 0 : 16);
		struct q1wmr_vt t = {g_vt[h].on, g_vt[h].off_since, g_vt[h].gone_until};
		const int told = q1wmr_hal_vt_step(&t, why, now); /* the off held 0.5 s, the 0.5 s listed disconnected */
		const int on = t.on;
		if (on && why)
			id = g_vt[h].id; /* held: the one it stood in for */
		const int asleep = on && c && __atomic_load_n(&c->asleep, __ATOMIC_ACQUIRE);
		g_vt[h].off_since = t.off_since;
		if (told || asleep != g_vt[h].asleep || (on && id != g_vt[h].id)) {
			if (on != g_vt[h].on)
				LOG("%s hand: %s%s%s%s%s%s\n", h ? "right" : "left",
				    on ? "the WMR controller stands in for the Touch one" : "the Touch controller itself again:",
				    on ? "" : why & 1 ? " the driver's off" : "", on ? "" : why & 2 ? " no WMR sample" : "",
				    on ? "" : why & 4 ? " no Touch controller" : "", on ? "" : why & 8 ? " no calibration" : "",
				    on ? "" : why & 16 ? " no information" : "");
			g_vt[h].id = id;
			__atomic_store_n(&g_vt[h].asleep, asleep, __ATOMIC_RELEASE);
			__atomic_store_n(&g_vt[h].gone_until, t.gone_until, __ATOMIC_RELEASE);
			__atomic_store_n(&g_vt[h].on, on, __ATOMIC_RELEASE);
			g_vgen++;
		}
	}
	__atomic_store_n(&g_vt_busy, 0, __ATOMIC_RELEASE);
}

/* the hand whose WMR controller stands in under this id now, else -1 */
static int vt_hand(uint64_t id)
{
	for (int h = 0; h < 2; h++)
		if (__atomic_load_n(&g_vt[h].on, __ATOMIC_ACQUIRE) && g_vt[h].id == id)
			return h;
	return -1;
}

/* the HAL's device thread: libsyncboss' list as it is */
static void pads_learn(const struct sb_device *d, int n)
{
	const int64_t now = mono_ns();
	int k = 0;
	for (int i = 0; i < n && k < PADS; i++) {
		if (d[i].type != 2 || d[i].subtype < 1 || d[i].subtype > 2)
			continue;
		const int awake = d[i].connected && !d[i].asleep;
		if (g_pad[k].id != d[i].id || !__atomic_load_n(&g_pad[k].awake, __ATOMIC_ACQUIRE))
			g_pad[k].awake_since = now;
		__atomic_store_n(&g_pad[k].awake, 0, __ATOMIC_RELEASE);
		g_pad[k].id = d[i].id, g_pad[k].hand = (int)d[i].subtype - 1;
		__atomic_store_n(&g_pad[k++].awake, awake, __ATOMIC_RELEASE);
	}
	for (; k < PADS; k++)
		__atomic_store_n(&g_pad[k].awake, 0, __ATOMIC_RELEASE);
}

/* the list Meta's software gets: a Touch controller stood in for is connected, awake or at rest as the WMR one (with its information,
 * from the cache when libsyncboss has none: q1wmr_hal_info_list) */
static void list_edit(struct sb_device *out, int n)
{
	for (int i = 0; i < n; i++) {
		const int h = vt_hand(out[i].id);
		if (h < 0 || out[i].type != 2)
			continue;
		if (__atomic_load_n(&g_vt[h].gone_until, __ATOMIC_ACQUIRE)) { /* as it begins (vt_update) */
			out[i].connected = 0, out[i].asleep = 0;
			continue;
		}
		q1wmr_hal_info_list(&out[i], q1wmr_hal_info_of(g_info, PADS, out[i].id),
		                    __atomic_load_n(&g_vt[h].asleep, __ATOMIC_ACQUIRE));
	}
}

/* The thread inside libsyncboss' wait for us. That wait ends with a call to syncboss_input_enumerate through its own
 * PLT, which this library takes too: there it must be libsyncboss' own, the wait below adds ours once. 2026-12-21: it
 * added our part a second time, so the generation the HAL got back never was libsyncboss' plus ours, and every wait
 * after the first change of a stand-in returned at once: the HAL's controller thread asked SyncBoss for the list every
 * 5 ms, and logged three lines each time (~300 lines a second in the journal, controllers on or off). */
static int g_waiting_tid;

EXPORT int syncboss_input_enumerate(void *hal, struct sb_device *out, int *count, uint32_t *gen)
{
	REAL(int, "syncboss_input_enumerate", void *, struct sb_device *, int *, uint32_t *);
	if (!real)
		return -ENOSYS;
	if (__atomic_load_n(&g_waiting_tid, __ATOMIC_ACQUIRE) == gettid())
		return real(hal, out, count, gen);
	uint32_t g = 0;
	const int r = real(hal, out, count, &g);
	if (!r && out && count)
		pads_learn(out, *count), info_learn(out, *count);
	vt_update(1);
	if (!r && out && count) {
		vt_sleep_real(hal, mono_ns());
		list_edit(out, *count);
	}
	if (gen) {
		*gen = g + (g_vgen << VGEN_SHIFT);
		g_seen_vgen = g_vgen;
	}
	return r;
}

/* The caller waits for a generation other than its own: libsyncboss' changes and ours are one number to it. The wait
 * goes to libsyncboss in slices, with a look at the stand-ins between them. libsyncboss' wait returns 0 when its time is
 * up as when the generation changed (read in its code, 2026-12-19): a slice ending with the same generation is one more
 * slice, not a change. (03d96b9's, as it was.) */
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
		vt_update(1);
		if (g_vgen != g_seen_vgen) {
			if (count)
				*count = cap;
			return syncboss_input_enumerate(hal, out, count, gen);
		}
		vt_sleep_real(hal, mono_ns()); /* one awake for 3 s since the last list */
		const uint32_t slice = left < 250 ? left : 250;
		const uint32_t want = *gen - (g_seen_vgen << VGEN_SHIFT);
		uint32_t g = want;
		if (count)
			*count = cap;
		__atomic_store_n(&g_waiting_tid, gettid(), __ATOMIC_RELEASE);
		int r = real(hal, &g, slice, out, count);
		__atomic_store_n(&g_waiting_tid, 0, __ATOMIC_RELEASE);
		const int slice_over = r == -ETIMEDOUT || (r == 0 && g == want);
		if (!slice_over || left <= slice) {
			if (!r && out && count && g != want) {
				pads_learn(out, *count), info_learn(out, *count);
				vt_sleep_real(hal, mono_ns());
				list_edit(out, *count);
			}
			*gen = g + (g_seen_vgen << VGEN_SHIFT);
			return r;
		}
		left -= slice;
	}
}

/* vibrations go from SteamVR's driver to q1wmrd; Meta's sleep and wake of a controller stood in for are for nobody */
#define OURS_OR_REAL(name, params, types, args) \
	EXPORT int name params \
	{ \
		REAL(int, #name, types); \
		return vt_hand(id) >= 0 ? 0 : real ? real args : -ENOSYS; \
	}
#define T(...) __VA_ARGS__
OURS_OR_REAL(syncboss_input_set_haptic, (void *hal, uint64_t id, uint8_t amp), T(void *, uint64_t, uint8_t), (hal, id, amp))
OURS_OR_REAL(syncboss_input_send_haptic_syncbuffer, (void *hal, uint64_t id, void *b), T(void *, uint64_t, void *), (hal, id, b))
OURS_OR_REAL(syncboss_input_append_haptic_syncbuffer, (void *hal, uint64_t id, void *b), T(void *, uint64_t, void *), (hal, id, b))
OURS_OR_REAL(syncboss_input_sleep, (void *hal, uint64_t id), T(void *, uint64_t), (hal, id))
OURS_OR_REAL(syncboss_input_wake, (void *hal, uint64_t id), T(void *, uint64_t), (hal, id))

/* ---- the stream ----------------------------------------------------------------------------------------------------- */

#define INPUT_NS 20000000ll /* an input record every 20 ms */
static struct {
	struct sb_clock clock;
	struct q1wmr_feed feed[2];
	int on[2];
	uint64_t seq;
	int64_t input_at[2];
	int64_t real_input_at[2]; /* the real one's last input record (its buttons go on to Meta's software) */
	uint64_t last_us[2];
	uint64_t head_us; /* the last headset IMU record's time */
	unsigned given[2], dropped[2];
	int64_t said;
} st; /* the HAL's stream thread only */

/* One record of ours into rec, 0 when none is due (03d96b9's, the samples now in the Touch IMU's axes) */
static int stream_next(struct sb_record *rec)
{
	if (!g_shm || !st.clock.have)
		return 0;
	for (int h = 0; h < 2; h++) {
		/* at rest: no IMU, as a Touch controller put down */
		const int on = __atomic_load_n(&g_vt[h].on, __ATOMIC_ACQUIRE) && !__atomic_load_n(&g_vt[h].asleep, __ATOMIC_ACQUIRE) &&
		               !__atomic_load_n(&g_vt[h].gone_until, __ATOMIC_ACQUIRE); /* nor while listed disconnected */
		if (on != st.on[h]) {
			st.on[h] = on;
			memset(&st.feed[h], 0, sizeof(st.feed[h]));
			st.last_us[h] = 0;
		}
		if (!on)
			continue;
		const uint64_t id = g_vt[h].id;
		int64_t t;
		float a[3], g[3];
		if (q1wmr_feed_next(&st.feed[h], &g_shm->hand[h], mono_ns(), &t, a, g)) {
			const uint64_t us = (uint64_t)((t - sb_clock_offset(&st.clock)) / 1000);
			if (us <= st.last_us[h])
				continue; /* the clock was corrected backwards: skip until it has caught up */
			/* never ahead of the headset's own records: a record from the future ends the controller's IMU in Meta's
			 * tracker for good (q1wmr_feed_next) */
			if (st.head_us && us > st.head_us + Q1WMR_HAL_AHEAD_NS / 1000)
				continue;
			st.last_us[h] = us;
			struct sb_imu d = {.id = id, .ts_us = us};
			q1wmr_hal_to_raw(&g_vt[h].cal, 0, a, d.accel);
			q1wmr_hal_to_raw(&g_vt[h].cal, 1, g, d.gyro);
			rec->type = SB_REC_CTRL_IMU;
			memset(rec->data, 0, sizeof(rec->data));
			memcpy(rec->data, &d, sizeof(d));
			st.given[h]++;
			return 1;
		}
		/* none while the real one sends its own (awake: its buttons are what takes it back from the WMR one) */
		if (st.last_us[h] && st.feed[h].next - st.input_at[h] >= INPUT_NS && mono_ns() - st.real_input_at[h] > 100000000ll) {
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

/* the HAL's stream thread */
EXPORT int syncboss_wait_on_stream_data_exclusive(void *hal, int timeout_ms, struct sb_record *rec)
{
	REAL(int, "syncboss_wait_on_stream_data_exclusive", void *, int, struct sb_record *);
	if (!real)
		return -ENOSYS;
	static int64_t looked;
	const int64_t now = mono_ns();
	if (now - looked >= 250000000ll) {
		looked = now;
		vt_update(0);
		const int wide = q1wmr_hal_awake(g_shm, now);
		if (__atomic_load_n(&g_exp_have, __ATOMIC_ACQUIRE) && wide != __atomic_load_n(&g_exp_wide, __ATOMIC_ACQUIRE))
			exposure_set(hal, wide);
		if (now - st.said > 10000000000ll) {
			for (int h = 0; h < 2; h++)
				if (st.given[h] || st.dropped[h])
					LOG("%s hand: %u IMU records given for the WMR controller, %u of the Touch one's kept back in 10 s\n",
					    h ? "right" : "left", st.given[h], st.dropped[h]);
			st.said = now;
			memset(st.given, 0, sizeof(st.given));
			memset(st.dropped, 0, sizeof(st.dropped));
		}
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
		} else if (rec->type == SB_REC_CTRL_INPUT && vt_hand(id) >= 0) {
			st.real_input_at[vt_hand(id)] = mono_ns(); /* its buttons: on to Meta's software (wmr_mode.h's hotswap) */
		} else if ((rec->type == SB_REC_CTRL_IMU || rec->type == SB_REC_CTRL_LOSS || rec->type == SB_REC_CTRL_ADC) &&
		           vt_hand(id) >= 0) {
			st.dropped[vt_hand(id)]++;
			continue; /* the Touch controller a WMR one stands in for: its motion is not the one Meta's tracker follows */
		}
		return r;
	}
}
