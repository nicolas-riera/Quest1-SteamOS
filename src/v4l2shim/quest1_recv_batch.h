// A blocking recvfrom that does not wake its thread for every datagram of a burst (quest1_vrlink.c). Tested by
// test_recv_batch.c.
//
// Steam Link VR's receiving threads (`RXT<address>`, one per link) take one datagram a call. Over the USB cable each of
// the ~5600 a second woke its thread by itself, 7100 context switches a second, on the big cores that draw the picture
// (2026-12-22). Wi-Fi's come in the kernel's own batches already. So when the queue is empty just after a datagram, more
// of the burst is on its way: the thread sleeps RECV_BATCH_NS once before it goes to wait. The first datagram after a
// pause still wakes it at once.
#ifndef QUEST1_RECV_BATCH_H
#define QUEST1_RECV_BATCH_H

#include <errno.h>
#include <stdint.h>
#include <sys/socket.h>
#include <time.h>

#define RECV_BATCH_NS 250000
#define RECV_BURST_NS 1000000 // a datagram this recent: the burst goes on

typedef ssize_t (*recvfrom_fn)(int, void *, size_t, int, struct sockaddr *, socklen_t *);

static inline uint64_t recv_batch_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

//! real(...), with *last (this thread's: when its last datagram came) kept up to date.
static inline ssize_t recv_batched(recvfrom_fn real, uint64_t *last, int fd, void *buf, size_t len, int flags,
                                   struct sockaddr *from, socklen_t *fl)
{
	if (flags & MSG_DONTWAIT)
		return real(fd, buf, len, flags, from, fl);
	ssize_t n = real(fd, buf, len, flags | MSG_DONTWAIT, from, fl);
	if (n < 0 && errno == EAGAIN && recv_batch_now() - *last < RECV_BURST_NS) {
		const struct timespec t = {0, RECV_BATCH_NS};
		nanosleep(&t, NULL);
		n = real(fd, buf, len, flags | MSG_DONTWAIT, from, fl);
	}
	if (n < 0 && errno == EAGAIN)
		n = real(fd, buf, len, flags, from, fl); // as asked: until one comes, or the socket's own time limit
	if (n >= 0)
		*last = recv_batch_now();
	return n;
}

#endif
