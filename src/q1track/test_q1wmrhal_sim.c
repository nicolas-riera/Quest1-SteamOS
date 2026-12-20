/*
 * test_q1wmrhal_sim.c: q1wmrhal.c as it is, between a simulated Meta sensors HAL and a simulated libsyncboss, with a
 * simulated q1wmrd (issue #76, docs/wmr-controllers.md, "The sandbox"). Built and run by tests/test_native.py (POSIX).
 *
 * The worn tests of 2026-12-19 failed in this layer twice: the Touch controllers put to sleep at once for 2 minutes after
 * the WMR ones were switched off, and a controller switched on reaching Meta's tracking a minute late. Each scenario
 * below is what a person does (a controller switched on, put down, switched off; q1wmrd dying), with what Meta's
 * software must then see within a deadline: which controller has each hand, its calibration, its IMU records, the
 * exposure. Every scenario runs in its own process (the shim's state is static), in real time, ~1 minute in all.
 *
 * What the simulated HAL does: its device thread calls the wait with 1000 ms and 6 entries and calls it again at once,
 * whatever it returned (read in vendor.oculus.hardware.sensors@1.0-service, 0x59004-0x595fc, 2026-12-20); its stream
 * thread pumps the records. What the logs showed of Meta's side (docs/controllers-native.md, docs/wmr-controllers.md):
 * one place a hand, given to the first controller listed on it, any other ignored; the calibration taken at each
 * connection from the cache file, which the HAL fills from the controller as soon as it is missing (seen on the headset,
 * 2026-12-20). libsyncboss' wait returns 0 when its time is up (read in its code, 2026-12-19).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char sim_shm_path[128], sim_cal_fmt[128], sim_dir[64];
#define Q1WMR_SHM_PATH sim_shm_path
#define CAL_CACHE sim_cal_fmt
#define dlsym sim_dlsym /* the shim's REAL() finds the simulated libsyncboss */
#include "q1wmrhal.c"
#undef dlsym

static int64_t now_ns(void) { return mono_ns(); }
static int sim_log(void) /* Q1SIM_LOG=1: the shim's log and the lists the HAL gets, on stderr */
{
	const char *e = getenv("Q1SIM_LOG");
	return e && *e;
}
static void sleep_ms(int ms)
{
	struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000l};
	while (nanosleep(&t, &t) && errno == EINTR) {
	}
}

/* ---- the simulated libsyncboss: two paired Touch controllers ------------------------------------------------------- */

#define TOUCH_AUX 0x70c4u /* in the Touch controllers' IMU records (sb_imu::aux): tells them from the shim's */
static const uint64_t touch_id[2] = {0x1111000000000aaaull, 0x2222000000000bbbull};

static struct {
	pthread_mutex_t m;
	pthread_cond_t cv;
	uint32_t gen;
	int paired[2], connected[2], asleep[2];
	int sleeps[2];      /* syncboss_input_sleep calls on each Touch controller */
	int cal_reads[2];   /* syncboss_input_get_calibration_data calls on each */
	uint16_t exp_us;    /* the CONTROLLER frames' exposure last set, camera 0 */
	int64_t next_head, next_touch[2], next_input[2];
} sb = {.m = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER};

static void sb_change(void) /* with sb.m held */
{
	sb.gen++;
	pthread_cond_broadcast(&sb.cv);
}

static int fk_enumerate(void *hal, struct sb_device *out, int *count, uint32_t *gen)
{
	(void)hal;
	pthread_mutex_lock(&sb.m);
	int n = 0;
	for (int pass = 0; pass < 2; pass++) /* the connected ones first, then the paired ones not connected */
		for (int h = 0; h < 2; h++) {
			if (!sb.paired[h] || sb.connected[h] != !pass)
				continue;
			if (n >= *count) {
				pthread_mutex_unlock(&sb.m);
				return -12;
			}
			struct sb_device *d = &out[n++];
			memset(d, 0, sizeof(*d));
			d->id = touch_id[h];
			d->type = 2;
			d->subtype = (uint32_t)h + 1;
			d->connected = (uint8_t)sb.connected[h];
			d->asleep = (uint8_t)sb.asleep[h];
			d->fw_up_to_date = 1;
			snprintf(d->serial, sizeof(d->serial), "TOUCH-%c", h ? 'R' : 'L');
		}
	*count = n;
	if (gen)
		*gen = sb.gen;
	pthread_mutex_unlock(&sb.m);
	return 0;
}

/* as libsyncboss' (docs/wmr-controllers.md, "A controller turned back on"): 0 after a change and when the time is up,
 * -ETIMEDOUT only for no time at all */
static int fk_wait_change(void *hal, uint32_t *gen, uint32_t timeout_ms, struct sb_device *out, int *count)
{
	if (!timeout_ms)
		return -ETIMEDOUT;
	struct timespec dl;
	clock_gettime(CLOCK_REALTIME, &dl);
	dl.tv_sec += timeout_ms / 1000;
	dl.tv_nsec += (long)(timeout_ms % 1000) * 1000000l;
	if (dl.tv_nsec >= 1000000000l) {
		dl.tv_sec++;
		dl.tv_nsec -= 1000000000l;
	}
	pthread_mutex_lock(&sb.m);
	while (sb.gen == *gen && pthread_cond_timedwait(&sb.cv, &sb.m, &dl) == 0) {
	}
	pthread_mutex_unlock(&sb.m);
	return fk_enumerate(hal, out, count, gen);
}

static int touch_hand(uint64_t id) { return id == touch_id[0] ? 0 : id == touch_id[1] ? 1 : -1; }

static int fk_sleep(void *hal, uint64_t id)
{
	(void)hal;
	const int h = touch_hand(id);
	if (h < 0)
		return -19;
	pthread_mutex_lock(&sb.m);
	sb.sleeps[h]++;
	if (sb.connected[h] && !sb.asleep[h]) {
		sb.asleep[h] = 1;
		sb_change();
	}
	pthread_mutex_unlock(&sb.m);
	return 0;
}

static int fk_wake(void *hal, uint64_t id)
{
	(void)hal;
	const int h = touch_hand(id);
	if (h < 0)
		return -19;
	pthread_mutex_lock(&sb.m);
	if (sb.connected[h] && sb.asleep[h]) {
		sb.asleep[h] = 0;
		sb_change();
	}
	pthread_mutex_unlock(&sb.m);
	return 0;
}

static int fk_calibration(void *hal, uint64_t id, uint16_t *version, char *buf, size_t *len)
{
	(void)hal;
	const int h = touch_hand(id);
	if (h < 0)
		return -19; /* the shim answered for the ones it has */
	pthread_mutex_lock(&sb.m);
	sb.cal_reads[h]++;
	pthread_mutex_unlock(&sb.m);
	const int n = snprintf(buf, *len, "{\"TrackedObject\":{\"touch\":%d}}", h);
	*len = (size_t)n;
	if (version)
		*version = 3;
	return 0;
}

static int fk_ok(void) { return 0; }

static int fk_exposure(void *hal, const struct sb_exposure *e)
{
	(void)hal;
	pthread_mutex_lock(&sb.m);
	sb.exp_us = e->cam[0].us;
	pthread_mutex_unlock(&sb.m);
	return 0;
}

/* The next time of a record due every period: on schedule, records missed during a long sleep given back to back, as
 * libsyncboss queues them. Until 2026-12-20 the next one was due a period after the call: macOS sleeps 200 us for a ms or
 * more (timer coalescing), the stream gave ~200 records a second instead of 500, and the scenarios failed on GitHub's
 * macOS runner only (reproduced on Linux with PR_SET_TIMERSLACK at 2 ms). Over 100 ms late, the schedule starts again. */
static int64_t next_due(int64_t due, int64_t t, int64_t period)
{
	return t - due > 100000000 ? t + period : due + period;
}

/* the stream: the headset's IMU every ms, each awake Touch controller's IMU every 2 ms and its inputs every 20 */
static int fk_stream(void *hal, int timeout_ms, struct sb_record *rec)
{
	(void)hal;
	(void)timeout_ms;
	static uint64_t seq;
	for (;;) {
		const int64_t t = now_ns();
		pthread_mutex_lock(&sb.m);
		for (int h = 0; h < 2; h++)
			if (sb.connected[h] && !sb.asleep[h] && (t >= sb.next_touch[h] || t >= sb.next_input[h])) {
				const int imu = t >= sb.next_touch[h];
				if (imu)
					sb.next_touch[h] = next_due(sb.next_touch[h], t, 2000000);
				else
					sb.next_input[h] = next_due(sb.next_input[h], t, 20000000);
				pthread_mutex_unlock(&sb.m);
				memset(rec, 0, sizeof(*rec));
				rec->seq = ++seq;
				if (imu) {
					struct sb_imu d = {.id = touch_id[h], .ts_us = (uint64_t)(t / 1000), .aux = TOUCH_AUX};
					rec->type = SB_REC_CTRL_IMU;
					memcpy(rec->data, &d, sizeof(d));
				} else {
					struct sb_input d = {.id = touch_id[h], .ts_us = (uint64_t)(t / 1000)};
					rec->type = SB_REC_CTRL_INPUT;
					memcpy(rec->data, &d, sizeof(d));
				}
				return 0;
			}
		if (t >= sb.next_head) {
			sb.next_head = next_due(sb.next_head, t, 1000000);
			pthread_mutex_unlock(&sb.m);
			memset(rec, 0, sizeof(*rec));
			rec->seq = ++seq;
			rec->type = SB_REC_HEADSET_IMU;
			const uint64_t ts = (uint64_t)(t / 1000) - 5000; /* SyncBoss' clock, 5 ms behind */
			memcpy(rec->data + 8, &ts, sizeof(ts));
			return 0;
		}
		pthread_mutex_unlock(&sb.m);
		struct timespec w = {0, 200000};
		nanosleep(&w, NULL);
	}
}

void *sim_dlsym(void *restrict handle, const char *restrict name)
{
	(void)handle;
	static const struct {
		const char *name;
		void *fn;
	} t[] = {
		{"syncboss_input_enumerate", (void *)fk_enumerate},
		{"syncboss_input_wait_for_device_change_and_enumerate", (void *)fk_wait_change},
		{"syncboss_input_get_calibration_data", (void *)fk_calibration},
		{"syncboss_input_get_led_config", (void *)fk_ok},
		{"syncboss_input_set_haptic", (void *)fk_ok},
		{"syncboss_input_send_haptic_syncbuffer", (void *)fk_ok},
		{"syncboss_input_append_haptic_syncbuffer", (void *)fk_ok},
		{"syncboss_input_sleep", (void *)fk_sleep},
		{"syncboss_input_wake", (void *)fk_wake},
		{"syncboss_camera_set_controller_exposure_gain_tag", (void *)fk_exposure},
		{"syncboss_wait_on_stream_data_exclusive", (void *)fk_stream},
	};
	for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (!strcmp(t[i].name, name))
			return t[i].fn;
	return NULL;
}

/* what a person does with a Touch controller */
static void touch_on(int h)
{
	pthread_mutex_lock(&sb.m);
	sb.paired[h] = sb.connected[h] = 1;
	sb.asleep[h] = 0;
	sb_change();
	pthread_mutex_unlock(&sb.m);
}
static void touch_off(int h)
{
	pthread_mutex_lock(&sb.m);
	sb.connected[h] = sb.asleep[h] = 0;
	sb_change();
	pthread_mutex_unlock(&sb.m);
}
static void touch_button(int h) /* a button wakes a sleeping controller */
{
	pthread_mutex_lock(&sb.m);
	if (sb.connected[h] && sb.asleep[h]) {
		sb.asleep[h] = 0;
		sb_change();
	}
	pthread_mutex_unlock(&sb.m);
}

/* ---- the simulated q1wmrd ----------------------------------------------------------------------------------------- */

static struct q1wmr_shm *wmr;
static struct {
	int on[2], dead;
} wd;

static void *wmrd_thread(void *arg)
{
	(void)arg;
	for (;;) {
		for (int h = 0; h < 2; h++) {
			struct q1wmr_controller *c = &wmr->hand[h];
			const int on = __atomic_load_n(&wd.on[h], __ATOMIC_ACQUIRE);
			if (__atomic_load_n(&wd.dead, __ATOMIC_ACQUIRE))
				continue; /* q1wmrd died: the slots stay as they were */
			__atomic_store_n(&c->connected, (uint32_t)on, __ATOMIC_RELEASE);
			if (!on || __atomic_load_n(&c->asleep, __ATOMIC_ACQUIRE))
				continue; /* at rest a report every 50 ms: the shim sends no IMU then anyway */
			const int64_t t = now_ns() - 12000000; /* taken 12 ms ago (Bluetooth) */
			struct q1wmr_imu_sample s = {.time_ns = t, .q = {1, 0, 0, 0}};
			c->imu[c->imu_count % Q1WMR_IMU_RING] = s;
			__atomic_store_n(&c->imu_count, c->imu_count + 1, __ATOMIC_RELEASE);
			__atomic_store_n(&c->time_ns, t, __ATOMIC_RELEASE);
		}
		struct timespec w = {0, 8700000}; /* ~115 samples a second */
		nanosleep(&w, NULL);
	}
	return NULL;
}

static void wmrd_start(void)
{
	const int fd = open(sim_shm_path, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || ftruncate(fd, sizeof(struct q1wmr_shm)))
		exit(2);
	wmr = mmap(NULL, sizeof(*wmr), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (wmr == MAP_FAILED)
		exit(2);
	for (int h = 0; h < 2; h++) {
		struct q1wmr_controller *c = &wmr->hand[h];
		c->kind = Q1WMR_KIND_REFERENCE;
		c->led_count = 20;
		float x = 1, y = 0; /* a ring of 20 LEDs, 18 degrees apart (the shim only passes them on) */
		for (int i = 0; i < 20; i++) {
			c->led_pos[i][0] = 0.05f * x;
			c->led_pos[i][1] = 0.05f * y;
			c->led_pos[i][2] = -0.11f;
			c->led_normal[i][0] = x;
			c->led_normal[i][1] = y;
			const float nx = 0.95106f * x - 0.30902f * y;
			y = 0.30902f * x + 0.95106f * y;
			x = nx;
		}
	}
	wmr->version = Q1WMR_SHM_VERSION;
	wmr->pid = (uint32_t)getpid();
	__atomic_store_n(&wmr->magic, Q1WMR_SHM_MAGIC, __ATOMIC_RELEASE);
	pthread_t t;
	pthread_create(&t, NULL, wmrd_thread, NULL);
}

static void wmr_set(int h, int on) { __atomic_store_n(&wd.on[h], on, __ATOMIC_RELEASE); }
static void wmr_rest(int h, int rest) { __atomic_store_n(&wmr->hand[h].asleep, (uint32_t)rest, __ATOMIC_RELEASE); }
static void wmr_hide(int h, int hide) { __atomic_store_n(&wmr->hand[h].hidden, (uint32_t)hide, __ATOMIC_RELEASE); }

/* ---- the simulated sensors HAL: what Meta's tracking knows of each hand --------------------------------------------- */

enum { CAL_NONE, CAL_TOUCH, CAL_WMR };
static const int hal_timeout_ms = 1000;
static struct {
	pthread_mutex_t m;
	uint64_t id[2]; /* the hand's place, given to the first controller listed on it */
	int have[2], connected[2], asleep[2], cal[2];
	uint32_t wmr_imu[2], touch_imu[2]; /* IMU records for the place's id: from the shim (WMR), from the Touch one */
	uint32_t enumerations;
} hal = {.m = PTHREAD_MUTEX_INITIALIZER};

static int cal_kind(const char *b, size_t n)
{
	return memmem(b, n, Q1WMR_HAL_MARK, strlen(Q1WMR_HAL_MARK)) ? CAL_WMR : memmem(b, n, "touch", 5) ? CAL_TOUCH : CAL_NONE;
}

/* A paired controller listed without a cache file: its calibration fetched and cached at once, connected or not (the
 * real HAL, 2026-12-20: 13 ms after the shim's cal_check removed the file, during the 0.5 s the shim shows the hand
 * disconnected; and the Touch controller's own again when the WMR one was gone). Returns what the file holds. */
static int hal_cal(uint64_t id)
{
	char path[160], buf[8192];
	snprintf(path, sizeof(path), sim_cal_fmt, (unsigned long long)id);
	int fd = open(path, O_RDONLY);
	if (fd >= 0) {
		const ssize_t n = read(fd, buf, sizeof(buf));
		close(fd);
		if (n > 0)
			return cal_kind(buf, (size_t)n);
	}
	size_t len = sizeof(buf);
	uint16_t v;
	if (syncboss_input_get_calibration_data(NULL, id, &v, buf, &len))
		return CAL_NONE; /* "Could not load factory calibration" */
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd >= 0) {
		if (write(fd, buf, len) < 0) {
		}
		close(fd);
	}
	return cal_kind(buf, len);
}

static void hal_list(const struct sb_device *d, int n)
{
	if (sim_log())
		for (int i = 0; i < n; i++)
			fprintf(stderr, "  HAL list %d/%d: id %016llx sub %u conn %u asleep %u\n", i, n, (unsigned long long)d[i].id,
			        d[i].subtype, d[i].connected, d[i].asleep);
	int listed[2] = {0, 0};
	for (int i = 0; i < n; i++) {
		const int h = (int)d[i].subtype - 1;
		if (d[i].type != 2 || h < 0 || h > 1)
			continue;
		pthread_mutex_lock(&hal.m);
		if (!hal.have[h]) {
			hal.have[h] = 1;
			hal.id[h] = d[i].id;
		}
		const int mine = hal.id[h] == d[i].id; /* else "state change for unknown controller" */
		const int was = hal.connected[h];
		pthread_mutex_unlock(&hal.m);
		if (!mine)
			continue;
		listed[h] = 1;
		const int cached = hal_cal(d[i].id);
		/* trackingservice takes the calibration at the connection */
		const int cal = d[i].connected && !was ? cached : -1;
		pthread_mutex_lock(&hal.m);
		hal.connected[h] = d[i].connected;
		hal.asleep[h] = d[i].asleep;
		if (cal >= 0)
			hal.cal[h] = cal;
		if (!d[i].connected)
			hal.cal[h] = CAL_NONE;
		pthread_mutex_unlock(&hal.m);
	}
	pthread_mutex_lock(&hal.m);
	for (int h = 0; h < 2; h++)
		if (hal.have[h] && !listed[h]) /* no longer listed: gone */
			hal.connected[h] = hal.asleep[h] = 0, hal.cal[h] = CAL_NONE;
	hal.enumerations++;
	pthread_mutex_unlock(&hal.m);
}

/* the HAL's device thread kept away (busy elsewhere, not scheduled): no enumeration at all while hal_freeze is set;
 * hal_parked once it is waiting */
static int hal_freeze, hal_parked;

static void *hal_device_thread(void *arg)
{
	(void)arg;
	struct sb_device d[6];
	int n = 6;
	uint32_t gen = 0;
	if (!syncboss_input_enumerate(NULL, d, &n, &gen))
		hal_list(d, n);
	for (;;) {
		while (__atomic_load_n(&hal_freeze, __ATOMIC_ACQUIRE)) {
			__atomic_store_n(&hal_parked, 1, __ATOMIC_RELEASE);
			sleep_ms(5);
		}
		__atomic_store_n(&hal_parked, 0, __ATOMIC_RELEASE);
		n = 6;
		if (!syncboss_input_wait_for_device_change_and_enumerate(NULL, &gen, (uint32_t)hal_timeout_ms, d, &n))
			hal_list(d, n);
	}
	return NULL;
}

static void *hal_stream_thread(void *arg)
{
	(void)arg;
	struct sb_record r;
	for (;;) {
		if (syncboss_wait_on_stream_data_exclusive(NULL, 100, &r) || r.type != SB_REC_CTRL_IMU)
			continue;
		struct sb_imu d;
		memcpy(&d, r.data, sizeof(d));
		pthread_mutex_lock(&hal.m);
		for (int h = 0; h < 2; h++)
			if (hal.have[h] && d.id == hal.id[h]) {
				if (d.aux == TOUCH_AUX)
					hal.touch_imu[h]++;
				else
					hal.wmr_imu[h]++;
			}
		pthread_mutex_unlock(&hal.m);
	}
	return NULL;
}

static void hal_start(void)
{
	struct sb_exposure e;
	memset(&e, 0, sizeof(e));
	for (int i = 0; i < 4; i++) {
		e.cam[i].us = 38;
		e.cam[i].gain16 = 56;
	}
	syncboss_camera_set_controller_exposure_gain_tag(NULL, &e); /* the camera thread, at the start */
	pthread_t a, b;
	pthread_create(&a, NULL, hal_device_thread, NULL);
	pthread_create(&b, NULL, hal_stream_thread, NULL);
}

/* ---- what Meta's tracking sees of a hand, and the checks ------------------------------------------------------------ */

struct view {
	int connected, asleep, cal, wmr_rate, touch_rate; /* rates: records a second, over the last 250 ms */
	int touch_asleep, touch_sleeps, wide;
};

static struct view look(int h)
{
	pthread_mutex_lock(&hal.m);
	const uint32_t w0 = hal.wmr_imu[h], t0 = hal.touch_imu[h];
	pthread_mutex_unlock(&hal.m);
	sleep_ms(250);
	struct view v;
	pthread_mutex_lock(&hal.m);
	v.connected = hal.connected[h];
	v.asleep = hal.asleep[h];
	v.cal = hal.cal[h];
	v.wmr_rate = (int)(hal.wmr_imu[h] - w0) * 4;
	v.touch_rate = (int)(hal.touch_imu[h] - t0) * 4;
	pthread_mutex_unlock(&hal.m);
	pthread_mutex_lock(&sb.m);
	v.touch_asleep = sb.asleep[h];
	v.touch_sleeps = sb.sleeps[h];
	v.wide = sb.exp_us >= Q1WMR_HAL_EXPOSURE_US;
	pthread_mutex_unlock(&sb.m);
	return v;
}

static const char *scenario = "";
static int failures;

static void show(const char *what, int h, const struct view *v)
{
	static const char *cal[] = {"none", "Touch", "WMR"};
	printf("  %s %s hand: connected %d asleep %d, calibration %s, IMU %d/s from the WMR, %d/s from the Touch; the Touch "
	       "controller asleep %d (put to sleep %d times); exposure %s\n",
	       what, h ? "right" : "left", v->connected, v->asleep, cal[v->cal], v->wmr_rate, v->touch_rate, v->touch_asleep,
	       v->touch_sleeps, v->wide ? "WMR" : "Touch");
}

/* the WMR controller has the hand: listed awake, its calibration, its IMU at ~500 a second and none of the Touch's */
static int is_wmr(const struct view *v)
{
	return v->connected && !v->asleep && v->cal == CAL_WMR && v->wmr_rate >= 300 && v->touch_rate == 0 && v->wide;
}
/* the WMR controller has the hand and rests: listed asleep, no IMU */
static int is_wmr_resting(const struct view *v)
{
	return v->connected && v->asleep && v->cal == CAL_WMR && v->wmr_rate == 0 && v->touch_rate == 0;
}
/* the Touch controller has the hand and works */
static int is_touch(const struct view *v)
{
	return v->connected && !v->asleep && v->cal == CAL_TOUCH && v->touch_rate >= 300 && v->wmr_rate == 0;
}
/* nobody has the hand */
static int is_none(const struct view *v) { return !v->connected && v->wmr_rate == 0 && v->touch_rate == 0; }

/* within ms, the hand must be in that state */
static void expect(int h, int ms, int (*ok)(const struct view *), const char *what)
{
	const int64_t until = now_ns() + (int64_t)ms * 1000000;
	struct view v;
	for (;;) {
		v = look(h);
		if (ok(&v))
			return;
		if (now_ns() > until)
			break;
	}
	failures++;
	printf("FAIL [%s] %s hand not %s within %d ms\n", scenario, h ? "right" : "left",
	       what, ms);
	show("now", h, &v);
}

/* for ms, the hand must stay in that state */
static void stays(int h, int ms, int (*ok)(const struct view *), const char *what)
{
	const int64_t until = now_ns() + (int64_t)ms * 1000000;
	while (now_ns() < until) {
		struct view v = look(h);
		if (!ok(&v)) {
			failures++;
			printf("FAIL [%s] %s hand did not stay %s\n", scenario,
			       h ? "right" : "left", what);
			show("then", h, &v);
			return;
		}
	}
}

/* ---- the scenarios -------------------------------------------------------------------------------------------------- */

#define WMR_MS 1500   /* a WMR controller q1wmrd has: in Meta's tracking within this */
#define TOUCH_MS 2000 /* the Touch controller back (with the 0.5 s reconnection the shim shows) */

static void sc_touch_only(void)
{
	touch_on(0);
	touch_on(1);
	hal_start();
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
	expect(1, TOUCH_MS, is_touch, "the Touch controller");
	stays(0, 1500, is_touch, "the Touch controller");
}

/* the user's evening of 2026-12-19: WMR on, then off; the Touch controller must work again at its first button */
static void sc_wmr_then_touch(void)
{
	touch_on(0);
	touch_on(1);
	hal_start();
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
	wmr_set(0, 1);
	expect(0, WMR_MS, is_wmr, "the WMR controller");
	expect(1, 500, is_touch, "the Touch controller (the other hand untouched)");
	wmr_set(0, 0);
	sleep_ms(1200);
	touch_button(0); /* the Touch controller was put to sleep meanwhile: the user presses a button */
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
	stays(0, 3000, is_touch, "the Touch controller (not put to sleep again)");
}

/* the Touch controller switched off, the WMR one on; the Touch one switched on again meanwhile waits; the WMR one
 * switched off frees it */
static void sc_touch_during_wmr(void)
{
	touch_on(0);
	touch_on(1);
	hal_start();
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
	touch_off(0);
	expect(0, 800, is_none, "empty (the Touch controller off)");
	wmr_set(0, 1);
	expect(0, WMR_MS, is_wmr, "the WMR controller");
	touch_on(0);
	stays(0, 1500, is_wmr, "the WMR controller");
	wmr_set(0, 0);
	sleep_ms(1200);
	touch_button(0);
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
	stays(0, 2000, is_touch, "the Touch controller");
}

/* no Touch controller on that hand at all: the WMR one comes and goes */
static void sc_wmr_alone(void)
{
	hal_start();
	sleep_ms(300);
	wmr_set(1, 1);
	expect(1, WMR_MS, is_wmr, "the WMR controller");
	wmr_set(1, 0);
	expect(1, WMR_MS, is_none, "empty");
	wmr_set(1, 1); /* switched on again: the minute of 2026-12-19 */
	expect(1, WMR_MS, is_wmr, "the WMR controller (switched on again)");
}

/* put down, picked up; hidden by the driver (its LEDs only), shown again */
static void sc_rest_and_hide(void)
{
	touch_on(0);
	hal_start();
	wmr_set(0, 1);
	expect(0, WMR_MS, is_wmr, "the WMR controller");
	wmr_rest(0, 1);
	expect(0, 800, is_wmr_resting, "the WMR controller at rest");
	wmr_rest(0, 0);
	expect(0, 800, is_wmr, "the WMR controller (picked up)");
	/* hidden by the driver: its LEDs only; awake, with its IMU, all along (2026-12-20) */
	wmr_hide(0, 1);
	stays(0, 1000, is_wmr, "the WMR controller hidden (awake, its IMU on)");
	wmr_hide(0, 0);
	expect(0, 800, is_wmr, "the WMR controller (shown again)");
}

/* q1wmrd dies with a controller connected: its slot stays as it was, with no new sample */
static void sc_wmrd_dies(void)
{
	touch_on(0);
	hal_start();
	wmr_set(0, 1);
	expect(0, WMR_MS, is_wmr, "the WMR controller");
	__atomic_store_n(&wd.dead, 1, __ATOMIC_RELEASE);
	sleep_ms(2200);
	touch_button(0);
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
}

/* both hands, both kinds */
static void sc_both(void)
{
	touch_on(0);
	touch_on(1);
	hal_start();
	wmr_set(0, 1);
	wmr_set(1, 1);
	expect(0, WMR_MS, is_wmr, "the WMR controller");
	expect(1, WMR_MS, is_wmr, "the WMR controller");
	wmr_rest(1, 1);
	expect(1, 800, is_wmr_resting, "the WMR controller at rest");
	expect(0, 300, is_wmr, "the WMR controller (the other one resting)");
	wmr_set(0, 0);
	wmr_set(1, 0);
	sleep_ms(1200);
	touch_button(0);
	touch_button(1);
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
	expect(1, TOUCH_MS, is_touch, "the Touch controller");
	struct view v = look(0);
	if (v.wide) {
		failures++;
		printf("FAIL [%s] the WMR exposure stayed with no WMR controller\n", scenario);
	}
}

/* The HAL busy elsewhere while a WMR controller takes the hand of a Touch one: it must still see the hand disconnected
 * once, or trackingservice keeps the Touch controller's calibration (it reads it at a connection). Failed until
 * 2026-12-20, when the shim's 0.5 s gap ended by the clock alone. */
static void sc_hal_busy(void)
{
	touch_on(0);
	hal_start();
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
	__atomic_store_n(&hal_freeze, 1, __ATOMIC_RELEASE);
	for (int i = 0; i < 400 && !__atomic_load_n(&hal_parked, __ATOMIC_ACQUIRE); i++)
		sleep_ms(5);
	wmr_set(0, 1);
	sleep_ms(1500); /* past the gap: the shim's stream thread looks at q1wmrd meanwhile */
	__atomic_store_n(&hal_freeze, 0, __ATOMIC_RELEASE);
	expect(0, WMR_MS, is_wmr, "the WMR controller, with its calibration");
}

/* a WMR calibration left in the cache from another boot: a Touch controller must not get it */
static void sc_stale_cache(void)
{
	char path[160];
	snprintf(path, sizeof(path), sim_cal_fmt, (unsigned long long)touch_id[0]);
	const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	const char old[] = "{\"TrackedObject\":{},\"build_bash\":\"" Q1WMR_HAL_MARK "\"}";
	if (fd >= 0) {
		if (write(fd, old, sizeof(old) - 1) < 0) {
		}
		close(fd);
	}
	touch_on(0);
	hal_start();
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
}

/* an older shim's WMR calibration left in the cache (another Q1WMR_HAL_MARK version): the Touch controller of one hand
 * must not get it, and the WMR controller of the other must get the calibration this shim gives (2026-12-20: the LEDs
 * Meta's tracker is given changed) */
static void sc_older_cache(void)
{
	const char old[] = "{\"TrackedObject\":{},\"build_bash\":\"" Q1WMR_HAL_MARK_ANY "\"}";
	for (int h = 0; h < 2; h++) {
		char path[160];
		snprintf(path, sizeof(path), sim_cal_fmt, (unsigned long long)touch_id[h]);
		const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			if (write(fd, old, sizeof(old) - 1) < 0) {
			}
			close(fd);
		}
	}
	touch_on(0);
	touch_on(1);
	hal_start();
	expect(0, TOUCH_MS, is_touch, "the Touch controller");
	wmr_set(1, 1);
	expect(1, WMR_MS, is_wmr, "the WMR controller, with this shim's calibration");
}

static const struct {
	const char *name;
	void (*run)(void);
} scenarios[] = {
	{"Touch controllers only", sc_touch_only},
	{"WMR on then off, the Touch controller after", sc_wmr_then_touch},
	{"a Touch controller switched on while the WMR one has its hand", sc_touch_during_wmr},
	{"a WMR controller without a Touch one, off and on", sc_wmr_alone},
	{"at rest and hidden", sc_rest_and_hide},
	{"q1wmrd dies", sc_wmrd_dies},
	{"both hands", sc_both},
	{"a WMR calibration left in the cache", sc_stale_cache},
	{"an older shim's WMR calibration left in the cache", sc_older_cache},
	{"the HAL busy while a WMR controller takes the hand", sc_hal_busy},
};

static int run_one(int i)
{
	fflush(stdout);
	const pid_t p = fork();
	if (p == 0) {
		alarm(60);
		snprintf(sim_dir, sizeof(sim_dir), "/tmp/q1wmrsim.XXXXXX");
		if (!mkdtemp(sim_dir))
			_exit(2);
		snprintf(sim_shm_path, sizeof(sim_shm_path), "%s/shm", sim_dir);
		char cal[100];
		snprintf(cal, sizeof(cal), "%s/cal", sim_dir);
		mkdir(cal, 0755);
		snprintf(sim_cal_fmt, sizeof(sim_cal_fmt), "%s/%%016llx", cal);
		if (!sim_log() && !freopen("/dev/null", "w", stderr)) /* the shim's log */
			_exit(2);
		scenario = scenarios[i].name;
		wmrd_start();
		scenarios[i].run();
		char cmd[96];
		snprintf(cmd, sizeof(cmd), "rm -rf %s", sim_dir);
		if (system(cmd)) {
		}
		fflush(stdout);
		_exit(failures ? 1 : 0);
	}
	int status = 0;
	waitpid(p, &status, 0);
	const int ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
	printf("%s: %s\n", ok ? "ok" : "FAILED", scenarios[i].name);
	return ok;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	int bad = 0;
	for (size_t i = 0; i < sizeof(scenarios) / sizeof(scenarios[0]); i++) {
		if (argc > 1 && !strstr(scenarios[i].name, argv[1]))
			continue;
		bad += !run_one((int)i);
	}
	if (!bad)
		printf("q1wmrhal sandbox: all scenarios passed\n");
	return bad != 0;
}
