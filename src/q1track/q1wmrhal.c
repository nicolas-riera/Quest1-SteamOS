/*
 * q1wmrhal: the CONTROLLER frames exposed for the Windows Mixed Reality controllers' LEDs while one is awake (issue #76,
 * docs/wmr-controllers.md). A bionic library in the sensors HAL's LD_PRELOAD, built like q1trackd (build.sh).
 *
 * And the Touch controller whose place a WMR one has taken is put to sleep, as Meta's own software does with one left still
 * (user, 2026-12-20: they stayed on and connected): its LEDs off, its battery spared. A button wakes it; it sleeps again
 * while the WMR controller is there.
 *
 * Nothing else: Meta's tracking keeps its Touch controllers, their calibration and their records. From 2026-12-19 to
 * 2026-12-20 this library gave the WMR controllers to Meta's tracking in the Touch controllers' place. Its tracker took
 * one WMR controller for the other, and once they were switched off it went on with their LED model for the Touch
 * controllers of the hands, which were then not tracked until it was restarted (user, 2026-12-20). The WMR controllers are
 * tracked by driver_quest1 since (src/steamvr-quest1/wmr_track.h).
 *
 * Cost: no thread of its own. The HAL's stream thread comes by for every headset IMU sample (1000 a second): four times a
 * second it looks at q1wmrd's shared memory.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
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
	return exposure_set(hal, q1wmr_hal_awake(__atomic_load_n(&g_shm, __ATOMIC_ACQUIRE), mono_ns()));
}

/* ---- the Touch controllers the WMR ones replace ---- */

#define PADS 4
static struct { uint64_t id; int hand, awake; } g_pad[PADS]; /* from the last enumeration */
static int64_t g_slept[PADS];

/* the HAL's device thread: which Touch controllers are awake */
static void pads_learn(const struct sb_device *d, int n)
{
	int k = 0;
	for (int i = 0; i < n && k < PADS; i++) {
		if (d[i].type != 2 || d[i].subtype < 1 || d[i].subtype > 2)
			continue;
		__atomic_store_n(&g_pad[k].awake, 0, __ATOMIC_RELEASE);
		g_pad[k].id = d[i].id, g_pad[k].hand = (int)d[i].subtype - 1;
		__atomic_store_n(&g_pad[k++].awake, d[i].connected && !d[i].asleep, __ATOMIC_RELEASE);
	}
	for (; k < PADS; k++)
		__atomic_store_n(&g_pad[k].awake, 0, __ATOMIC_RELEASE);
}

/* asked again every 2 s while one stays awake (it is held, or the message was lost). syncboss_input_sleep() sends the
 * controller one message and keeps nothing: any thread may call it (read in its code, 2026-12-20). */
static void pads_sleep(void *hal, int64_t now)
{
	REAL(int, "syncboss_input_sleep", void *, uint64_t);
	for (int k = 0; real && k < PADS; k++) {
		if (!__atomic_load_n(&g_pad[k].awake, __ATOMIC_ACQUIRE) || now - g_slept[k] < 2000000000ll ||
		    !q1wmr_hal_touch_off(g_shm, g_pad[k].hand, now))
			continue;
		const int r = real(hal, g_pad[k].id);
		LOG("%s Touch controller put to sleep, a WMR one has its place (%d)\n", g_pad[k].hand ? "right" : "left", r);
		g_slept[k] = now;
	}
}

EXPORT int syncboss_input_enumerate(void *hal, struct sb_device *out, int *count, uint32_t *gen)
{
	REAL(int, "syncboss_input_enumerate", void *, struct sb_device *, int *, uint32_t *);
	const int r = real ? real(hal, out, count, gen) : -ENOSYS;
	if (!r && out && count)
		pads_learn(out, *count);
	return r;
}

EXPORT int syncboss_input_wait_for_device_change_and_enumerate(void *hal, uint32_t *gen, uint32_t timeout_ms,
                                                               struct sb_device *out, int *count)
{
	REAL(int, "syncboss_input_wait_for_device_change_and_enumerate", void *, uint32_t *, uint32_t, struct sb_device *,
	     int *);
	const uint32_t before = gen ? *gen : 0;
	const int r = real ? real(hal, gen, timeout_ms, out, count) : -ENOSYS;
	if (!r && out && count && gen && *gen != before) /* 0 also when the time is up, the list not filled */
		pads_learn(out, *count);
	return r;
}

/* the HAL's stream thread */
EXPORT int syncboss_wait_on_stream_data_exclusive(void *hal, int timeout_ms, void *rec)
{
	REAL(int, "syncboss_wait_on_stream_data_exclusive", void *, int, void *);
	if (!real)
		return -ENOSYS;
	static int64_t looked;
	const int64_t now = mono_ns();
	if (now - looked >= 250000000ll) {
		looked = now;
		shm_check();
		const int wide = q1wmr_hal_awake(g_shm, now);
		if (__atomic_load_n(&g_exp_have, __ATOMIC_ACQUIRE) && wide != __atomic_load_n(&g_exp_wide, __ATOMIC_ACQUIRE))
			exposure_set(hal, wide);
		pads_sleep(hal, now);
	}
	return real(hal, timeout_ms, rec);
}
