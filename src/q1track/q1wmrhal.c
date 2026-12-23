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
 * And a WMR controller in use is a Touch controller for Meta's tracking (src/q1wmr/q1vtouch_shm.h, while driver_quest1 says
 * so), for Meta's tracker to carry it on when the driver's loses it (user, 2026-12-20: "make it pass for a Touch and use
 * Meta's prediction"). A made-up one of our own since 2026-12-23 (src/q1wmr/q1vtouch_model.h: one a hand, its id, its LEDs,
 * its calibration): it is added to libsyncboss' list, its IMU records are the WMR controller's, and camtap draws its
 * LEDs where the WMR controller is. No real Touch controller is needed, and nothing outlives a restart. While it is on, the
 * hand's real ones (Quest 1 and Quest 2) are listed as not connected and their motion is dropped, but their buttons go on
 * under our id: a press on one takes the hand back (wmr_mode.h, WmrHotswap). An awake Quest 1 one is put to sleep. The
 * driver is told what is ours and what is real (src/q1wmr/q1vtouch_hal_shm.h).
 * From 2026-12-19 to 2026-12-20 this library gave Meta's tracking the WMR controllers on their own LED model instead: its
 * tracker took one for the other. From then to 2026-12-23 they borrowed their hand's Quest 1 Touch controller. The WMR
 * controllers' own tracking is driver_quest1's (src/steamvr-quest1/wmr_track.h) all the same.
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

#include "../q1wmr/q1vtouch_hal_shm.h"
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

#define PADS 8
/* the real Touch controllers of libsyncboss' last list, before ours: a slot is a controller's for good. The device thread writes,
 * the stream thread reads; the id last */
static struct { uint64_t id; int hand, type, connected, awake; int64_t awake_since; } g_pad[PADS];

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

/* Each hand's stand-in, decided by vt_update (the device and the stream threads, one at a time) */
static struct {
	int on, asleep;     /* the WMR controller stands in; at rest (listed asleep, as a Touch put down) */
	int listed;         /* ours has been in the list (the device thread's) */
	int full;           /* no room for it in the caller's list (the device thread's) */
	int shown;          /* the HAL's device thread was given it disconnected since the stand-in began */
	int cal_checked;    /* its calibration in the HAL's cache is ours of today */
	int64_t slept_at;   /* when a real one of the hand was last put to sleep */
	int64_t off_since;  /* since when it would be off (vt_update) */
	int64_t gone_until; /* listed disconnected until then, as it begins (vt_update) */
} g_vt[2];
static uint32_t g_vgen;      /* changes of on / asleep / gone */
static uint32_t g_seen_vgen; /* g_vgen in the generation the caller got last */
#define VGEN_SHIFT 20

#ifndef CAL_CACHE /* where the sensors HAL keeps each controller's calibration, by its id */
#define CAL_CACHE "/data/vendor/misc/sensors/controllercal/%016llx"
#endif

/* What the HAL keeps as ours' calibration must be the one the driver draws: another (an older version's) is removed, and the HAL
 * asks for it again at the list it gets next (syncboss_input_get_calibration_data, below). Before ours is listed: ovrstub
 * announces a controller once the file is there. The device thread's. */
static void cal_check(int h)
{
	static char want[8192], have[8300];
	char path[128];
	const size_t len = q1vtouch_calibration(h, want, sizeof(want));
	g_vt[h].cal_checked = 1;
	snprintf(path, sizeof(path), CAL_CACHE, (unsigned long long)Q1VTOUCH_ID(h));
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	const ssize_t n = read(fd, have, sizeof(have));
	close(fd);
	if (n >= 0 && q1wmr_hal_cached(have, (size_t)n, want, len))
		return;
	LOG("%s hand: another calibration was kept for our Touch controller: %s\n", h ? "right" : "left",
	    unlink(path) ? "not removed" : "removed");
}

/* What the driver is told (q1vtouch_hal_shm.h); without that file nothing stands in: the driver would take ours for a real one */
static struct q1vthal_shm *g_said;
static int64_t g_down_ns[2]; /* the last record of a real one of the hand with something pressed (the stream thread's) */
static void said_open(void)
{
	static int64_t next;
	const int64_t now = mono_ns();
	if (g_said || now < next)
		return;
	next = now + 5000000000ll;
	const int fd = open(Q1VTHAL_SHM_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	void *p = MAP_FAILED;
	if (fd >= 0) {
		fchmod(fd, 0644); /* read by SteamVR's user */
		if (!ftruncate(fd, sizeof(struct q1vthal_shm)))
			p = mmap(NULL, sizeof(struct q1vthal_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		close(fd);
	}
	if (p == MAP_FAILED) {
		LOG("%s cannot be made: no WMR controller for Meta's tracking\n", Q1VTHAL_SHM_PATH); /* (errno: not with bionic) */
		return;
	}
	g_said = p;
}

static void say(int64_t now)
{
	struct q1vthal_shm *s = g_said;
	if (!s)
		return;
	__atomic_store_n(&s->seq, s->seq | 1, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	for (int h = 0; h < 2; h++) {
		uint32_t real = 0;
		for (int k = 0; k < PADS; k++)
			real |= g_pad[k].id && g_pad[k].hand == h && __atomic_load_n(&g_pad[k].connected, __ATOMIC_ACQUIRE);
		s->real[h] = real;
		s->down_ns[h] = __atomic_load_n(&g_down_ns[h], __ATOMIC_ACQUIRE);
		if (g_vt[h].on)
			s->ours_ns[h] = now;
	}
	s->magic = Q1VTHAL_MAGIC, s->version = Q1VTHAL_VERSION;
	s->writer_pid = (uint32_t)getpid();
	s->update_ns = now;
	__atomic_store_n(&s->seq, (s->seq | 1) + 1, __ATOMIC_RELEASE);
}

/* A real Quest 1 Touch controller of a hand standing in is put to sleep once it has been awake for 3 s: its LEDs flash in
 * the WMR controllers' frames. Not at once: a press on it wakes it, and takes it back from the WMR one (driver_quest1's
 * hotswap, wmr_mode.h), which needs its buttons (they go on to Meta's software). Once in 10 s at most, from the HAL's device
 * thread (2026-12-20: called every 2 s from the stream thread, it stalled the stream and the head's tracking broke). */
static void vt_sleep_real(void *hal, int64_t now)
{
	REAL(int, "syncboss_input_sleep", void *, uint64_t);
	for (int k = 0; real && k < PADS; k++) {
		const int h = g_pad[k].hand;
		if (!g_pad[k].id || g_pad[k].type != SB_LCON || !__atomic_load_n(&g_pad[k].awake, __ATOMIC_ACQUIRE) || !g_vt[h].on ||
		    now - g_pad[k].awake_since < 3000000000ll || now - g_vt[h].slept_at < 10000000000ll)
			continue;
		g_vt[h].slept_at = now;
		const int r = real(hal, g_pad[k].id);
		LOG("%s Touch controller put to sleep, the WMR one has its hand (%d, %.1f ms)\n", h ? "right" : "left", r,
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
	said_open();
	const int64_t now = mono_ns();
	static struct q1vtouch_shm v; /* the header only (q1vtouch_read_head); vt_update's only */
	static int64_t read_at;
	const int have = g_vt_map && q1vtouch_read_head(g_vt_map, &v, 4);
	if (have)
		read_at = now;
	/* a copy that crossed the driver's write: the last one holds, judged as when it was read */
	const int fresh_copy = have || q1vtouch_keep(have, now, read_at);
	for (int h = 0; h < 2; h++) {
		const struct q1wmr_controller *c = g_shm ? &g_shm->hand[h] : NULL;
		const int fresh = c && __atomic_load_n(&c->connected, __ATOMIC_ACQUIRE) &&
		                  now - __atomic_load_n(&c->time_ns, __ATOMIC_ACQUIRE) < Q1WMR_HAL_STALE_NS;
		const int why = (fresh_copy && q1vtouch_on(&v, h, read_at) ? 0 : 1) | (fresh ? 0 : 2) |
		                (__atomic_load_n(&g_vt[h].full, __ATOMIC_ACQUIRE) ? 4 : 0) | (g_said ? 0 : 8);
		struct q1wmr_vt t = {g_vt[h].on, g_vt[h].off_since, g_vt[h].gone_until, __atomic_load_n(&g_vt[h].shown, __ATOMIC_ACQUIRE)};
		const int told = q1wmr_hal_vt_step(&t, why, now); /* the off held 0.5 s, the 0.5 s listed disconnected */
		const int on = t.on;
		const int asleep = on && c && __atomic_load_n(&c->asleep, __ATOMIC_ACQUIRE);
		g_vt[h].off_since = t.off_since;
		if (told || asleep != g_vt[h].asleep) {
			if (on != g_vt[h].on)
				LOG("%s hand: %s%s%s%s%s\n", h ? "right" : "left",
				    on ? "the WMR controller is our Touch controller for Meta's tracking" : "our Touch controller off:",
				    on ? "" : why & 1 ? " the driver's off" : "", on ? "" : why & 2 ? " no WMR sample" : "",
				    on ? "" : why & 4 ? " no room in the list" : "", on ? "" : why & 8 ? " no file to tell the driver" : "");
			__atomic_store_n(&g_vt[h].shown, t.shown, __ATOMIC_RELEASE);
			__atomic_store_n(&g_vt[h].asleep, asleep, __ATOMIC_RELEASE);
			__atomic_store_n(&g_vt[h].gone_until, t.gone_until, __ATOMIC_RELEASE);
			__atomic_store_n(&g_vt[h].on, on, __ATOMIC_RELEASE);
			g_vgen++;
		}
		if (device && on && !g_vt[h].cal_checked)
			cal_check(h);
	}
	say(now); /* before the HAL gets the list: the driver knows first */
	__atomic_store_n(&g_vt_busy, 0, __ATOMIC_RELEASE);
}

/* the hand of a real Touch controller, else -1 */
static int real_hand(uint64_t id)
{
	for (int k = 0; id && k < PADS; k++)
		if (__atomic_load_n(&g_pad[k].id, __ATOMIC_ACQUIRE) == id)
			return g_pad[k].hand;
	return -1;
}

/* a real one is pressed: the driver knows at once (the stream thread's; the device thread busy with the file: at the next record) */
static void real_down(int h)
{
	const int64_t now = mono_ns();
	__atomic_store_n(&g_down_ns[h], now, __ATOMIC_RELEASE);
	if (__atomic_exchange_n(&g_vt_busy, 1, __ATOMIC_ACQUIRE))
		return;
	say(now);
	__atomic_store_n(&g_vt_busy, 0, __ATOMIC_RELEASE);
}

/* the HAL's device thread: libsyncboss' list as it is */
static void pads_learn(const struct sb_device *d, int n)
{
	const int64_t now = mono_ns();
	int there[PADS] = {0};
	for (int i = 0; i < n; i++) {
		const int h = q1wmr_hal_hand(&d[i]);
		if (h < 0 || !d[i].id)
			continue;
		int k = 0;
		while (k < PADS && g_pad[k].id != d[i].id)
			k++;
		if (k == PADS) { /* a new one: an empty slot, else one that is not connected */
			for (k = 0; k < PADS && g_pad[k].id; k++)
				;
			for (int j = 0; k == PADS && j < PADS; j++)
				if (!g_pad[j].connected)
					k = j;
			if (k == PADS)
				continue;
			__atomic_store_n(&g_pad[k].id, 0, __ATOMIC_RELEASE);
			g_pad[k].connected = g_pad[k].awake = 0;
		}
		const int awake = d[i].connected && !d[i].asleep;
		if (awake && !g_pad[k].awake)
			g_pad[k].awake_since = now;
		there[k] = 1;
		g_pad[k].hand = h, g_pad[k].type = (int)d[i].type;
		__atomic_store_n(&g_pad[k].awake, awake, __ATOMIC_RELEASE);
		__atomic_store_n(&g_pad[k].connected, d[i].connected != 0, __ATOMIC_RELEASE);
		__atomic_store_n(&g_pad[k].id, d[i].id, __ATOMIC_RELEASE);
	}
	for (int k = 0; k < PADS; k++)
		if (!there[k]) { /* no longer in the list */
			__atomic_store_n(&g_pad[k].awake, 0, __ATOMIC_RELEASE);
			__atomic_store_n(&g_pad[k].connected, 0, __ATOMIC_RELEASE);
		}
}

/* the list Meta's software gets (q1wmr_hal_list). waited: the HAL's device thread's, the one that tells trackingservice of a
 * disconnection; the HAL lists from its other threads too (getPairedControllers). */
static int list_edit(struct sb_device *out, int n, int cap, int waited)
{
	struct q1wmr_ours o[2];
	int full[2];
	for (int h = 0; h < 2; h++) {
		o[h].on = __atomic_load_n(&g_vt[h].on, __ATOMIC_ACQUIRE);
		o[h].gone = __atomic_load_n(&g_vt[h].gone_until, __ATOMIC_ACQUIRE) != 0;
		o[h].asleep = __atomic_load_n(&g_vt[h].asleep, __ATOMIC_ACQUIRE);
		o[h].listed = g_vt[h].listed;
	}
	n = q1wmr_hal_list(out, n, cap, o, full);
	for (int h = 0; h < 2; h++) {
		if (full[h] && !g_vt[h].full)
			LOG("no room for our %s Touch controller in a list of %d\n", h ? "right" : "left", cap);
		__atomic_store_n(&g_vt[h].full, full[h], __ATOMIC_RELEASE);
		g_vt[h].listed = o[h].listed;
		if (waited && !full[h] && o[h].on && o[h].gone)
			__atomic_store_n(&g_vt[h].shown, 1, __ATOMIC_RELEASE);
	}
	return n;
}

/* The thread inside libsyncboss' wait for us. That wait ends with a call to syncboss_input_enumerate through its own
 * PLT, which this library takes too: there it must be libsyncboss' own, the wait below adds ours once. 2026-12-21: it
 * added our part a second time, so the generation the HAL got back never was libsyncboss' plus ours, and every wait
 * after the first change of a stand-in returned at once: the HAL's controller thread asked SyncBoss for the list every
 * 5 ms, and logged three lines each time (~300 lines a second in the journal, controllers on or off). */
static int g_waiting_tid;

static int enumerate(void *hal, struct sb_device *out, int *count, uint32_t *gen, int waited)
{
	REAL(int, "syncboss_input_enumerate", void *, struct sb_device *, int *, uint32_t *);
	if (!real)
		return -ENOSYS;
	if (__atomic_load_n(&g_waiting_tid, __ATOMIC_ACQUIRE) == gettid())
		return real(hal, out, count, gen);
	const int cap = count ? *count : 0;
	uint32_t g = 0;
	const int r = real(hal, out, count, &g);
	if (!r && out && count)
		pads_learn(out, *count);
	vt_update(1);
	const uint32_t vgen = g_vgen; /* before the list: a change during it is the next wait's */
	if (!r && out && count) {
		vt_sleep_real(hal, mono_ns());
		*count = list_edit(out, *count, cap, waited);
	}
	if (gen) {
		*gen = g + (vgen << VGEN_SHIFT);
		g_seen_vgen = vgen;
	}
	return r;
}

EXPORT int syncboss_input_enumerate(void *hal, struct sb_device *out, int *count, uint32_t *gen)
{
	return enumerate(hal, out, count, gen, 0);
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
				*count = cap; /* a slice left libsyncboss' own count there: without a Touch controller ours had no room */
			return enumerate(hal, out, count, gen, 1);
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
			if (!r && out && count) {
				if (g != want)
					pads_learn(out, *count), vt_sleep_real(hal, mono_ns());
				*count = list_edit(out, *count, cap, 1);
			}
			*gen = g + (g_seen_vgen << VGEN_SHIFT);
			return r;
		}
		left -= slice;
	}
}

/* ---- what is asked about one controller: ours is answered here, libsyncboss does not know it -------------------------- */

EXPORT int syncboss_input_get_calibration_data(void *hal, uint64_t id, uint16_t *version, char *buf, size_t *len)
{
	REAL(int, "syncboss_input_get_calibration_data", void *, uint64_t, uint16_t *, char *, size_t *);
	if (!q1vtouch_is_id(id))
		return real ? real(hal, id, version, buf, len) : -ENOSYS;
	const int h = id == Q1VTOUCH_ID(1);
	const size_t n = q1vtouch_calibration(h, buf, *len);
	LOG("our %s Touch controller's calibration given (%zu bytes)\n", h ? "right" : "left", n);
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
	if (!q1vtouch_is_id(id))
		return real ? real(hal, id, cfg) : -ENOSYS;
	cfg[0] = 0;  /* period, us */
	cfg[1] = 35; /* on time, us */
	return 0;
}

/* vibrations go from SteamVR's driver to q1wmrd; a WMR controller sleeps by itself; it has no pairing: such a request, about an
 * id that no controller has, must not reach the radio */
#define OURS_OR_REAL(name, ours, params, types, args) \
	EXPORT int name params \
	{ \
		REAL(int, #name, types); \
		return q1vtouch_is_id(id) ? (ours) : real ? real args : -ENOSYS; \
	}
#define T(...) __VA_ARGS__
OURS_OR_REAL(syncboss_input_set_haptic, 0, (void *hal, uint64_t id, uint8_t amp), T(void *, uint64_t, uint8_t), (hal, id, amp))
OURS_OR_REAL(syncboss_input_send_haptic_syncbuffer, 0, (void *hal, uint64_t id, void *b), T(void *, uint64_t, void *), (hal, id, b))
OURS_OR_REAL(syncboss_input_append_haptic_syncbuffer, 0, (void *hal, uint64_t id, void *b), T(void *, uint64_t, void *), (hal, id, b))
OURS_OR_REAL(syncboss_input_sleep, 0, (void *hal, uint64_t id), T(void *, uint64_t), (hal, id))
OURS_OR_REAL(syncboss_input_wake, 0, (void *hal, uint64_t id), T(void *, uint64_t), (hal, id))
OURS_OR_REAL(syncboss_input_pair, -EINVAL, (void *hal, uint64_t id), T(void *, uint64_t), (hal, id))
OURS_OR_REAL(syncboss_input_unpair, -EINVAL, (void *hal, uint64_t id), T(void *, uint64_t), (hal, id))

/* ---- the stream ----------------------------------------------------------------------------------------------------- */

#define INPUT_NS 20000000ll /* an input record every 20 ms */
static struct {
	struct sb_clock clock;
	struct q1wmr_feed feed[2];
	int on[2];
	uint64_t seq;
	int64_t input_at[2];
	int64_t real_input_at[2]; /* a real one's last input record (its buttons go on to Meta's software, as ours') */
	uint64_t last_us[2];
	uint64_t head_us; /* the last headset IMU record's time */
	unsigned given[2], dropped[2];
	int64_t said;
} st; /* the HAL's stream thread only */

/* One record of ours into rec, 0 when none is due (03d96b9's). The calibration we give is the identity: the records carry the samples
 * as they are. */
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
		const uint64_t id = Q1VTOUCH_ID(h);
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
			memcpy(d.accel, a, sizeof(a));
			memcpy(d.gyro, g, sizeof(g));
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
					LOG("%s hand: %u IMU records given for the WMR controller, %u of the real Touch one's kept back in 10 s\n",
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
		} else if (rec->type == SB_REC_CTRL_INPUT || rec->type == SB_REC_CTRL_IMU || rec->type == SB_REC_CTRL_11 ||
		           rec->type == SB_REC_CTRL_LOSS || rec->type == SB_REC_CTRL_ADC) {
			const int h = real_hand(id);
			if (h >= 0 && rec->type == SB_REC_CTRL_INPUT) {
				struct sb_input d;
				memcpy(&d, rec->data, sizeof(d));
				if (q1wmr_hal_down(&d))
					real_down(h);
			}
			if (h < 0 || !__atomic_load_n(&g_vt[h].on, __ATOMIC_ACQUIRE))
				return r;
			if (rec->type != SB_REC_CTRL_INPUT) {
				st.dropped[h]++;
				continue; /* a real Touch controller whose hand a WMR one has: listed as not connected */
			}
			/* its buttons go on to Meta's software as ours': a press takes the hand back (wmr_mode.h's hotswap) */
			const uint64_t ours = Q1VTOUCH_ID(h);
			memcpy(rec->data, &ours, sizeof(ours));
			st.real_input_at[h] = mono_ns();
		}
		return r;
	}
}
