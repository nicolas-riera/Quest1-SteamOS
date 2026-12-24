// quest1_spect_client.h: the encoder's side of quest1_spect_proto.h: Monado's pictures of what the headset shows, in buffers the
// video encoder reads itself (quest1_v4l2.c). Used by Steam's thread that encodes. No V4L2 in here: test_spect_client.c runs it against
// Monado's side (quest1_spect_pool.h) over a socket pair.
//
// Of the pictures that came, the newest is encoded and the others go back at once. The one encoded last is kept until a newer one is there:
// Steam asks for more frames than there are pictures, and is made to wait for the next one. If none comes in time, that one is encoded again.
#pragma once

#include "quest1_spect_proto.h"

#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

struct q1_spect {
	int sock;     // -1: not connected (any more)
	uint32_t n;   // the buffers Monado gave: the encoder has them registered, whatever became of the connection
	int cur;      // the newest picture's buffer, -1 none
	bool shown;   // ... was encoded already
	bool in_enc[SPECT_POOL];
	uint64_t came_ns; // when it came
	int (*wait)(struct pollfd *, unsigned long, int); // poll(): not the library's own hook
};

static inline void q1_spect_init(struct q1_spect *s, int (*wait)(struct pollfd *, unsigned long, int))
{
	memset(s, 0, sizeof(*s));
	s->sock = s->cur = -1;
	s->wait = wait;
}

static inline void q1_spect_leave(struct q1_spect *s)
{
	if (s->sock >= 0)
		close(s->sock);
	s->sock = -1;
}

// `sock`, connected: asks for the buffers. True: fds has s->n of them, the caller's to close.
static inline bool q1_spect_ask(struct q1_spect *s, int sock, uint32_t w, uint32_t h, uint32_t stride, uint32_t uv_row, uint32_t bytes,
                                int fds[SPECT_POOL], int timeout_ms)
{
	struct spect_msg m = {.magic = SPECT_MAGIC3, .type = SPECT_HELLO, .width = w, .height = h, .stride = stride, .uv_row = uv_row,
	                      .bytes = bytes};
	union {
		struct cmsghdr h;
		char b[CMSG_SPACE(SPECT_POOL * sizeof(int))];
	} c;
	struct iovec io = {&m, sizeof(m)};
	struct msghdr mh = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = &c, .msg_controllen = sizeof(c)};
	struct pollfd p = {.fd = sock, .events = POLLIN};
	s->sock = sock;
	if (send(sock, &m, sizeof(m), MSG_NOSIGNAL) != (ssize_t)sizeof(m) || s->wait(&p, 1, timeout_ms) <= 0 ||
	    recvmsg(sock, &mh, MSG_CMSG_CLOEXEC | MSG_DONTWAIT) != (ssize_t)sizeof(m)) {
		q1_spect_leave(s);
		return false;
	}
	const struct cmsghdr *ch = CMSG_FIRSTHDR(&mh);
	uint32_t got = 0;
	if (ch && ch->cmsg_level == SOL_SOCKET && ch->cmsg_type == SCM_RIGHTS)
		got = (uint32_t)((ch->cmsg_len - CMSG_LEN(0)) / sizeof(int));
	memcpy(fds, got ? (const void *)CMSG_DATA(ch) : (const void *)fds, got * sizeof(int));
	if (m.magic != SPECT_MAGIC3 || m.type != SPECT_BUFFERS || m.count != SPECT_POOL || got != SPECT_POOL) {
		for (uint32_t k = 0; k < got; k++)
			close(fds[k]);
		q1_spect_leave(s);
		return false;
	}
	s->n = got;
	return true;
}

static inline bool q1_spect_connect(struct q1_spect *s, uint32_t w, uint32_t h, uint32_t stride, uint32_t uv_row, uint32_t bytes,
                                    int fds[SPECT_POOL], int timeout_ms)
{
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	strncpy(a.sun_path, SPECT_SOCKET, sizeof(a.sun_path) - 1);
	int sock = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (sock < 0)
		return false;
	if (connect(sock, (struct sockaddr *)&a, sizeof(a)) != 0) {
		close(sock);
		return false;
	}
	return q1_spect_ask(s, sock, w, h, stride, uv_row, bytes, fds, timeout_ms);
}

static inline void q1_spect_give_back(struct q1_spect *s, int k)
{
	struct spect_msg m = {.magic = SPECT_MAGIC3, .type = SPECT_FREE, .index = (uint32_t)k};
	if (s->sock >= 0 && send(s->sock, &m, sizeof(m), MSG_NOSIGNAL | MSG_DONTWAIT) != (ssize_t)sizeof(m))
		q1_spect_leave(s); // (Monado gone: the pictures that are here are the last)
}

// The pictures that came. False: none new.
static inline bool q1_spect_drain(struct q1_spect *s, uint64_t now_ns)
{
	bool any = false;
	for (struct spect_msg m; s->sock >= 0;) {
		ssize_t n = recv(s->sock, &m, sizeof(m), MSG_DONTWAIT);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			break;
		if (n != (ssize_t)sizeof(m) || m.magic != SPECT_MAGIC3 || m.type != SPECT_PICTURE || m.index >= s->n) {
			q1_spect_leave(s);
			break;
		}
		const int old = s->cur;
		s->cur = (int)m.index;
		s->shown = false;
		s->came_ns = now_ns;
		any = true;
		if (old >= 0 && !s->in_enc[old]) // (else once the encoder is done with it)
			q1_spect_give_back(s, old);
	}
	return any;
}

// The buffer to encode now: a picture not encoded yet, waited for at most wait_ms; else the last one again, while it is not older than
// stale_ns. -1: none. q1_spect_queued comes next.
static inline int q1_spect_take(struct q1_spect *s, uint64_t (*clock_ns)(void), int wait_ms, uint64_t stale_ns)
{
	const uint64_t end = clock_ns() + (uint64_t)wait_ms * 1000000u;
	for (;;) {
		uint64_t now = clock_ns();
		q1_spect_drain(s, now);
		if (s->cur >= 0 && !s->shown)
			return s->cur;
		if (s->sock < 0 || now >= end)
			break;
		struct pollfd p = {.fd = s->sock, .events = POLLIN};
		s->wait(&p, 1, (int)((end - now + 999999u) / 1000000u));
	}
	return s->cur >= 0 && !s->in_enc[s->cur] && clock_ns() - s->came_ns <= stale_ns ? s->cur : -1;
}

static inline void q1_spect_queued(struct q1_spect *s, int k)
{
	s->in_enc[k] = true;
	s->shown |= k == s->cur;
}

// The encoder is done with buffer k.
static inline void q1_spect_done(struct q1_spect *s, int k)
{
	if (!s->in_enc[k])
		return;
	s->in_enc[k] = false;
	if (k != s->cur)
		q1_spect_give_back(s, k);
}
