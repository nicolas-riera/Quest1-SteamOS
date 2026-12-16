// test_keep_view.c: quest1_keep_view.h, the view of Steam Link VR's picture kept over frames that have none
// (issue #101). Exits 0 when every check passes. Built and run by tests/test_native.py.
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

	// no view yet: nothing to keep, the half stays without one
	struct q1d_stream_half a = none();
	CHECK(!qkv_apply(&k, 0, &a, 1000 * ms));
	CHECK(a.inside[2] == 0.0f);

	// a frame with a view is left as it is, and remembered
	struct q1d_stream_half v = view(0.1f), b = v;
	CHECK(!qkv_apply(&k, 0, &b, 1000 * ms));
	CHECK(memcmp(&b, &v, sizeof(v)) == 0);

	// the next frame has none (the dashboard opening): it takes the last view
	struct q1d_stream_half c = none();
	CHECK(qkv_apply(&k, 0, &c, 1014 * ms));
	CHECK(memcmp(&c, &v, sizeof(v)) == 0);

	// the other half has its own: none seen there yet
	struct q1d_stream_half d = none();
	CHECK(!qkv_apply(&k, 1, &d, 1014 * ms));
	CHECK(d.inside[2] == 0.0f);

	// still kept just under QKV_KEEP_NS after the last view, not at it or later (the stream gone: black)
	struct q1d_stream_half e = none();
	CHECK(qkv_apply(&k, 0, &e, 1499 * ms));
	struct q1d_stream_half f = none();
	CHECK(!qkv_apply(&k, 0, &f, 1500 * ms));
	CHECK(f.inside[2] == 0.0f);

	// a newer view replaces the remembered one
	struct q1d_stream_half w = view(0.3f), g = w, h = none();
	CHECK(!qkv_apply(&k, 0, &g, 2000 * ms));
	CHECK(qkv_apply(&k, 0, &h, 2010 * ms));
	CHECK(memcmp(&h, &w, sizeof(w)) == 0);

	// a view with a zero height counts as none
	struct q1d_stream_half z = view(0.7f);
	z.inside[3] = 0.0f;
	CHECK(qkv_apply(&k, 0, &z, 2020 * ms));
	CHECK(memcmp(&z, &w, sizeof(w)) == 0);

	// a clock that went back (another frame's time) keeps nothing
	struct q1d_stream_half y = none();
	CHECK(!qkv_apply(&k, 0, &y, 1900 * ms));

	// out of range halves are left alone
	struct q1d_stream_half x = none();
	CHECK(!qkv_apply(&k, 2, &x, 2030 * ms));
	CHECK(!qkv_apply(&k, -1, &x, 2030 * ms));

	if (!failed)
		printf("test_keep_view: all checks passed\n");
	return failed;
}
