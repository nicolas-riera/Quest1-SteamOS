/* test_q1wmrhal.c: q1wmrhal.h, when the CONTROLLER frames are exposed for the WMR controllers, and a WMR controller's
 * samples as the records of the Touch controller it is for Meta's tracking (the feed, the clock, the list). Exits 0 when every check
 * passes. gcc -std=gnu11 -o /tmp/t test_q1wmrhal.c && /tmp/t */
#include <stdio.h>
#include <stdlib.h>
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


/* The list Meta's software gets: ours, the real ones of its hand as not connected, never more than there is room for */
static void test_list(void)
{
	struct sb_device d[6];
	struct q1wmr_ours o[2] = {{0}};
	int full[2];
	memset(d, 0, sizeof(d));
	d[0] = (struct sb_device){.id = 0x11, .connected = 1, .type = SB_LCON, .subtype = 1, .desc = "0x08", .fw_expected = "1", .battery_percent = 80};
	d[1] = (struct sb_device){.id = 0x22, .connected = 1, .type = SB_JEDI, .subtype = 2, .desc = "0x08"};
	d[2] = (struct sb_device){.id = 0x33, .type = SB_JEDI, .subtype = 1};
	struct sb_device was[6];
	memcpy(was, d, sizeof(d));
	CHECK(q1wmr_hal_list(d, 3, 6, o, full) == 3 && !memcmp(was, d, sizeof(d)) && !full[0] && !full[1]); /* none: as it was */
	o[0].on = o[0].gone = 1;
	CHECK(q1wmr_hal_list(d, 3, 6, o, full) == 4 && o[0].listed);
	CHECK(d[0].id == 0x11 && !d[0].connected && !d[0].desc[0] && !d[0].fw_expected[0] && d[0].type == SB_LCON && d[0].subtype == 1);
	CHECK(!memcmp(&was[1], &d[1], sizeof(d[1])) && d[2].id == 0x33); /* the other hand's: untouched */
	CHECK(d[3].id == Q1VTOUCH_ID(0) && !d[3].connected && !d[3].desc[0] && d[3].type == SB_LCON && d[3].subtype == 1);
	memcpy(d, was, sizeof(d));
	o[0].gone = 0, o[0].asleep = 1;
	CHECK(q1wmr_hal_list(d, 3, 6, o, full) == 4 && d[3].connected && d[3].asleep && d[3].fw_up_to_date);
	/* what Meta's software aborts without */
	CHECK(d[3].serial[0] && d[3].pcb_serial[0] && d[3].desc[0] && d[3].fw_expected[0] && !strcmp(d[3].fw_version, d[3].fw_expected));
	CHECK(d[3].accel_scale > 0 && d[3].gyro_scale > 0 && d[3].gyro_range == 2000);
	memcpy(d, was, sizeof(d));
	o[0].on = 0; /* off: it stays in the list, the real one is itself again */
	CHECK(q1wmr_hal_list(d, 3, 6, o, full) == 4 && !d[3].connected && !memcmp(was, d, 3 * sizeof(d[0])));
	memcpy(d, was, sizeof(d));
	o[1].on = 1;
	CHECK(q1wmr_hal_list(d, 3, 4, o, full) == 4 && !full[0] && full[1] && !o[1].listed); /* room for one */
	CHECK(q1wmr_hal_list(d, 4, 4, o, full) == 4 && full[0] && full[1]);
	const struct sb_device other = {.id = 5, .type = 6, .subtype = 1}, none = {.id = 5, .type = 2, .subtype = 4};
	CHECK(q1wmr_hal_hand(&other) == -1 && q1wmr_hal_hand(&none) == -1);
}

/* the model: two controllers, each with its calibration, and the HAL's cache file of it */
static void test_model(void)
{
	char a[8192], b[8192], f[8200];
	const size_t n = q1vtouch_calibration(0, a, sizeof(a)), m = q1vtouch_calibration(1, b, sizeof(b));
	CHECK(n > 1000 && m > 1000 && n < sizeof(a) && (n != m || memcmp(a, b, n)));
	CHECK(!q1vtouch_calibration(0, a, n) && !q1vtouch_calibration(0, a, 0) && q1vtouch_calibration(0, a, n + 1) == n);
	CHECK(Q1VTOUCH_ID(0) != Q1VTOUCH_ID(1) && q1vtouch_is_id(Q1VTOUCH_ID(0)) && q1vtouch_is_id(Q1VTOUCH_ID(1)));
	CHECK(!q1vtouch_is_id(0) && !q1vtouch_is_id(Q1VTOUCH_ID_BASE) && !q1vtouch_is_id(Q1VTOUCH_ID(1) + 1));
	const uint64_t len = n;
	memcpy(f, &len, 8), memcpy(f + 8, a, n);
	CHECK(q1wmr_hal_cached(f, n + 8, a, n) && !q1wmr_hal_cached(f, n + 7, a, n) && !q1wmr_hal_cached(f, 4, a, n));
	CHECK(!q1wmr_hal_cached(f, n + 8, b, n));
	/* no part of the ring like another: put on itself or on the other hand's turned any other way (in steps of 3 degrees about its
	 * axis, and flipped), few LEDs fall near one that faces the same way */
	int most = 0;
	for (int hand = 0; hand < 2; hand++)
		for (int flip = 0; flip < 2; flip++)
			for (int turn = 0; turn < 120; turn++) {
				if (!hand && !flip && (turn < 4 || turn > 116))
					continue; /* itself, in its place */
				const float t = turn * 3 * 0.017453293f;
				int hit = 0;
				for (int i = 0; i < Q1VTOUCH_LEDS; i++) {
					float p[3], u[3], q[3], v[3], r[3], w[3];
					q1vtouch_led(hand, i, p, u);
					p[1] -= 0.03f;
					if (flip)
						p[1] = -p[1], p[2] = -p[2], u[1] = -u[1], u[2] = -u[2];
					r[0] = p[0] * cosf(t) - p[1] * sinf(t), r[1] = p[0] * sinf(t) + p[1] * cosf(t), r[2] = p[2];
					w[0] = u[0] * cosf(t) - u[1] * sinf(t), w[1] = u[0] * sinf(t) + u[1] * cosf(t), w[2] = u[2];
					for (int k = 0, near = 0; k < Q1VTOUCH_LEDS && !near; k++) {
						q1vtouch_led(0, k, q, v);
						q[1] -= 0.03f;
						const float dx = q[0] - r[0], dy = q[1] - r[1], dz = q[2] - r[2];
						near = dx * dx + dy * dy + dz * dz < 9e-6f && v[0] * w[0] + v[1] * w[1] + v[2] * w[2] > 0.7f;
						hit += near;
					}
				}
				most = hit > most ? hit : most;
			}
	CHECK(most <= 5);
}

/* A stand-in's off held 0.5 s, and its Touch controller listed disconnected for 0.5 s as it begins */
static void test_vt_step(void)
{
	struct q1wmr_vt v = {0};
	const int64_t s = 1000000000ll, t = 100 * s;
	CHECK(!q1wmr_hal_vt_step(&v, 1, t) && !v.on);               /* nothing yet */
	CHECK(q1wmr_hal_vt_step(&v, 0, t) && v.on && v.gone_until == t + Q1WMR_HAL_GONE_NS); /* begins: listed disconnected */
	CHECK(!q1wmr_hal_vt_step(&v, 0, t + s / 4) && v.gone_until); /* still */
	CHECK(!q1wmr_hal_vt_step(&v, 0, t + s / 2) && v.gone_until); /* the HAL has not been given that list yet */
	v.shown = 1;
	CHECK(q1wmr_hal_vt_step(&v, 0, t + s / 2) && v.on && !v.gone_until); /* listed again: told */
	CHECK(!q1wmr_hal_vt_step(&v, 0, t + s));
	CHECK(!q1wmr_hal_vt_step(&v, 1, t + 2 * s) && v.on);        /* the driver's off a moment: held */
	CHECK(!q1wmr_hal_vt_step(&v, 1, t + 2 * s + s / 4) && v.on);
	CHECK(!q1wmr_hal_vt_step(&v, 0, t + 2 * s + s / 3) && v.on && !v.off_since && !v.gone_until); /* back: never told */
	CHECK(!q1wmr_hal_vt_step(&v, 2, t + 3 * s) && v.on);
	CHECK(q1wmr_hal_vt_step(&v, 2, t + 3 * s + s / 2) && !v.on && !v.gone_until); /* 0.5 s: off */
	CHECK(q1wmr_hal_vt_step(&v, 0, t + 4 * s) && v.on && v.gone_until == t + 4 * s + Q1WMR_HAL_GONE_NS && !v.shown); /* again */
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
	test_list();
	test_model();
	test_vt_step();
	if (!fails)
		printf("q1wmrhal: all checks passed\n");
	return fails ? 1 : 0;
}
