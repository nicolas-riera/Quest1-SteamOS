// test_keep_view.c: quest1_keep_view.h, the view of Steam Link VR's picture kept over frames that have none
// (issue #101). Exits 0 when every check passes. Built and run by tests/test_native.py.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../monado/src/xrt/compositor/main/quest1_direct_proto.h"
#include "quest1_keep_view.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static struct q1d_stream_half view(float u)
{
	struct q1d_stream_half h;
	memset(&h, 0, sizeof(h));
	h.h[0] = h.h[4] = h.h[8] = 1.0f;
	h.uv[0] = u;
	h.uv[2] = u + 0.5f;
	h.inside[0] = h.inside[1] = 0.5f;
	h.inside[2] = h.inside[3] = 0.25f;
	return h;
}

static struct q1d_stream_half none(void)
{
	struct q1d_stream_half h;
	memset(&h, 0, sizeof(h)); // the layers' count 0: no view, nothing of the picture shows
	return h;
}

int main(void)
{
	const uint64_t ms = 1000000ull;
	struct qkv k;
	memset(&k, 0, sizeof(k));
	uint32_t key = 0;

	// no view yet: nothing to keep, the half stays without one
	struct q1d_stream_half a = none();
	CHECK(!qkv_apply(&k, 0, &a, &key, false, 1000 * ms));
	CHECK(a.inside[2] == 0.0f);

	// a frame with a view is left as it is, and remembered
	struct q1d_stream_half v = view(0.1f), b = v;
	CHECK(!qkv_apply(&k, 0, &b, &key, false, 1000 * ms));
	CHECK(memcmp(&b, &v, sizeof(v)) == 0);

	// the next frame has none (the dashboard opening): it takes the last view
	struct q1d_stream_half c = none();
	CHECK(qkv_apply(&k, 0, &c, &key, false, 1014 * ms));
	CHECK(memcmp(&c, &v, sizeof(v)) == 0);

	// the other half has its own: none seen there yet
	struct q1d_stream_half d = none();
	CHECK(!qkv_apply(&k, 1, &d, &key, false, 1014 * ms));
	CHECK(d.inside[2] == 0.0f);

	// still kept just under QKV_KEEP_NS after the last view, not at it or later (the stream gone: black)
	struct q1d_stream_half e = none();
	CHECK(qkv_apply(&k, 0, &e, &key, false, 1499 * ms));
	struct q1d_stream_half f = none();
	CHECK(!qkv_apply(&k, 0, &f, &key, false, 1500 * ms));
	struct qkv longer = k; // (a game's last copy stays longer while the GPU has nothing newer)
	longer.longer_ns = 1500 * ms;
	struct q1d_stream_half later = f;
	CHECK(qkv_apply(&longer, 0, &later, &key, false, 2400 * ms) && !qkv_apply(&longer, 0, &f, &key, false, 3100 * ms));
	CHECK(f.inside[2] == 0.0f);

	// a newer view replaces the remembered one
	struct q1d_stream_half w = view(0.3f), g = w, h = none();
	CHECK(!qkv_apply(&k, 0, &g, &key, false, 2000 * ms));
	CHECK(qkv_apply(&k, 0, &h, &key, false, 2010 * ms));
	CHECK(memcmp(&h, &w, sizeof(w)) == 0);

	// a view with a zero height counts as none
	struct q1d_stream_half z = view(0.7f);
	z.inside[3] = 0.0f;
	CHECK(qkv_apply(&k, 0, &z, &key, false, 2020 * ms));
	CHECK(memcmp(&z, &w, sizeof(w)) == 0);

	// a clock that went back (another frame's time) keeps nothing
	struct q1d_stream_half y = none();
	CHECK(!qkv_apply(&k, 0, &y, &key, false, 1900 * ms));

	// out of range halves are left alone
	struct q1d_stream_half x = none();
	CHECK(!qkv_apply(&k, 2, &x, &key, false, 2030 * ms));
	CHECK(!qkv_apply(&k, -1, &x, &key, false, 2030 * ms));

	// the room view on: the PC keys its picture (2, green). A frame without a view has no key either: both are kept,
	// in either half, and a later frame's own key is its own again
	struct qkv r;
	memset(&r, 0, sizeof(r));
	for (int h = 0; h < 2; h++) {
		struct q1d_stream_half e = view(0.2f);
		key = 2;
		CHECK(!qkv_apply(&r, h, &e, &key, false, 5000 * ms));
		CHECK(key == 2);
	}
	for (int h = 0; h < 2; h++) {
		struct q1d_stream_half e = none();
		key = 0;
		CHECK(qkv_apply(&r, h, &e, &key, false, 5014 * ms));
		CHECK(key == 2);
	}
	struct q1d_stream_half off = view(0.2f);
	key = 0;
	CHECK(!qkv_apply(&r, 0, &off, &key, false, 5028 * ms));
	CHECK(key == 0);
	off = none();
	CHECK(qkv_apply(&r, 0, &off, &key, false, 5042 * ms));
	CHECK(key == 0);
	// the room view comes on again: vrlink's pictures are keyed before a view says so
	off = none();
	key = 0;
	CHECK(qkv_apply(&r, 0, &off, &key, true, 5056 * ms));
	CHECK(key == 2);

	// a picture shown again while the head turns: it stays where it is in the world, so the new frame sees it elsewhere
	struct qkv t;
	memset(&t, 0, sizeof(t));
	const float proj[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, -1, 0, 0, -0.1f, 0}; // (rows are vectors: w = -z)
	struct q1d_stream_half s[2];
	float want[9];
	for (int i = 0; i < 2; i++) { // the head at 0 degrees, then at 5; the picture was drawn at 0
		const float a = (float)i * 5.0f * 0.0174532925f, c5 = cosf(a), s5 = sinf(a);
		const float inv_proj[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, -10, 0, 0, -1, 10}, turn[16] = {c5, 0, -s5, 0, 0, 1, 0, 0, s5, 0, c5, 0, 0, 0, 0, 1};
		const float still[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
		float to_world[16];
		q1p_mul(inv_proj, turn, to_world);
		s[i] = i ? none() : view(0.0f);
		q1p_world(to_world, 0.99999f, s[i].world);
		float clip[12];
		q1p_clip(still, proj, clip);
		q1p_h(s[i].world, clip, i ? want : s[i].h);
		if (!i)
			memcpy(s[i].clip, clip, sizeof(clip));
	}
	const struct q1d_stream_half first = s[0], own = s[1];
	key = 0;
	CHECK(!qkv_apply(&t, 0, &s[0], &key, false, 6000 * ms) && memcmp(&s[0], &first, sizeof(first)) == 0);
	CHECK(qkv_apply(&t, 0, &s[1], &key, false, 6014 * ms) && s[1].inside[2] == 0.25f);
	CHECK(memcmp(s[1].world, own.world, sizeof(own.world)) == 0);
	for (int i = 0; i < 9; i++)
		CHECK(fabsf(s[1].h[i] - want[i]) < 1e-5f);
	// ... where the middle of the frame shows the picture 5 degrees beside its own middle, not at it
	CHECK(fabsf(fabsf(s[1].h[6] / s[1].h[8]) - tanf(5.0f * 0.0174532925f)) < 1e-3f && fabsf(first.h[6] / first.h[8]) < 1e-5f);

	if (!failed)
		printf("test_keep_view: all checks passed\n");
	return failed;
}
