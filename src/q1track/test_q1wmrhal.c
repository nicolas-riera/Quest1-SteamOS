/* test_q1wmrhal.c: q1wmrhal.h, when the CONTROLLER frames are exposed for the WMR controllers, and a WMR controller's
 * samples as the records of the Touch controller it stands in for (its IMU calibration, the feed, the clock). Exits 0 when every check
 * passes. gcc -std=gnu11 -o /tmp/t test_q1wmrhal.c && /tmp/t */
#include <stdio.h>
#include <string.h>

#include "q1wmrhal.h"

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
			fails++; \
		} \
	} while (0)

/* failed: the old tests' name for it */
#define failed fails
static void push(struct q1wmr_controller *c, int64_t t, const float q[4], const float gyro[3])
{
	struct q1wmr_imu_sample *s = &c->imu[c->imu_count % Q1WMR_IMU_RING];
	memset(s, 0, sizeof(*s));
	s->time_ns = t;
	memcpy(s->q, q, sizeof(s->q));
	memcpy(s->gyro, gyro, sizeof(s->gyro));
	c->imu_count++;
}

static void test_accel(void)
{
	struct q1wmr_imu_sample s = {.q = {1, 0, 0, 0}};
	float a[3];
	q1wmr_hal_accel(&s, a); /* at rest, level: gravity on y */
	CHECK(fabsf(a[0]) < 1e-4f && fabsf(a[1] - 9.80665f) < 1e-4f && fabsf(a[2]) < 1e-4f);
	const float r = sqrtf(0.5f);
	struct q1wmr_imu_sample t = {.q = {r, r, 0, 0}}; /* turned 90 degrees about x: the body's z is up's opposite y */
	q1wmr_hal_accel(&t, a); /* body y points to world z, body z to world -y */
	CHECK(fabsf(a[0]) < 1e-3f && fabsf(a[1]) < 1e-3f && fabsf(a[2] + 9.80665f) < 1e-3f);
	struct q1wmr_imu_sample u = {.q = {r, 0, 0, r}, .lin_acc = {2, 0, 0}}; /* 90 degrees about z: body x is world y */
	q1wmr_hal_accel(&u, a);
	CHECK(fabsf(a[0] - 9.80665f) < 1e-3f && fabsf(a[1] + 2) < 1e-3f);
}

static void test_feed(void)
{
	static struct q1wmr_controller c;
	struct q1wmr_feed f = {0};
	const float q[4] = {1, 0, 0, 0};
	int64_t t, last = 0, at = 5000000000ll;
	float a[3], g[3];
	CHECK(!q1wmr_feed_next(&f, &c, at, &t, a, g));
	/* 115 samples a second with jitter, for 4 s: 500 records a second, in order, 2 ms apart, on the samples' line */
	int n = 0;
	/* the jitter from a fixed generator: rand() gives 0..32767 on Windows, which made every step ~1 ms short */
	uint32_t seed = 1;
	for (int i = 0; i < 460; i++) {
		seed = seed * 1664525u + 1013904223u;
		at += 8695652ll + (int64_t)(seed >> 8) % 2000000 - 1000000;
		const float gy[3] = {(float)(at % 10000000000ll) * 1e-9f, 0, 0};
		push(&c, at, q, gy);
		while (q1wmr_feed_next(&f, &c, at, &t, a, g)) {
			CHECK(!last || t - last == Q1WMR_HAL_STEP_NS);
			CHECK(t <= at);
			CHECK(fabsf(g[0] - (float)(t % 10000000000ll) * 1e-9f) < 1e-4f);
			last = t;
			n++;
		}
	}
	CHECK(abs(n - 2000) < 30);
	/* a sample older than the last one (the clock set back): nothing, and the order holds */
	const float zero[3] = {0, 0, 0};
	push(&c, at - 1000000, q, zero);
	CHECK(!q1wmr_feed_next(&f, &c, at, &t, a, g));
	/* away for a second: no record is made up in between */
	at += 1000000000ll;
	push(&c, at, q, zero);
	while (q1wmr_feed_next(&f, &c, at, &t, a, g))
		CHECK(t >= at);
	at += 8000000;
	push(&c, at, q, zero);
	CHECK(q1wmr_feed_next(&f, &c, at, &t, a, g) && t == at - 8000000);
	/* far behind (the ring went round): from the newest sample, not from overwritten ones */
	while (q1wmr_feed_next(&f, &c, at, &t, a, g))
		;
	for (int i = 0; i < 100; i++)
		push(&c, at += 8000000, q, zero);
	int64_t first = 0;
	while (q1wmr_feed_next(&f, &c, at, &t, a, g))
		if (!first)
			first = t;
	CHECK(first == 0 || first >= at);
	/* another q1wmrd (its count starts again) */
	c.imu_count = 0;
	push(&c, at += 8000000, q, zero);
	push(&c, at += 8000000, q, zero);
	CHECK(!q1wmr_feed_next(&f, &c, at, &t, a, g) || t >= at - 8000000);
	while (q1wmr_feed_next(&f, &c, at, &t, a, g))
		;
	/* a sample from the future (the replay bench's, 2026-12-20: a time of the recording's boot, 13106 s ahead): skipped,
	 * and the samples after it go on */
	push(&c, at + 13106000000000ll, q, zero);
	CHECK(!q1wmr_feed_next(&f, &c, at, &t, a, g));
	int64_t newest = 0;
	for (int i = 0; i < 4; i++) {
		push(&c, at += 8000000, q, zero);
		while (q1wmr_feed_next(&f, &c, at, &t, a, g))
			newest = t;
	}
	CHECK(newest && newest <= at && newest > at - 10000000);
	/* a slot being written (its counter odd): not read until it is done */
	c.seq |= 1;
	push(&c, at += 8000000, q, zero);
	CHECK(!q1wmr_feed_next(&f, &c, at, &t, a, g));
	c.seq++;
	newest = 0;
	while (q1wmr_feed_next(&f, &c, at, &t, a, g))
		newest = t;
	CHECK(newest > at - 8000000 && newest <= at);
}

static void test_clock(void)
{
	struct sb_clock c = {0};
	const int64_t off = 123456789000ll;
	srand(2);
	int64_t at = 0;
	for (int i = 0; i < 10000; i++) { /* 10 s at 1 kHz, 0.2 to 3 ms late, in order */
		const uint64_t us = 1000000ull + (uint64_t)i * 1000;
		const int64_t a = (int64_t)us * 1000 + off + 200000 + rand() % 2800000;
		at = a > at ? a : at;
		sb_clock_push(&c, us, at);
		if (i > 200)
			CHECK(llabs(sb_clock_offset(&c) - off - 200000) < 300000);
	}
}


/* a Touch controller's IMU calibration as the HAL keeps it, and the records that give a reading in the model's frame */
static void test_imucal(void)
{
	const char cal[] = "\x02\x01{\"TrackedObject\":{\"AccCalibration\":[0.9987,0.0285,-0.018,-0.0192,0.0001,-0.9985,"
	                   "-0.0284,0.997,0.0025,-0.1239,0.0305,-0.0077],\"GyroCalibration\":[0.0073,-0.9956,-0.0275,0.0142,0.0281,"
	                   "-0.9965,0.9964,0.005,0.0198,-0.0008,0.0017,-0.0093],\"ModelPoints\":{}}}";
	struct q1wmr_imucal c;
	CHECK(q1wmr_hal_imucal(cal, sizeof(cal) - 1, &c) && c.have);
	CHECK(fabs(c.m[0][5] + 0.9985) < 1e-9 && fabs(c.b[0][0] + 0.1239) < 1e-9 && fabs(c.b[1][2] + 0.0093) < 1e-9);
	for (int k = 0; k < 2; k++) {
		const float model[3] = {0.3f, -9.7f, 1.2f};
		float raw[3];
		q1wmr_hal_to_raw(&c, k, model, raw);
		for (int i = 0; i < 3; i++) { /* Meta's tracker: model = M raw + b */
			const double back = c.m[k][3 * i] * raw[0] + c.m[k][3 * i + 1] * raw[1] + c.m[k][3 * i + 2] * raw[2] + c.b[k][i];
			CHECK(fabs(back - model[i]) < 1e-4);
		}
	}
	/* the first one's accelerometer is turned 90 degrees about x: the model's -y (gravity, at rest) is the chip's z */
	const float down[3] = {0, -9.80665f, 0};
	float raw[3];
	q1wmr_hal_to_raw(&c, 0, down, raw);
	CHECK(fabs(raw[2] - 9.8) < 0.3 && fabs(raw[0]) < 0.5 && fabs(raw[1]) < 0.5);
	/* missing or not invertible: none */
	CHECK(!q1wmr_hal_imucal("{\"AccCalibration\":[1,0,0,0,1,0,0,0,1,0,0,0]}", 44, &c) && !c.have);
	const char flat[] = "\"AccCalibration\":[0,0,0,0,0,0,0,0,0,0,0,0],\"GyroCalibration\":[1,0,0,0,1,0,0,0,1,0,0,0]";
	CHECK(!q1wmr_hal_imucal(flat, sizeof(flat) - 1, &c));
	/* without one, the readings as they are */
	struct q1wmr_imucal none = {0};
	q1wmr_hal_to_raw(&none, 0, down, raw);
	CHECK(raw[1] == down[1]);
}

/* A Touch controller listed without its information (not awake since libsyncboss started) is listed connected for a
 * stand-in with the cache's, and not at all without (Meta's HAL aborted on it, 2026-12-20) */
static void test_info(void)
{
	struct sb_device cache[4];
	memset(cache, 0, sizeof(cache));
	struct sb_device full = {.id = 0x1234, .connected = 1, .type = 2, .subtype = 1, .accel_scale = 2, .battery_percent = 80};
	strcpy(full.fw_version, "1.2"), strcpy(full.fw_expected, "1.2"), strcpy(full.serial, "S");
	struct sb_device bare = {.id = 0x1234, .type = 2, .subtype = 1, .battery_percent = 50};
	CHECK(q1wmr_hal_info_full(&full) && !q1wmr_hal_info_full(&bare));
	CHECK(!q1wmr_hal_info_keep(cache, 4, &bare) && !q1wmr_hal_info_of(cache, 4, 0x1234));
	struct sb_device d = bare; /* nothing known: left as it is */
	CHECK(!q1wmr_hal_info_list(&d, q1wmr_hal_info_of(cache, 4, d.id), 0) && !d.connected);
	CHECK(q1wmr_hal_info_keep(cache, 4, &full) && !q1wmr_hal_info_keep(cache, 4, &full)); /* kept once */
	full.connected = 0, full.battery_percent = 10; /* only its state changed: the cache did not */
	CHECK(!q1wmr_hal_info_keep(cache, 4, &full));
	const struct sb_device *k = q1wmr_hal_info_of(cache, 4, 0x1234);
	CHECK(k && !k->connected && !strcmp(k->fw_expected, "1.2") && cache[1].id == 0);
	CHECK(q1wmr_hal_info_list(&d, k, 1));
	CHECK(d.connected && d.asleep && !strcmp(d.fw_expected, "1.2") && !strcmp(d.serial, "S") && d.accel_scale == 2);
	CHECK(d.battery_percent == 50); /* the list's own battery */
	struct sb_device other = bare; /* another controller's information is never given */
	other.id = 0x99;
	CHECK(!q1wmr_hal_info_list(&other, k, 0) && !other.connected);
	struct sb_device listed = full; /* libsyncboss has it: its own kept */
	strcpy(listed.fw_version, "1.3");
	CHECK(q1wmr_hal_info_list(&listed, k, 0) && listed.connected && !listed.asleep && !strcmp(listed.fw_version, "1.3"));
	struct sb_device second = full; /* another one goes to an empty slot */
	second.id = 0x5678;
	CHECK(q1wmr_hal_info_keep(cache, 4, &second) && cache[1].id == 0x5678 && cache[0].id == 0x1234);
}

/* A stand-in's off held 0.5 s, and its Touch controller listed disconnected for 0.5 s as it begins */
static void test_vt_step(void)
{
	struct q1wmr_vt v = {0};
	const int64_t s = 1000000000ll, t = 100 * s;
	CHECK(!q1wmr_hal_vt_step(&v, 1, t) && !v.on);               /* nothing yet */
	CHECK(q1wmr_hal_vt_step(&v, 0, t) && v.on && v.gone_until == t + Q1WMR_HAL_GONE_NS); /* begins: listed disconnected */
	CHECK(!q1wmr_hal_vt_step(&v, 0, t + s / 4) && v.gone_until); /* still */
	CHECK(q1wmr_hal_vt_step(&v, 0, t + s / 2) && v.on && !v.gone_until); /* listed again: told */
	CHECK(!q1wmr_hal_vt_step(&v, 0, t + s));
	CHECK(!q1wmr_hal_vt_step(&v, 1, t + 2 * s) && v.on);        /* the driver's off a moment: held */
	CHECK(!q1wmr_hal_vt_step(&v, 1, t + 2 * s + s / 4) && v.on);
	CHECK(!q1wmr_hal_vt_step(&v, 0, t + 2 * s + s / 3) && v.on && !v.off_since && !v.gone_until); /* back: never told */
	CHECK(!q1wmr_hal_vt_step(&v, 2, t + 3 * s) && v.on);
	CHECK(q1wmr_hal_vt_step(&v, 2, t + 3 * s + s / 2) && !v.on && !v.gone_until); /* 0.5 s: off */
	CHECK(q1wmr_hal_vt_step(&v, 0, t + 4 * s) && v.on && v.gone_until == t + 4 * s + Q1WMR_HAL_GONE_NS); /* again */
	CHECK(!q1wmr_hal_vt_step(&v, 1, t + 4 * s + s / 10) && v.on); /* off before listed again: still held */
}

int main(void)
{
	static struct q1wmr_shm s;
	const int64_t now = 50000000000ll;
	CHECK(!q1wmr_hal_awake(NULL, now)); /* no q1wmrd */
	CHECK(!q1wmr_hal_awake(&s, now));   /* no controller */
	for (int h = 0; h < 2; h++) {
		memset(&s, 0, sizeof(s));
		s.hand[h].connected = 1;
		s.hand[h].time_ns = now - 5000000;
		CHECK(q1wmr_hal_awake(&s, now));
		s.hand[h].asleep = 1; /* put down: the Touch controllers' exposure */
		CHECK(!q1wmr_hal_awake(&s, now));
		s.hand[h].asleep = 0, s.hand[h].time_ns = now - Q1WMR_HAL_STALE_NS; /* q1wmrd died */
		CHECK(!q1wmr_hal_awake(&s, now));
		s.hand[h].time_ns = now, s.hand[h].connected = 0; /* switched off */
		CHECK(!q1wmr_hal_awake(&s, now));
	}
	/* never darker than Meta's own, the other fields kept */
	struct sb_exposure e = {{{40, 48, 7, 0}, {40, 64, 7, 0}, {800, 48, 7, 0}, {40, 200, 7, 0}}};
	q1wmr_hal_exposure(&e, 400, 64);
	CHECK(e.cam[0].us == 400 && e.cam[0].gain16 == 64 && e.cam[0].other == 7);
	CHECK(e.cam[1].us == 400 && e.cam[1].gain16 == 64);
	CHECK(e.cam[2].us == 800 && e.cam[2].gain16 == 64);
	CHECK(e.cam[3].us == 400 && e.cam[3].gain16 == 200);
	test_accel();
	test_feed();
	test_clock();
	test_imucal();
	test_info();
	test_vt_step();
	if (!fails)
		printf("q1wmrhal: all checks passed\n");
	return fails ? 1 : 0;
}
