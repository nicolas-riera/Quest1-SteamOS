// Unit test of q1hidl.h, the HIDL parcels q1-pair-hal sends to Meta's sensors HAL and reads back: the request's
// scatter-gather objects (a hidl_string is a header buffer plus its characters as the header's child), and the replies
// (binder handle, vector with elements, the empty vector the HAL sends as a header alone, malformed ones refused).
// Build: gcc -std=gnu11 -O2 test_q1hidl.c -o test_q1hidl
#include "q1hidl.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

static struct q1_buf_obj obj_at(const struct q1_parcel *p, size_t i)
{
	struct q1_buf_obj o;
	memcpy(&o, p->data + p->offs[i], sizeof(o));
	return o;
}

// a reply built the way the HAL's libhwbinder lays it out
struct fake {
	uint8_t data[256];
	uint64_t offs[8];
	size_t len, noffs;
};
static void f_raw(struct fake *f, const void *d, size_t n)
{
	memcpy(f->data + f->len, d, n);
	f->len += (n + 3) & ~(size_t)3;
}
static void f_obj(struct fake *f, const void *o, size_t n)
{
	f->offs[f->noffs++] = f->len;
	f_raw(f, o, n);
}
static struct q1_reply f_reply(const struct fake *f)
{
	struct q1_reply r;
	memset(&r, 0, sizeof(r));
	r.data = f->data;
	r.len = f->len;
	r.offs = f->offs;
	r.noffs = f->noffs;
	return r;
}
static struct q1_buf_obj buf(const void *b, uint64_t len, int parent)
{
	struct q1_buf_obj o;
	memset(&o, 0, sizeof(o));
	o.type = Q1_TYPE_PTR;
	o.buffer = (uint64_t)(uintptr_t)b;
	o.length = len;
	if (parent >= 0) {
		o.flags = Q1_BUF_HAS_PARENT;
		o.parent = (uint64_t)parent;
		o.parent_offset = 0;
	}
	return o;
}

int main(void)
{
	CHECK(sizeof(struct q1_flat_obj) == 24 && sizeof(struct q1_buf_obj) == 40 && sizeof(struct q1_hidl_blob) == 16);

	// ---- request: IServiceManager::get("...IControllerProvider", "default") ----
	static const char fq[] = "vendor.oculus.hardware.sensors@1.0::IControllerProvider";
	struct q1_parcel p;
	q1p_init(&p);
	q1p_cstr(&p, "android.hidl.manager@1.0::IServiceManager");
	CHECK(p.len == 44); // 41 characters + NUL, padded to 4
	CHECK(memcmp(p.data, "android.hidl.manager@1.0::IServiceManager", 42) == 0);
	q1p_hidl_string(&p, fq);
	q1p_hidl_string(&p, "default");
	CHECK(!p.err && p.noffs == 4 && p.len == 44 + 4 * 40);
	for (size_t i = 0; i < p.noffs; i++)
		CHECK(p.offs[i] == 44 + 40 * i && p.offs[i] % 4 == 0);
	struct q1_buf_obj h0 = obj_at(&p, 0), s0 = obj_at(&p, 1), h1 = obj_at(&p, 2), s1 = obj_at(&p, 3);
	CHECK(h0.type == Q1_TYPE_PTR && h0.flags == 0 && h0.length == 16);
	const struct q1_hidl_blob *b0 = (const struct q1_hidl_blob *)(uintptr_t)h0.buffer;
	CHECK(b0->ptr == (uint64_t)(uintptr_t)fq && b0->size == strlen(fq));
	CHECK(s0.flags == Q1_BUF_HAS_PARENT && s0.parent == 0 && s0.parent_offset == 0 && s0.length == strlen(fq) + 1);
	CHECK(s0.buffer == (uint64_t)(uintptr_t)fq);
	CHECK(h1.flags == 0 && s1.parent == 2 && s1.length == 8);
	// the buffers' sizes, each rounded up to 8: 16 + 56 + 16 + 8
	CHECK(p.sg_size == 16 + 56 + 16 + 8);

	// pairController(addr): the token, then the address as one 8-byte buffer
	uint64_t addr = 0x1122334455667788ULL;
	q1p_init(&p);
	q1p_cstr(&p, "vendor.oculus.hardware.sensors@1.0::IControllerManagementClient");
	q1p_buf(&p, &addr, sizeof(addr), -1, 0);
	CHECK(!p.err && p.noffs == 1 && p.sg_size == 8 && obj_at(&p, 0).length == 8);

	// too many objects (the data runs out first): refused, never written past the arrays
	q1p_init(&p);
	for (int i = 0; i < Q1_MAX_OBJS + 2; i++)
		q1p_buf(&p, &addr, 8, -1, 0);
	CHECK(p.err && p.noffs <= Q1_MAX_OBJS && p.len <= sizeof(p.data));

	// ---- reply: a binder ----
	struct fake f;
	memset(&f, 0, sizeof(f));
	int32_t zero = 0;
	f_raw(&f, &zero, 4);
	struct q1_flat_obj fo;
	memset(&fo, 0, sizeof(fo));
	fo.type = Q1_TYPE_HANDLE;
	fo.binder = 7;
	f_obj(&f, &fo, sizeof(fo));
	struct q1_reply r = f_reply(&f);
	uint32_t handle = 0;
	CHECK(q1r_status(&r) == 0 && q1r_handle(&r, &handle) == 1 && handle == 7);
	// a null binder (service not there)
	memset(&f, 0, sizeof(f));
	f_raw(&f, &zero, 4);
	memset(&fo, 0, sizeof(fo));
	fo.type = Q1_TYPE_BINDER;
	f_obj(&f, &fo, sizeof(fo));
	r = f_reply(&f);
	CHECK(q1r_status(&r) == 0 && q1r_handle(&r, &handle) == 0);
	// a binder where no object is registered: refused
	memset(&f, 0, sizeof(f));
	f_raw(&f, &zero, 4);
	fo.type = Q1_TYPE_HANDLE;
	f_raw(&f, &fo, sizeof(fo));
	r = f_reply(&f);
	CHECK(q1r_status(&r) == 0 && q1r_handle(&r, &handle) == -1);

	// ---- reply: vec of two 48-byte elements ----
	uint8_t elems[2][48];
	memset(elems, 0, sizeof(elems));
	elems[1][8] = 0x42;
	struct q1_hidl_blob vec = {(uint64_t)(uintptr_t)elems, 2, 0, {0}};
	memset(&f, 0, sizeof(f));
	f_raw(&f, &zero, 4);
	struct q1_buf_obj top = buf(&vec, 16, -1), child = buf(elems, sizeof(elems), 0);
	f_obj(&f, &top, sizeof(top));
	f_obj(&f, &child, sizeof(child));
	r = f_reply(&f);
	const uint8_t *e = NULL;
	CHECK(q1r_status(&r) == 0 && q1r_hidl_vec(&r, 48, &e) == 2 && e == elems[0] && e[48 + 8] == 0x42);
	// the wrong element size: refused
	r = f_reply(&f);
	q1r_status(&r);
	CHECK(q1r_hidl_vec(&r, 448, &e) == -1 && e == NULL);
	// the child names another parent: refused
	memset(&f, 0, sizeof(f));
	f_raw(&f, &zero, 4);
	child = buf(elems, sizeof(elems), 3);
	f_obj(&f, &top, sizeof(top));
	f_obj(&f, &child, sizeof(child));
	r = f_reply(&f);
	q1r_status(&r);
	CHECK(q1r_hidl_vec(&r, 48, &e) == -1);
	// the empty vector as the HAL sends it: the header alone, no elements buffer
	struct q1_hidl_blob empty = {0, 0, 0, {0}};
	memset(&f, 0, sizeof(f));
	f_raw(&f, &zero, 4);
	top = buf(&empty, 16, -1);
	f_obj(&f, &top, sizeof(top));
	r = f_reply(&f);
	CHECK(q1r_status(&r) == 0 && q1r_hidl_vec(&r, 48, &e) == 0);
	// a reply too short for the status
	memset(&f, 0, sizeof(f));
	r = f_reply(&f);
	CHECK(q1r_status(&r) == -1);

	if (fails)
		return 1;
	printf("test_q1hidl: ok\n");
	return 0;
}
