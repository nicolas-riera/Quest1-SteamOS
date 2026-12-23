/* A WMR controller as a made-up Touch controller for Meta's tracking (src/q1wmr/q1vtouch_model.h): libq1wmrhal and libq1jedi
 * preloaded as on the headset, over a made-up libsyncboss (this file with -DFAKE_LIB), under a sensors HAL that does what the real one
 * does (read in its code, 2026-12-23: the wait with 1000 ms and 6 entries, called again at once; a calibration asked for at each
 * list as long as its cache file is not there; an abort on a connected controller without its expected version). What
 * trackingservice then takes for each hand follows ovrstub's rules (ovr_announce.h). q1wmrd and driver_quest1 are their shared
 * files, written here. One scenario a process; tests/test_vtouch_hal.py builds and runs them. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "q1wmrhal.h"

int syncboss_input_enumerate(void *h, struct sb_device *out, int *count, uint32_t *gen);
int syncboss_input_wait_for_device_change_and_enumerate(void *h, uint32_t *gen, uint32_t ms, struct sb_device *out, int *count);
int syncboss_wait_on_stream_data_exclusive(void *h, int ms, struct sb_record *rec);
int syncboss_input_get_calibration_data(void *h, uint64_t id, uint16_t *version, char *buf, size_t *len);
int syncboss_input_unpair(void *h, uint64_t id);
int syncboss_input_sleep(void *h, uint64_t id);

struct fake_ctl {
	uint64_t id;
	uint32_t type, side;
	int on, asleep, button, slept;
	int64_t imu_at, input_at;
};
struct fake {
	pthread_mutex_t m;
	struct fake_ctl c[4];
	uint32_t gen;
	int unpaired, strangers; /* unpair calls; calls about an id that is no controller's */
};

static int64_t mono(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000ll + t.tv_nsec;
}

#ifdef FAKE_LIB

struct fake fake = {.m = PTHREAD_MUTEX_INITIALIZER, .gen = 48};

int syncboss_input_enumerate(void *h, struct sb_device *out, int *count, uint32_t *gen)
{
	int n = 0;
	pthread_mutex_lock(&fake.m);
	for (int pass = 0; pass < 2; pass++) /* the connected ones first */
		for (int i = 0; i < 4; i++) {
			const struct fake_ctl *c = &fake.c[i];
			if (!c->id || c->on != !pass || n == *count)
				continue;
			struct sb_device *d = &out[n++];
			memset(d, 0, sizeof(*d));
			d->id = c->id, d->type = c->type, d->subtype = c->side;
			if (!c->on)
				continue;
			d->connected = d->fw_up_to_date = 1, d->asleep = (uint8_t)c->asleep;
			strcpy(d->desc, "0x08"), strcpy(d->serial, "T"), strcpy(d->fw_version, "1"), strcpy(d->fw_expected, "1");
		}
	*count = n;
	if (gen)
		*gen = fake.gen;
	pthread_mutex_unlock(&fake.m);
	return 0;
}

int syncboss_input_wait_for_device_change_and_enumerate(void *h, uint32_t *gen, uint32_t ms, struct sb_device *out, int *count)
{
	const int64_t end = mono() + ms * 1000000ll;
	while (__atomic_load_n(&fake.gen, __ATOMIC_ACQUIRE) == *gen) {
		if (mono() >= end)
			return -ETIMEDOUT;
		usleep(2000);
	}
	return syncboss_input_enumerate(h, out, count, gen);
}

int syncboss_wait_on_stream_data_exclusive(void *h, int ms, struct sb_record *rec)
{
	static int64_t head_at;
	static uint64_t seq;
	for (const int64_t end = mono() + ms * 1000000ll;;) {
		const int64_t t = mono();
		if (t >= end)
			return -ETIMEDOUT;
		memset(rec, 0, sizeof(*rec));
		rec->seq = ++seq;
		if (t - head_at >= 1000000) {
			const uint64_t us = (uint64_t)t / 1000 - 5000; /* SyncBoss' clock, 5 ms behind */
			head_at = t, rec->type = SB_REC_HEADSET_IMU;
			memcpy(rec->data + 8, &us, sizeof(us));
			return 0;
		}
		pthread_mutex_lock(&fake.m);
		for (int i = 0; i < 4; i++) {
			struct fake_ctl *c = &fake.c[i];
			if (!c->id || !c->on || c->asleep)
				continue;
			if (t - c->imu_at >= 2000000) {
				struct sb_imu d = {.id = c->id, .ts_us = (uint64_t)t / 1000 - 5000, .accel = {99, 99, 99}};
				c->imu_at = t, rec->type = SB_REC_CTRL_IMU;
				memcpy(rec->data, &d, sizeof(d));
			} else if (t - c->input_at >= 20000000) {
				struct sb_input d = {.id = c->id, .ts_us = (uint64_t)t / 1000 - 5000, .grip_raw = 1, .trigger_raw = 1};
				d.btn[0] = (uint8_t)c->button;
				c->input_at = t, rec->type = SB_REC_CTRL_INPUT;
				memcpy(rec->data, &d, sizeof(d));
			} else {
				continue;
			}
			pthread_mutex_unlock(&fake.m);
			return 0;
		}
		pthread_mutex_unlock(&fake.m);
		usleep(200);
	}
}

static struct fake_ctl *known(uint64_t id)
{
	for (int i = 0; id && i < 4; i++)
		if (fake.c[i].id == id)
			return &fake.c[i];
	fake.strangers++;
	return 0;
}

int syncboss_input_get_calibration_data(void *h, uint64_t id, uint16_t *version, char *buf, size_t *len)
{
	if (!known(id))
		return -ENODEV;
	*len = (size_t)snprintf(buf, *len, "touch %llx", (unsigned long long)id);
	return 0;
}
int syncboss_input_unpair(void *h, uint64_t id) { return fake.unpaired++, known(id) ? 0 : -EINVAL; }
int syncboss_input_sleep(void *h, uint64_t id)
{
	pthread_mutex_lock(&fake.m);
	struct fake_ctl *c = known(id);
	if (c)
		c->slept++, c->asleep = 1, fake.gen++;
	pthread_mutex_unlock(&fake.m);
	return c ? 0 : -EINVAL;
}

#else

#include "../ovrstub/ovr_announce.h"
#include "../q1wmr/q1vtouch_hal_shm.h"
#include "../q1wmr/q1vtouch_shm.h"

extern struct fake fake;
static const char *dir;
static int fails;
#define CHECK(c, ...) \
	do { \
		if (!(c)) { \
			fails++; \
			printf("FAILED line %d: %s: ", __LINE__, #c); \
			printf(__VA_ARGS__); \
			printf("\n"); \
		} \
	} while (0)

static const char *path(const char *fmt, ...)
{
	static char b[4][256];
	static int k;
	char *p = b[__atomic_fetch_add(&k, 1, __ATOMIC_RELAXED) & 3];
	const int n = snprintf(p, 256, "%s/", dir);
	va_list a;
	va_start(a, fmt);
	vsnprintf(p + n, 256 - (size_t)n, fmt, a);
	va_end(a);
	return p;
}

static void *share(const char *name, size_t size)
{
	const int fd = open(path("%s", name), O_RDWR | O_CREAT, 0644);
	if (fd < 0 || ftruncate(fd, (off_t)size))
		exit(2);
	void *p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	return p == MAP_FAILED ? exit(2), (void *)0 : p;
}

/* ---- q1wmrd and the driver: a controller on, at rest, standing in ---- */
static struct q1wmr_shm *wmr;
static struct q1vtouch_shm *drv;
static int wmr_on[2], rest[2], stand_in[2], driver_dead;

static void *writers(void *a)
{
	for (;;) {
		const int64_t t = mono();
		for (int h = 0; h < 2; h++) {
			struct q1wmr_controller *c = &wmr->hand[h];
			c->connected = (uint32_t)wmr_on[h], c->asleep = (uint32_t)rest[h];
			if (!wmr_on[h])
				continue;
			__atomic_store_n(&c->seq, c->seq + 1, __ATOMIC_SEQ_CST);
			/* level and still, 12 ms ago (Bluetooth) */
			c->imu[c->imu_count % Q1WMR_IMU_RING] = (struct q1wmr_imu_sample){.time_ns = t - 12000000, .q = {1, 0, 0, 0}, .gyro = {0, 0.5f, 0}};
			__atomic_store_n(&c->imu_count, c->imu_count + 1, __ATOMIC_RELEASE);
			c->time_ns = t - 12000000;
			__atomic_store_n(&c->seq, c->seq + 1, __ATOMIC_SEQ_CST);
		}
		if (!driver_dead) {
			__atomic_store_n(&drv->seq, drv->seq + 1, __ATOMIC_SEQ_CST);
			drv->on[0] = (uint32_t)stand_in[0], drv->on[1] = (uint32_t)stand_in[1], drv->update_ns = t;
			__atomic_store_n(&drv->seq, drv->seq + 1, __ATOMIC_SEQ_CST);
		}
		usleep(8000);
	}
	return a;
}

static void use(int h, int on) { wmr_on[h] = stand_in[h] = on; }

/* ---- the sensors HAL, fakelogd's list, ovrstub and trackingservice ---- */
static struct {
	pthread_mutex_t m;
	struct sb_device d[6];
	int n, lists;
	int ours_on[2], ours_off[2]; /* lists with ours connected, and not */
	int breaks[2];               /* ours connected, then not, then connected again */
	int two;                     /* lists with two of a hand connected, ever */
	uint64_t service[2];         /* the controller trackingservice has for each hand */
	uint32_t imu[2], real_imu, buttons[2];
	float accel_y;
	int freeze, frozen;
} hal = {.m = PTHREAD_MUTEX_INITIALIZER};

static int cached(uint64_t id) { return !access(path("cal/%016llx", (unsigned long long)id), F_OK); }

static void take(const struct sb_device *d, int n)
{
	struct ovr_ctl l[6];
	int conn[2] = {0, 0}, m = 0;
	for (int i = 0; i < n; i++) {
		if (d[i].connected && !d[i].fw_expected[0]) {
			printf("FAILED: Meta's sensors HAL aborts: \"Fragmented controller info; expected fw version empty\"\n");
			fflush(stdout), _exit(1);
		}
		if (d[i].connected && !d[i].serial[0]) {
			printf("FAILED: trackingservice aborts: \"Serial number is unexpectedly empty.\"\n");
			fflush(stdout), _exit(1);
		}
		if (!cached(d[i].id)) {
			char buf[8192];
			size_t len = sizeof(buf);
			uint16_t v;
			if (!syncboss_input_get_calibration_data(0, d[i].id, &v, buf, &len)) {
				const uint64_t size = len;
				FILE *f = fopen(path("cal/%016llx", (unsigned long long)d[i].id), "wb");
				fwrite(&size, 8, 1, f), fwrite(buf, len, 1, f), fclose(f);
			}
		}
		/* "Syncboss input <id> ... subtype <side>, revision <desc>": fakelogd takes a revision for connected */
		snprintf(l[m].id, sizeof(l[m].id), "%016llx", (unsigned long long)d[i].id);
		l[m].sub = (int)d[i].subtype, l[m++].conn = d[i].desc[0] != 0;
		conn[d[i].subtype - 1] += d[i].connected;
	}
	pthread_mutex_lock(&hal.m);
	memcpy(hal.d, d, (size_t)n * sizeof(*d)), hal.n = n, hal.lists++;
	hal.two += conn[0] > 1 || conn[1] > 1;
	for (int h = 0; h < 2; h++) {
		static int was[2];
		int on = 0, there = 0;
		for (int i = 0; i < n; i++)
			if (d[i].id == Q1VTOUCH_ID(h))
				there = 1, on = d[i].connected;
		if (on && !was[h])
			hal.breaks[h]++;
		was[h] = on;
		hal.ours_on[h] += on, hal.ours_off[h] += there && !on;
		char cur[17];
		snprintf(cur, sizeof(cur), "%016llx", (unsigned long long)hal.service[h]);
		const int k = ovr_pick(l, m, h + 1, cur);
		if (k >= 0 && l[k].conn && cached(strtoull(l[k].id, 0, 16)))
			hal.service[h] = strtoull(l[k].id, 0, 16);
	}
	pthread_mutex_unlock(&hal.m);
}

static void *hal_devices(void *a)
{
	struct sb_device d[6];
	uint32_t gen = 0;
	for (;;) {
		while (__atomic_load_n(&hal.freeze, __ATOMIC_ACQUIRE))
			__atomic_store_n(&hal.frozen, 1, __ATOMIC_RELEASE), usleep(5000);
		__atomic_store_n(&hal.frozen, 0, __ATOMIC_RELEASE);
		int n = 6;
		if (!syncboss_input_wait_for_device_change_and_enumerate(0, &gen, 1000, d, &n))
			take(d, n);
	}
	return a;
}

static void *hal_stream(void *a)
{
	struct sb_record r;
	for (;;) {
		if (syncboss_wait_on_stream_data_exclusive(0, 100, &r) || (r.type != SB_REC_CTRL_IMU && r.type != SB_REC_CTRL_INPUT))
			continue;
		uint64_t id;
		memcpy(&id, r.data, 8);
		const int h = id == Q1VTOUCH_ID(0) ? 0 : id == Q1VTOUCH_ID(1) ? 1 : -1;
		pthread_mutex_lock(&hal.m);
		if (r.type == SB_REC_CTRL_IMU) {
			struct sb_imu d;
			memcpy(&d, r.data, sizeof(d));
			if (h < 0)
				hal.real_imu++;
			else
				hal.imu[h]++, hal.accel_y = d.accel[1];
		} else if (h >= 0) {
			struct sb_input d;
			memcpy(&d, r.data, sizeof(d));
			hal.buttons[h] += d.btn[0];
		}
		pthread_mutex_unlock(&hal.m);
	}
	return a;
}

static void hal_start(void)
{
	pthread_t t;
	pthread_create(&t, 0, hal_devices, 0), pthread_create(&t, 0, hal_stream, 0);
}

/* the entry of id in the HAL's last list: -1 not listed, 0 not connected, 1 connected, 2 connected and asleep */
static int state(uint64_t id)
{
	int s = -1;
	pthread_mutex_lock(&hal.m);
	for (int i = 0; i < hal.n; i++)
		if (hal.d[i].id == id)
			s = hal.d[i].connected ? 1 + hal.d[i].asleep : 0;
	pthread_mutex_unlock(&hal.m);
	return s;
}
static int becomes(uint64_t id, int want, int ms)
{
	for (; ms > 0 && state(id) != want; ms -= 5)
		usleep(5000);
	return state(id) == want;
}
/* records a second for hand h (ours) and of real controllers, over 0.4 s */
static int rate(int h, int *real)
{
	pthread_mutex_lock(&hal.m);
	const uint32_t a = hal.imu[h], b = hal.real_imu;
	pthread_mutex_unlock(&hal.m);
	usleep(400000);
	pthread_mutex_lock(&hal.m);
	const int r = (int)((hal.imu[h] - a) * 10 / 4);
	*real = (int)((hal.real_imu - b) * 10 / 4);
	pthread_mutex_unlock(&hal.m);
	return r;
}

static void ctl(int i, uint64_t id, uint32_t type, uint32_t side, int on)
{
	pthread_mutex_lock(&fake.m);
	fake.c[i].id = id, fake.c[i].type = type, fake.c[i].side = side, fake.c[i].on = on, fake.c[i].asleep = 0;
	fake.gen++;
	pthread_mutex_unlock(&fake.m);
}
static void press(int i)
{
	pthread_mutex_lock(&fake.m);
	fake.c[i].button = 1;
	if (fake.c[i].asleep)
		fake.c[i].asleep = 0, fake.gen++; /* a button wakes it */
	pthread_mutex_unlock(&fake.m);
	usleep(300000);
	fake.c[i].button = 0;
}

static void *press_thread(void *i) { return press((int)(intptr_t)i), (void *)0; }

static struct q1vthal_shm said(void)
{
	static const struct q1vthal_shm *m;
	struct q1vthal_shm s = {0};
	if (!m) {
		const int fd = open(path("hal"), O_RDONLY);
		if (fd >= 0)
			m = mmap(0, sizeof(*m), PROT_READ, MAP_SHARED, fd, 0), close(fd);
	}
	CHECK(m && m != MAP_FAILED && q1vthal_read(m, &s), "nothing said to the driver");
	return s;
}

/* the hand is our controller's, and everything Meta's tracking needs of it is there */
static void expect_ours(int h)
{
	int real;
	CHECK(becomes(Q1VTOUCH_ID(h), 1, 2500), "hand %d: ours is not connected (%d)", h, state(Q1VTOUCH_ID(h)));
	const int r = rate(h, &real);
	CHECK(r > 300 && r < 700, "hand %d: %d IMU records a second", h, r);
	CHECK(hal.accel_y > 9.7f && hal.accel_y < 9.9f, "accelerometer y %.2f: gravity, as the identity calibration has it", hal.accel_y);
	CHECK(hal.service[h] == Q1VTOUCH_ID(h), "trackingservice has %llx", (unsigned long long)hal.service[h]);
	char want[8192], have[8300];
	const size_t len = q1vtouch_calibration(h, want, sizeof(want));
	FILE *f = fopen(path("cal/%016llx", (unsigned long long)Q1VTOUCH_ID(h)), "rb");
	const size_t n = f ? fread(have, 1, sizeof(have), f) : 0;
	CHECK(len && q1wmr_hal_cached(have, n, want, len), "its calibration in the HAL's cache: %zu bytes", n);
	if (f)
		fclose(f);
	const struct q1vthal_shm s = said();
	CHECK(q1vthal_shown(&s, h, mono()) && q1vthal_ours(&s, h, mono()), "the driver is not told that it is ours");
}

#define Q1 0x1111000000000001ull
#define Q2 0x2222000000000002ull

/* nobody ever paired a Touch controller */
static void sc_none(void)
{
	hal_start();
	usleep(300000);
	use(1, 1);
	expect_ours(1);
	CHECK(state(Q1VTOUCH_ID(0)) == -1, "the other hand has nothing");
	CHECK(hal.ours_off[1] > 0 && hal.breaks[1] == 1, "listed disconnected first (%d lists), then connected once (%d)", hal.ours_off[1], hal.breaks[1]);
	const struct q1vthal_shm s = said();
	CHECK(q1vthal_real(&s, 1, mono()) == 0 && q1vthal_real(&s, 0, mono()) == 0, "real Touch controllers: none");
	int real;
	rest[1] = 1;
	CHECK(becomes(Q1VTOUCH_ID(1), 2, 1000), "at rest: asleep");
	CHECK(rate(1, &real) == 0, "at rest: no IMU");
	rest[1] = 0;
	expect_ours(1);
	use(1, 0);
	CHECK(becomes(Q1VTOUCH_ID(1), 0, 1500), "off: still listed, not connected (%d)", state(Q1VTOUCH_ID(1)));
	use(1, 1);
	expect_ours(1);
	use(0, 1);
	expect_ours(0);
	expect_ours(1);
	driver_dead = 1; /* SteamVR stopped */
	CHECK(becomes(Q1VTOUCH_ID(0), 0, 2000) && becomes(Q1VTOUCH_ID(1), 0, 500), "the driver gone: not connected");
}

/* a Quest 1 and a Quest 2 controller of that hand: which slot, which on. The press on a real one that is on reaches Meta's
 * software, and the hand is its own again when the driver says so */
static void two(int q1_first, int q1_on, int q2_on)
{
	const int a = q1_first ? 0 : 1, b = 1 - a;
	ctl(a, Q1, SB_LCON, 1, q1_on), ctl(b, Q2, SB_JEDI, 1, q2_on);
	hal_start();
	usleep(700000);
	const uint64_t before = hal.service[0];
	CHECK(!before == !(q1_on || q2_on) && !q1vtouch_is_id(before), "the real one first: %llx", (unsigned long long)before);
	use(0, 1);
	expect_ours(0);
	CHECK(state(Q1) == 0 && state(Q2) == 0, "the real ones: listed, not connected (%d, %d)", state(Q1), state(Q2));
	int real;
	rate(0, &real);
	CHECK(real == 0, "%d IMU records a second of real controllers", real);
	const struct q1vthal_shm s = said();
	CHECK(q1vthal_real(&s, 0, mono()) == (q1_on || q2_on), "a real one connected: %d", q1vthal_real(&s, 0, mono()));
	usleep(3500000);
	CHECK((fake.c[a].slept > 0) == (q1_on && !(q2_on && before == Q2)) && !fake.c[b].slept, "put to sleep: Quest 1 %d, Quest 2 %d", fake.c[a].slept, fake.c[b].slept);
	if (q1_on || q2_on) {
		const int i = q1_on ? a : b;
		const uint32_t n = hal.buttons[0];
		struct q1vthal_shm p = said();
		CHECK(!q1vthal_down(&p, 0, mono()), "pressed before the press");
		pthread_t t;
		pthread_create(&t, 0, (void *(*)(void *))press_thread, (void *)(intptr_t)i);
		usleep(100000);
		p = said();
		CHECK(q1vthal_down(&p, 0, mono()) && !q1vthal_down(&p, 1, mono()), "the driver is not told of the press");
		pthread_join(t, 0);
		CHECK(hal.buttons[0] > n, "the press on the real one did not reach Meta's software as ours");
		stand_in[0] = 0; /* driver_quest1's hotswap */
		CHECK(becomes(fake.c[i].id, 1, 2000), "the real one is connected again (%d)", state(fake.c[i].id));
		CHECK(state(Q1VTOUCH_ID(0)) == 0, "ours: listed, not connected");
		p = said();
		CHECK(!q1vthal_down(&p, 0, mono()), "still pressed after its release");
		usleep(100000);
		CHECK(hal.service[0] == fake.c[i].id, "trackingservice has %llx", (unsigned long long)hal.service[0]);
		rate(0, &real);
		CHECK(real > 300, "its IMU goes on: %d", real);
	}
}

/* Meta's stack started again with the WMR controller in use: nothing in /dev/shm but the others' files; and an older version's
 * calibration of ours in the HAL's cache */
static void sc_restart(void)
{
	FILE *f = fopen(path("cal/%016llx", (unsigned long long)Q1VTOUCH_ID(0)), "wb");
	const uint64_t size = 3;
	fwrite(&size, 8, 1, f), fwrite("old", 3, 1, f), fclose(f);
	f = fopen(path("cal/%016llx", (unsigned long long)Q1), "wb");
	fwrite(&size, 8, 1, f), fwrite("its", 3, 1, f), fclose(f);
	ctl(0, Q1, SB_LCON, 1, 0);
	use(0, 1);
	usleep(100000);
	hal_start();
	expect_ours(0);
	char b[16] = {0};
	f = fopen(path("cal/%016llx", (unsigned long long)Q1), "rb");
	CHECK(fread(b, 1, 16, f) == 11 && !strcmp(b + 8, "its"), "a real controller's calibration is left alone");
	fclose(f);
}

/* off and on again while the HAL's device thread is busy: it must see the disconnection all the same (Meta's tracker starts the
 * controller over at one) */
static void sc_busy(void)
{
	hal_start();
	use(0, 1);
	expect_ours(0);
	hal.freeze = 1;
	for (int i = 0; i < 400 && !__atomic_load_n(&hal.frozen, __ATOMIC_ACQUIRE); i++)
		usleep(5000);
	const int off = hal.ours_off[0], breaks = hal.breaks[0];
	use(0, 0);
	usleep(1800000);
	use(0, 1);
	usleep(1200000);
	hal.freeze = 0;
	usleep(100000);
	expect_ours(0);
	CHECK(hal.ours_off[0] > off && hal.breaks[0] == breaks + 1, "never seen disconnected: %d lists, %d", hal.ours_off[0] - off, hal.breaks[0] - breaks);
}

/* what is asked about ours never reaches the radio */
static void sc_calls(void)
{
	hal_start();
	use(0, 1);
	expect_ours(0);
	CHECK(syncboss_input_unpair(0, Q1VTOUCH_ID(0)) < 0 && syncboss_input_sleep(0, Q1VTOUCH_ID(0)) == 0, "unpair refused, sleep nothing");
	CHECK(!fake.unpaired, "an unpair reached libsyncboss");
}

int main(int argc, char **argv)
{
	pthread_t t;
	const char *s = argc > 2 ? argv[2] : "";
	dir = argv[1];
	mkdir(path("cal"), 0755);
	wmr = share("wmr", sizeof(*wmr)), wmr->version = Q1WMR_SHM_VERSION, wmr->magic = Q1WMR_SHM_MAGIC;
	drv = share("vtouch", sizeof(*drv)), drv->version = Q1VTOUCH_VERSION, drv->magic = Q1VTOUCH_MAGIC;
	pthread_create(&t, 0, writers, 0);
	if (!strcmp(s, "none"))
		sc_none();
	else if (!strncmp(s, "two", 3))
		two(s[3] == '1', s[4] == '1', s[5] == '1');
	else if (!strcmp(s, "restart"))
		sc_restart();
	else if (!strcmp(s, "busy"))
		sc_busy();
	else if (!strcmp(s, "calls"))
		sc_calls();
	else
		fails++, printf("no scenario %s\n", s);
	CHECK(!hal.two, "two controllers of a hand connected at once");
	CHECK(!fake.strangers, "%d calls to libsyncboss about a controller it does not know", fake.strangers);
	printf("%s: %s\n", s, fails ? "FAILED" : "ok");
	fflush(stdout);
	_exit(fails != 0);
}

#endif
