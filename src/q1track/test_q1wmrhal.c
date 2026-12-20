/* test_q1wmrhal.c: q1wmrhal.h, the WMR controllers as Meta's tracking reads them. Exits 0 when every check passes.
 * Built and run by tests/test_native.py. */
#include <stdlib.h>

#include "q1wmrhal.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static void push(struct q1wmr_controller *c, int64_t t, const float q[4], const float gyro[3])
{
	struct q1wmr_imu_sample *s = &c->imu[c->imu_count % Q1WMR_IMU_RING];
	memset(s, 0, sizeof(*s));
	s->time_ns = t;
	memcpy(s->q, q, sizeof(s->q));
	memcpy(s->gyro, gyro, sizeof(s->gyro));
	c->imu_count++;
}

static void test_calibration(void)
{
	static struct q1wmr_controller c;
	static char buf[0x1fe0]; /* what libsyncboss gives at most */
	c.led_count = 32;
	c.ring_pos[1] = 0.103f;
	for (int i = 0; i < 32; i++) {
		c.led_pos[i][0] = -0.05123f + 0.001f * (float)i;
		c.led_pos[i][2] = 0.1f;
		c.led_normal[i][1] = -1;
	}
	size_t n = q1wmr_hal_calibration(&c, buf, sizeof(buf));
	CHECK(n > 0 && n == strlen(buf));
	int depth = 0, square = 0;
	for (size_t i = 0; i < n; i++) {
		depth += (buf[i] == '{') - (buf[i] == '}');
		square += (buf[i] == '[') - (buf[i] == ']');
		CHECK(depth > 0 || i == n - 1);
	}
	CHECK(depth == 0 && square == 0);
	CHECK(strstr(buf, "\"Point0\":[-0.051230,0.000000,0.100000,0.00000,-1.00000,0.00000,70.0,60.0,0.0],\"Point1\":["));
	CHECK(strstr(buf, "\"ImuPosition\":[0.0,0.0,0.0],")); /* the LEDs are given around the IMU */
	CHECK(strstr(buf, "\"Point31\":[") && !strstr(buf, "\"Point32\""));
	CHECK(q1wmr_hal_calibration(&c, buf, n) == 0); /* one byte short: nothing, not half of it */
	CHECK(q1wmr_hal_calibration(&c, buf, n + 1) == n);
	/* the LEDs of the ring's inner face (their direction toward the ring's centre) are left out, the others numbered on */
	c.led_normal[1][1] = 1;
	c.led_normal[5][1] = 1;
	n = q1wmr_hal_calibration(&c, buf, sizeof(buf));
	CHECK(n > 0 && strstr(buf, "\"Point1\":[-0.049230,") && strstr(buf, "\"Point29\":[") && !strstr(buf, "\"Point30\""));
	CHECK(!strstr(buf, "-0.050230") && !strstr(buf, "-0.046230"));
	for (int i = 0; i < 32; i++)
		c.led_normal[i][1] = 1;
	CHECK(q1wmr_hal_calibration(&c, buf, sizeof(buf)) == 0); /* none outer: no calibration */
	CHECK(!strncmp(Q1WMR_HAL_MARK, Q1WMR_HAL_MARK_ANY, strlen(Q1WMR_HAL_MARK_ANY)) &&
	      strlen(Q1WMR_HAL_MARK) > strlen(Q1WMR_HAL_MARK_ANY));
	/* the logs and the battery file keep the upper half only: it tells the hands apart */
	CHECK(Q1WMR_HAL_ID_LEFT >> 32 != Q1WMR_HAL_ID_RIGHT >> 32);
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

static void test_presence(void)
{
	int asleep = 0;
	CHECK(q1wmr_hal_presence(1, 0, &asleep) && !asleep); /* there and awake */
	CHECK(q1wmr_hal_presence(1, 1, &asleep) && asleep);  /* resting, or hidden by the driver */
	/* switched off: gone at once, its hand's Touch controller free (it was kept 2 min and the Touch put to sleep) */
	CHECK(!q1wmr_hal_presence(0, 0, &asleep) && !asleep);
	CHECK(!q1wmr_hal_presence(0, 1, &asleep) && !asleep);
}

int main(void)
{
	test_calibration();
	test_accel();
	test_presence();
	test_feed();
	test_clock();
	if (!failed)
		printf("q1wmrhal: all checks passed\n");
	return failed;
}
