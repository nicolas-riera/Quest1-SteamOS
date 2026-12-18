// Minimal HIDL parcels for hwbinder (Android 10's libhwbinder layout, 64-bit), enough for q1pairhal.c to call Meta's
// sensors HAL without libhwbinder or bionic. Standard C only, so test_q1hidl.c runs on any PC.
//
// What a HIDL call carries (libhwbinder Parcel, checked against the BpHw* proxies of the HAL's interface library):
//   request: writeInterfaceToken(descriptor) = the descriptor as a C string (NUL, padded to 4), then the arguments.
//            A struct argument (hidl_string, hidl_vec, ControllerAddr...) is not inline: it is a scatter-gather buffer
//            object (BINDER_TYPE_PTR) the kernel copies to the receiver; what it points to (a string's characters, a
//            vector's elements) is a second buffer object with HAS_PARENT, and the kernel rewrites the pointer at
//            parent_offset in the parent's copy.
//   reply:   int32 exception code (0 = no exception, the only case read here), then the results the same way: a
//            binder is a flat object (BINDER_TYPE_HANDLE in the client), a vector a buffer object with its elements as
//            a child buffer.
// The object layouts below are the kernel's (uapi linux/android/binder.h); q1pairhal.c checks them against it.
#ifndef Q1HIDL_H
#define Q1HIDL_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define Q1_PACK(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
#define Q1_TYPE_BINDER Q1_PACK('s', 'b', '*', 0x85)
#define Q1_TYPE_HANDLE Q1_PACK('s', 'h', '*', 0x85)
#define Q1_TYPE_PTR Q1_PACK('p', 't', '*', 0x85)
#define Q1_BUF_HAS_PARENT 0x01u

struct q1_flat_obj { // struct flat_binder_object
	uint32_t type, flags;
	uint64_t binder; // the handle (low 32 bits) for BINDER_TYPE_HANDLE
	uint64_t cookie;
};
struct q1_buf_obj { // struct binder_buffer_object
	uint32_t type, flags;
	uint64_t buffer, length, parent, parent_offset;
};
struct q1_hidl_blob { // hidl_string and hidl_vec<T>: pointer, size (characters or elements), owns-buffer flag
	uint64_t ptr;
	uint32_t size;
	uint8_t owns, pad[3];
};

#define Q1_MAX_OBJS 16
struct q1_parcel {
	uint8_t data[512];
	size_t len;
	uint64_t offs[Q1_MAX_OBJS]; // data offsets of the objects, in order (a child names its parent by this index)
	size_t noffs;
	uint64_t sg_size; // bytes of the scatter-gather buffers, each rounded up to 8 (binder_transaction_data_sg)
	struct q1_hidl_blob blobs[4]; // the hidl_string headers the buffer objects point to
	size_t nblobs;
	int err;
};

static inline void q1p_init(struct q1_parcel *p) { memset(p, 0, sizeof(*p)); }

static inline void q1p_raw(struct q1_parcel *p, const void *d, size_t n)
{
	size_t pad = (n + 3) & ~(size_t)3;
	if (p->len + pad > sizeof(p->data)) {
		p->err = 1;
		return;
	}
	memcpy(p->data + p->len, d, n);
	memset(p->data + p->len + n, 0, pad - n);
	p->len += pad;
}

// Parcel::writeInterfaceToken / writeCString
static inline void q1p_cstr(struct q1_parcel *p, const char *s) { q1p_raw(p, s, strlen(s) + 1); }

// writeBuffer (no parent) or writeEmbeddedBuffer (parent index, offset of the pointer in the parent); returns the
// object's index, or -1
static inline int q1p_buf(struct q1_parcel *p, const void *buf, uint64_t len, int parent, uint64_t parent_off)
{
	if (p->noffs >= Q1_MAX_OBJS) {
		p->err = 1;
		return -1;
	}
	struct q1_buf_obj o;
	memset(&o, 0, sizeof(o));
	o.type = Q1_TYPE_PTR;
	o.buffer = (uint64_t)(uintptr_t)buf;
	o.length = len;
	if (parent >= 0) {
		o.flags = Q1_BUF_HAS_PARENT;
		o.parent = (uint64_t)parent;
		o.parent_offset = parent_off;
	}
	p->offs[p->noffs] = p->len;
	q1p_raw(p, &o, sizeof(o));
	if (p->err)
		return -1;
	p->sg_size += (len + 7) & ~(uint64_t)7;
	return (int)p->noffs++;
}

// a hidl_string argument: its header, then its characters (with the NUL) as the header's child
static inline void q1p_hidl_string(struct q1_parcel *p, const char *s)
{
	if (p->nblobs >= sizeof(p->blobs) / sizeof(p->blobs[0])) {
		p->err = 1;
		return;
	}
	struct q1_hidl_blob *b = &p->blobs[p->nblobs++];
	memset(b, 0, sizeof(*b));
	b->ptr = (uint64_t)(uintptr_t)s;
	b->size = (uint32_t)strlen(s);
	int i = q1p_buf(p, b, sizeof(*b), -1, 0);
	if (i >= 0)
		q1p_buf(p, s, b->size + 1, i, offsetof(struct q1_hidl_blob, ptr));
}

// ---- replies ----
struct q1_reply {
	const uint8_t *data;
	size_t len;
	const uint64_t *offs; // object offsets, from the kernel
	size_t noffs;
	size_t pos; // read position in data
};

// the exception code at the start of every reply (0 = none); -1 if the reply is too short
static inline int32_t q1r_status(struct q1_reply *r)
{
	int32_t v;
	if (r->pos + 4 > r->len)
		return -1;
	memcpy(&v, r->data + r->pos, 4);
	r->pos += 4;
	return v;
}

static inline int q1r_u32(struct q1_reply *r, uint32_t *v)
{
	if (r->pos + 4 > r->len)
		return 0;
	memcpy(v, r->data + r->pos, 4);
	r->pos += 4;
	return 1;
}

// the index of the object at the read position, or -1 if no object starts there
static inline int q1r_obj_index(const struct q1_reply *r)
{
	for (size_t i = 0; i < r->noffs; i++)
		if (r->offs[i] == r->pos)
			return (int)i;
	return -1;
}

// a binder result: 1 with its handle, 0 for a null binder, -1 if malformed
static inline int q1r_handle(struct q1_reply *r, uint32_t *handle)
{
	struct q1_flat_obj o;
	if (q1r_obj_index(r) < 0 || r->pos + sizeof(o) > r->len)
		return -1;
	memcpy(&o, r->data + r->pos, sizeof(o));
	r->pos += sizeof(o);
	if (o.type == Q1_TYPE_HANDLE) {
		*handle = (uint32_t)o.binder;
		return 1;
	}
	if (o.type == Q1_TYPE_BINDER && o.binder == 0)
		return 0;
	return -1;
}

static inline int q1r_buf(struct q1_reply *r, struct q1_buf_obj *o, int *index)
{
	*index = q1r_obj_index(r);
	if (*index < 0 || r->pos + sizeof(*o) > r->len)
		return 0;
	memcpy(o, r->data + r->pos, sizeof(*o));
	if (o->type != Q1_TYPE_PTR)
		return 0;
	r->pos += sizeof(*o);
	return 1;
}

// a hidl_vec<T> result (T of elem_size bytes, with no pointers inside): the number of elements, *elems pointing to
// them (in the reply's buffer), or -1 if malformed
static inline long q1r_hidl_vec(struct q1_reply *r, size_t elem_size, const uint8_t **elems)
{
	struct q1_buf_obj top, child;
	int ti, ci;
	struct q1_hidl_blob vec;
	*elems = NULL;
	if (!q1r_buf(r, &top, &ti) || top.length != sizeof(vec) || (top.flags & Q1_BUF_HAS_PARENT))
		return -1;
	if (!top.buffer)
		return -1;
	memcpy(&vec, (const void *)(uintptr_t)top.buffer, sizeof(vec));
	// an empty vector has no elements buffer: the HAL's reply to a scan with nothing in pairing mode is the header
	// alone (2026-12-18)
	if (vec.size == 0)
		return 0;
	if (!q1r_buf(r, &child, &ci) || !(child.flags & Q1_BUF_HAS_PARENT) || child.parent != (uint64_t)ti ||
	    child.parent_offset != offsetof(struct q1_hidl_blob, ptr))
		return -1;
	if (child.length != (uint64_t)vec.size * elem_size || !child.buffer)
		return -1;
	*elems = (const uint8_t *)(uintptr_t)child.buffer;
	return (long)vec.size;
}

#endif
