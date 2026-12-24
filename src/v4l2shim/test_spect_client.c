// test_spect_client.c: the spectator's pictures from Monado's side (quest1_spect_pool.h) to the encoder's (quest1_spect_client.h) over a
// socket pair. Exits 0 when every check passes. Built and run by tests/test_native.py.
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>

#include "quest1_spect_client.h"

#include "../monado/src/xrt/compositor/main/quest1_spect_pool.h"

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			fails++; \
		} \
	} while (0)

#define MS 1000000ull
static uint64_t clock_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static int wait_poll(struct pollfd *p, unsigned long n, int ms) { return poll(p, n, ms); }

static int open_fds(void)
{
	int n = 0;
	for (int fd = 0; fd < 256; fd++)
		n += fcntl(fd, F_GETFD) >= 0;
	return n;
}

struct pair {
	struct spect_pool m;
	struct q1_spect c;
	int sock[2], fds[SPECT_POOL], got[SPECT_POOL];
	bool refuse;
};

static void *serve(void *arg)
{
	struct pair *p = arg;
	struct pollfd f = {.fd = p->m.sock, .events = POLLIN};
	poll(&f, 1, 2000);
	enum spect_pool_event e = spect_pool_read(&p->m);
	const bool ok = e == SPECT_POOL_HELLO && spect_shape_ok(&p->m.shape, 1280, 720) && !p->refuse;
	spect_pool_give(&p->m, ok ? p->fds : NULL);
	return NULL;
}

static bool begin(struct pair *p, uint32_t w, uint32_t bytes)
{
	socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, p->sock);
	spect_pool_init(&p->m);
	p->m.sock = p->sock[0];
	q1_spect_init(&p->c, wait_poll);
	for (int k = 0; k < SPECT_POOL; k++) {
		p->fds[k] = memfd_create("b", MFD_CLOEXEC);
		CHECK(ftruncate(p->fds[k], 100 + k) == 0);
	}
	pthread_t t;
	pthread_create(&t, NULL, serve, p);
	bool ok = q1_spect_ask(&p->c, p->sock[1], w, 720, w, 736, bytes, p->got, 2000);
	pthread_join(t, NULL);
	return ok;
}

static void end(struct pair *p)
{
	for (uint32_t k = 0; k < SPECT_POOL; k++) {
		close(p->fds[k]);
		if (k < p->c.n)
			close(p->got[k]);
	}
	q1_spect_leave(&p->c);
	spect_pool_drop(&p->m);
}

static int made(struct pair *p)
{
	int k = spect_pool_take(&p->m);
	if (k >= 0)
		CHECK(spect_pool_done(&p->m, k, true));
	return k;
}

static int take(struct pair *p, int ms) { return q1_spect_take(&p->c, clock_ns, ms, 500 * MS); }

static void *made_later(void *arg)
{
	usleep(15000);
	made(arg);
	return NULL;
}

int main(void)
{
	const int before = open_fds();
	struct pair *p = calloc(1, sizeof(*p));
	const uint32_t bytes = 1280 * (736 + 368) + 65536;

	// the buffers come over, in order
	CHECK(begin(p, 1280, bytes) && p->c.n == SPECT_POOL);
	for (int k = 0; k < SPECT_POOL; k++) {
		struct stat st = {0};
		CHECK(fstat(p->got[k], &st) == 0 && st.st_size == 100 + k);
	}
	// nothing yet: waited for, not found
	uint64_t t0 = clock_ns();
	CHECK(take(p, 20) == -1 && clock_ns() - t0 >= 19 * MS);
	// one picture: encoded once; the next frame Steam asks for waits, then has the same again
	int a = made(p);
	CHECK(take(p, 20) == a);
	q1_spect_queued(&p->c, a);
	t0 = clock_ns();
	CHECK(take(p, 20) == -1); // (the encoder still has it: not queued twice)
	q1_spect_done(&p->c, a);
	CHECK(take(p, 20) == a && clock_ns() - t0 >= 38 * MS);
	q1_spect_queued(&p->c, a);
	q1_spect_done(&p->c, a);
	// one that comes during the wait is taken at once
	pthread_t t;
	pthread_create(&t, NULL, made_later, p);
	t0 = clock_ns();
	int b = take(p, 1000);
	CHECK(b >= 0 && b != a && clock_ns() - t0 < 500 * MS);
	pthread_join(t, NULL);
	q1_spect_queued(&p->c, b);
	// the last one is Monado's again
	CHECK(spect_pool_read(&p->m) == SPECT_POOL_NOTHING && p->m.owner[a] == SPECT_OURS && p->m.owner[b] == SPECT_THEIRS);
	// while the encoder has b: the client holds what it cannot take yet, and Monado never gets b to draw into
	for (int i = 0; i < SPECT_POOL - 1; i++) {
		int k = made(p);
		CHECK(k >= 0 && k != b);
	}
	CHECK(made(p) == -1); // nobody takes them: none is made
	int c = take(p, 20); // the newest of three; the others go back at once
	CHECK(c >= 0 && c != b);
	CHECK(spect_pool_read(&p->m) == SPECT_POOL_NOTHING);
	int ours = 0;
	for (int k = 0; k < SPECT_POOL; k++)
		ours += p->m.owner[k] == SPECT_OURS;
	CHECK(ours == 2 && p->m.owner[b] == SPECT_THEIRS && p->m.owner[c] == SPECT_THEIRS);
	q1_spect_done(&p->c, b);
	CHECK(spect_pool_read(&p->m) == SPECT_POOL_NOTHING && p->m.owner[b] == SPECT_OURS);
	// an old picture is not shown for ever
	q1_spect_queued(&p->c, c);
	q1_spect_done(&p->c, c);
	CHECK(q1_spect_take(&p->c, clock_ns, 5, 0) == -1);
	// a pass that failed: the buffer stays Monado's
	int k = spect_pool_take(&p->m);
	CHECK(!spect_pool_done(&p->m, k, false) && p->m.owner[k] == SPECT_OURS);

	// many of them at any pace: no buffer is ever on both sides
	srand(1);
	for (int i = 0, enc = -1; i < 20000; i++) {
		if (rand() % 2)
			made(p);
		if (enc >= 0 && rand() % 2) {
			q1_spect_done(&p->c, enc);
			enc = -1;
		}
		if (enc < 0 && rand() % 2 && (enc = take(p, 0)) >= 0)
			q1_spect_queued(&p->c, enc);
		if (spect_pool_read(&p->m) != SPECT_POOL_NOTHING || (enc >= 0 && p->m.owner[enc] != SPECT_THEIRS) ||
		    (p->c.cur >= 0 && p->m.owner[p->c.cur] != SPECT_THEIRS)) {
			CHECK(!"a buffer on both sides");
			break;
		}
	}
	// Monado goes: the client keeps its last picture for a while, waits for none
	made(p);
	spect_pool_drop(&p->m);
	k = take(p, 1000);
	CHECK(k >= 0 && p->c.n == SPECT_POOL);
	q1_spect_queued(&p->c, k);
	q1_spect_done(&p->c, k);
	t0 = clock_ns();
	CHECK(take(p, 1000) == k && p->c.sock < 0 && clock_ns() - t0 < 500 * MS);
	end(p);

	// a shape Monado does not draw, buffers it could not make, the client gone
	CHECK(!begin(p, 1920, bytes) && p->c.n == 0 && p->c.sock < 0);
	end(p);
	CHECK(!begin(p, 1280, 1280 * 1000) && p->c.n == 0);
	end(p);
	p->refuse = true;
	CHECK(!begin(p, 1280, bytes) && p->c.n == 0);
	end(p);
	p->refuse = false;
	CHECK(begin(p, 1280, bytes));
	q1_spect_leave(&p->c);
	CHECK(spect_pool_read(&p->m) == SPECT_POOL_GONE);
	end(p);
	// a client that gives back what it has not got
	CHECK(begin(p, 1280, bytes));
	q1_spect_give_back(&p->c, 2);
	CHECK(spect_pool_read(&p->m) == SPECT_POOL_GONE);
	end(p);
	CHECK(open_fds() == before);
	free(p);
	printf("spectator's pictures, Monado to the encoder: %s\n", fails ? "FAILED" : "ok");
	return fails != 0;
}
