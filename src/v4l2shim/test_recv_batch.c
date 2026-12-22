// quest1_recv_batch.h: the same datagrams in the same order, with fewer waits. Exits 0 when every check passes.
#include "quest1_recv_batch.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int failed, waits;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static ssize_t counted(int fd, void *b, size_t n, int flags, struct sockaddr *a, socklen_t *l)
{
	waits += !(flags & MSG_DONTWAIT);
	return recvfrom(fd, b, n, flags, a, l);
}

static void *burst(void *arg)
{
	const int fd = *(int *)arg;
	for (int i = 0; i < 200; i++) {
		if (send(fd, &i, sizeof(i), 0) != sizeof(i))
			return "send";
		struct timespec t = {0, 40000};
		nanosleep(&t, NULL);
	}
	return NULL;
}

int main(void)
{
	int s[2], v = 7;
	uint64_t last = 0;
	CHECK(socketpair(AF_UNIX, SOCK_DGRAM, 0, s) == 0);

	// nothing there: a call that must not wait does not, one with a time limit keeps it
	CHECK(recv_batched(counted, &last, s[0], &v, sizeof(v), MSG_DONTWAIT, NULL, NULL) < 0 && errno == EAGAIN);
	struct timeval limit = {0, 30000};
	setsockopt(s[0], SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
	uint64_t t0 = recv_batch_now();
	CHECK(recv_batched(counted, &last, s[0], &v, sizeof(v), 0, NULL, NULL) < 0 && errno == EAGAIN);
	CHECK(recv_batch_now() - t0 > 25000000 && last == 0);
	limit.tv_usec = 0, limit.tv_sec = 5;
	setsockopt(s[0], SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));

	// an empty datagram is one
	CHECK(send(s[1], "", 0, 0) == 0 && recv_batched(counted, &last, s[0], &v, sizeof(v), 0, NULL, NULL) == 0 && last > 0);

	// a burst: all of it, in order, most of it without a wait
	pthread_t th;
	void *err = NULL;
	waits = 0;
	CHECK(pthread_create(&th, NULL, burst, &s[1]) == 0);
	for (int i = 0; i < 200; i++)
		CHECK(recv_batched(counted, &last, s[0], &v, sizeof(v), 0, NULL, NULL) == sizeof(v) && v == i);
	pthread_join(th, &err);
	CHECK(!err);
	CHECK(waits < 100);
	if (!failed)
		printf("ok: 200 datagrams, %d waits\n", waits);
	return failed;
}
