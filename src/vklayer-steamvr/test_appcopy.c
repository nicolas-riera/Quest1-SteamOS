// test_appcopy.c: quest1_appcopy.h, an app's picture composited by Monado: which one, when, where. Exits 0 when every check passes.
// Built and run by tests/test_native.py.
#include <math.h>
#include <stdio.h>

#include "quest1_appcopy.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

int main(void)
{
	// the newest picture when it is this pass' eye's, the frame's own otherwise, never outside of the three
	CHECK(q1_app_slot(0, 7, 7, 2) == 0 && q1_app_slot(2, 7, 7, 0) == 2);
	CHECK(q1_app_slot(1, 6, 7, 2) == 2 && q1_app_slot(3, 7, 7, 1) == 1 && q1_app_slot(9, 0, 7, 9) == 2);

	const uint64_t ms = 1000000;
	uint64_t t = 5000 * ms;
	struct q1_app a = {0};
	CHECK(!q1_app_ready(&a, t));
	for (int i = 0; i < Q1_APP_LEARN; i++, t += 14 * ms) {
		CHECK(!q1_app_ready(&a, t));
		q1_app_look(&a, true, 1230, 1327, t);
	}
	CHECK(q1_app_ready(&a, t));
	CHECK(q1_app_given(&a, 1230, 1327, t) && q1_app_ready(&a, t));
	// another size: seen anew first
	CHECK(!q1_app_given(&a, 1000, 1000, t) && !q1_app_ready(&a, t));
	for (int i = 0; i < Q1_APP_LEARN; i++, t += 14 * ms)
		q1_app_look(&a, true, 1000, 1000, t);
	CHECK(q1_app_ready(&a, t));
	// one frame that is not known starts it over
	q1_app_look(&a, false, 0, 0, t);
	CHECK(!q1_app_ready(&a, t));
	// each failure holds it longer, the fourth for good: a picture that keeps going away is worse than a slow one
	for (int f = 0; f < Q1_APP_TRIES; f++) {
		for (int i = 0; i < Q1_APP_LEARN; i++, t += 14 * ms)
			q1_app_look(&a, true, 1000, 1000, t);
		CHECK(q1_app_ready(&a, t));
		q1_app_failed(&a, t);
		const uint64_t held = t + ((uint64_t)1000 << f) * ms;
		for (; t < held; t += 14 * ms) {
			q1_app_look(&a, true, 1000, 1000, t);
			CHECK(!q1_app_ready(&a, t));
		}
	}
	for (int i = 0; i < 2000; i++, t += 14 * ms)
		q1_app_look(&a, true, 1000, 1000, t);
	CHECK(!q1_app_ready(&a, t));
	// the next app has nothing to do with it
	t += 3000 * ms;
	for (int i = 0; i < Q1_APP_LEARN; i++, t += 14 * ms)
		q1_app_look(&a, true, 1000, 1000, t);
	CHECK(q1_app_ready(&a, t));
	CHECK(!q1_app_ready(&a, t + 2000 * ms)); // (gone)

	CHECK(q1_app_placeholder(1, 1) && !q1_app_placeholder(1444, 1444));

	// sizes by handle: thousands at once, and none lost as others go
	struct q1_sizes m = {0};
	uint32_t w, h;
	CHECK(!q1_sizes_get(&m, 5, &w, &h));
	q1_sizes_del(&m, 5);
	for (uint64_t i = 1; i <= 5000; i++)
		q1_sizes_put(&m, i * 0x140, (uint32_t)i, 7);
	for (uint64_t i = 1; i <= 5000; i += 3)
		q1_sizes_del(&m, i * 0x140);
	q1_sizes_put(&m, 2 * 0x140, 99, 8); // (a handle used again)
	int lost = 0;
	for (uint64_t i = 1; i <= 5000; i++) {
		const bool there = q1_sizes_get(&m, i * 0x140, &w, &h);
		lost += there != (i % 3 != 1) || (there && (w != (i == 2 ? 99 : i) || h != (i == 2 ? 8 : 7)));
	}
	CHECK(!lost && m.n == 5000 - 1667 && !q1_sizes_get(&m, 0, &w, &h));

	uint32_t eye[2], buf[2];
	q1_app_size(1230, 1327, 1500, 1664, eye, buf);
	CHECK(eye[0] == 1230 && eye[1] == 1327 && buf[0] == 1230 && buf[1] == 2 * 1327 + 4 * Q1_APP_EDGE);
	CHECK(q1_app_row(1, eye[1]) + eye[1] + Q1_APP_EDGE == buf[1]);
	q1_app_size(3000, 1000, 1500, 1664, eye, buf);
	CHECK(eye[0] == 1500 && eye[1] == 1000);

	// a view: its corners land on the eye's own rows, upside down too
	for (int k = 0; k < 2; k++) {
		float uv[4] = {0, 1, 1, 0}, in[4] = {0.5f, 0.5f, 0.5f, 0.5f};
		q1_app_place(k, eye[1], buf[1], uv, in);
		const float top = (float)q1_app_row(k, eye[1]), h = (float)buf[1];
		CHECK(uv[0] == 0 && uv[2] == 1);
		CHECK(fabsf(uv[3] * h - top) < 1e-2f && fabsf(uv[1] * h - top - 1000) < 1e-2f);
		CHECK(fabsf((in[1] - in[3]) * h - top) < 1e-2f && fabsf((in[1] + in[3]) * h - top - 1000) < 1e-2f);
	}
	// a picture in linear light is encoded by its copy, once: the frame that shows that copy again says sRGB too
	uint32_t first = 0, again = 0, own = 1;
	CHECK(q1_app_encode(&first) && first == 1);
	q1_app_encode(&again);
	CHECK(again == 1 && !q1_app_encode(&own) && own == 1);
	// another size: the old buffers go once no frame shows them, and not at once again
	CHECK(!q1_app_refit(0, false, 0, 5000 * ms) && !q1_app_refit(Q1_REFIT_FRAMES - 1, false, 0, 5000 * ms));
	CHECK(!q1_app_refit(Q1_REFIT_FRAMES, true, 0, 5000 * ms) && q1_app_refit(Q1_REFIT_FRAMES, false, 0, 5000 * ms));
	CHECK(!q1_app_refit(50, false, 4500 * ms, 5000 * ms) && q1_app_refit(50, false, 4000 * ms, 5000 * ms));

	// a game's own pictures: 72 even ones, then one shown twice, one that comes too late for its frame and is passed over
	struct q1_app_seen n = {0};
	float at[16] = {0};
	uint64_t f = 5000 * ms;
	uint32_t place = 0;
	for (int i = 0; i <= 72; i++, f += 14 * ms, place = (place + 1) % 3)
		q1_app_seen(&n, place, at, f); // (the head stands still: the ring tells them apart)
	CHECK(n.news == 72 && !n.again && !n.passed && !n.uneven && n.longest_ns == 14 * ms);
	q1_app_seen_told(&n);
	q1_app_seen(&n, (place + 2) % 3, at, f), f += 14 * ms;
	CHECK(!n.news && n.again == 1);
	q1_app_seen(&n, (place + 1) % 3, at, f), f += 14 * ms;
	CHECK(n.news == 1 && n.passed == 1 && n.uneven == 1 && n.longest_ns == 28 * ms);
	at[3] = 0.01f; // three further: the same place, another pose
	q1_app_seen(&n, (place + 1) % 3, at, f);
	CHECK(n.news == 2);
	q1_app_seen_told(&n);
	q1_app_seen(&n, 0, at, f + 3000 * ms); // (another game's: no gap of the one before)
	CHECK(!n.news && !n.longest_ns);
	if (!failed)
		printf("ok\n");
	return failed;
}
