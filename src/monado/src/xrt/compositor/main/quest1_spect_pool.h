// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief Monado's side of quest1_spect_proto.h: whose each buffer is, and the packets. The buffers themselves are the caller's
 * (comp_window_mdp_spect.c). For one thread. src/v4l2shim/test_spect_client.c runs it against the encoder's side.
 */
#pragma once

#include "quest1_spect_proto.h"

#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum spect_owner
{
	SPECT_OURS = 0, //!< may be drawn into
	SPECT_DRAWN,    //!< the GPU writes it
	SPECT_THEIRS,   //!< the encoder's, until it says SPECT_FREE
};

struct spect_pool
{
	int sock; //!< the client's, -1: none
	bool given; //!< it has the buffers
	struct spect_msg shape; //!< its SPECT_HELLO
	uint8_t owner[SPECT_POOL];
};

static inline void
spect_pool_init(struct spect_pool *p)
{
	memset(p, 0, sizeof(*p));
	p->sock = -1;
}

//! The client goes, and what it held is nobody's.
static inline void
spect_pool_drop(struct spect_pool *p)
{
	if (p->sock >= 0) {
		close(p->sock);
	}
	spect_pool_init(p);
}

//! A frame we can draw: the pass writes 320 pixels of four bytes a row, luma and then chroma (quest1_spect_gpu.h)
static inline bool
spect_shape_ok(const struct spect_msg *m, uint32_t width, uint32_t height)
{
	return m->magic == SPECT_MAGIC3 && m->width == width && m->height == height && m->stride == width && m->uv_row >= height &&
	       m->uv_row <= 2 * height && m->bytes >= m->stride * (m->uv_row + height / 2) && m->bytes <= 4 * width * height;
}

enum spect_pool_event
{
	SPECT_POOL_NOTHING = 0,
	SPECT_POOL_HELLO, //!< `shape` is new: spect_pool_give next
	SPECT_POOL_GONE,  //!< the client left, or said something else than the protocol: spect_pool_drop next
};

//! Everything the client has said, without waiting.
static inline enum spect_pool_event
spect_pool_read(struct spect_pool *p)
{
	for (;;) {
		struct spect_msg m;
		const ssize_t n = p->sock < 0 ? -1 : recv(p->sock, &m, sizeof(m), MSG_DONTWAIT);
		if (n < 0) {
			return p->sock < 0 || !(errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? SPECT_POOL_GONE : SPECT_POOL_NOTHING;
		}
		if (n != (ssize_t)sizeof(m) || m.magic != SPECT_MAGIC3) {
			return SPECT_POOL_GONE;
		}
		if (m.type == SPECT_HELLO && !p->given) {
			p->shape = m;
			return SPECT_POOL_HELLO;
		}
		if (m.type != SPECT_FREE || m.index >= SPECT_POOL || p->owner[m.index] != SPECT_THEIRS) {
			return SPECT_POOL_GONE;
		}
		p->owner[m.index] = SPECT_OURS;
	}
}

//! The buffers' descriptors to the client; fds NULL: it gets none.
static inline bool
spect_pool_give(struct spect_pool *p, const int *fds)
{
	struct spect_msg m = p->shape;
	m.type = SPECT_BUFFERS;
	m.count = fds != NULL ? SPECT_POOL : 0;
	union
	{
		struct cmsghdr h;
		char b[CMSG_SPACE(SPECT_POOL * sizeof(int))];
	} c;
	memset(&c, 0, sizeof(c));
	struct iovec io = {&m, sizeof(m)};
	struct msghdr mh = {.msg_iov = &io, .msg_iovlen = 1};
	if (fds != NULL) {
		mh.msg_control = &c;
		mh.msg_controllen = sizeof(c);
		c.h.cmsg_len = CMSG_LEN(SPECT_POOL * sizeof(int));
		c.h.cmsg_level = SOL_SOCKET;
		c.h.cmsg_type = SCM_RIGHTS;
		memcpy(CMSG_DATA(&c.h), fds, SPECT_POOL * sizeof(int));
	}
	p->given = sendmsg(p->sock, &mh, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)sizeof(m) && fds != NULL;
	return p->given;
}

//! A buffer to draw the next picture into (spect_pool_done comes after), or -1: the client has them all, it needs no more yet.
static inline int
spect_pool_take(struct spect_pool *p)
{
	for (int k = 0; p->given && k < SPECT_POOL; k++) {
		if (p->owner[k] == SPECT_OURS) {
			p->owner[k] = SPECT_DRAWN;
			return k;
		}
	}
	return -1;
}

//! The picture in buffer k is finished (`good`), and the client's now.
static inline bool
spect_pool_done(struct spect_pool *p, int k, bool good)
{
	if (p->sock < 0 || p->owner[k] != SPECT_DRAWN) {
		return false; // (the client left meanwhile)
	}
	struct spect_msg m = p->shape;
	m.type = SPECT_PICTURE;
	m.index = (uint32_t)k;
	good = good && send(p->sock, &m, sizeof(m), MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)sizeof(m);
	p->owner[k] = good ? SPECT_THEIRS : SPECT_OURS;
	return good;
}
