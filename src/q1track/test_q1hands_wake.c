// q1hands_wake.h: a waiter is woken by another process, never misses a count, and always ends, its writer dead or not.
#define _GNU_SOURCE
#include "q1hands_wake.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)
#define MS 1000000LL

static void nothing(int s) { (void)s; }

int main(void)
{
	char dir[] = "/tmp/q1wakeXXXXXX", path[64];
	if (!mkdtemp(dir))
		return 1;
	snprintf(path, sizeof(path), "%s/wake", dir);
	CHECK(!q1hands_wake_map(path, 0)); // not made yet
	struct q1hands_wake *w = q1hands_wake_make(path);
	const struct q1hands_wake *r = q1hands_wake_map(path, 0); // read-only, as the driver
	CHECK(w && r);
	if (!w || !r)
		return 1;

	// nobody counts: the wait ends at its time
	int64_t t = q1hands_wake_now();
	CHECK(!q1hands_wake_wait(&r->samples, 0, t + 30 * MS));
	int64_t took = q1hands_wake_now() - t;
	CHECK(took >= 30 * MS && took < 500 * MS);

	// a count made before the wait is not missed
	q1hands_wake_signal(&w->samples);
	t = q1hands_wake_now();
	CHECK(q1hands_wake_wait(&r->samples, 0, t + 5000 * MS));
	CHECK(q1hands_wake_now() - t < 1000 * MS);
	CHECK(r->samples == 1 && r->results == 0);

	// woken by another process, 20 times, then that process dies: each wake long before the end time, then the end time
	const pid_t child = fork();
	if (child == 0) {
		struct q1hands_wake *m = q1hands_wake_map(path, 1);
		for (int i = 0; m && i < 20; i++) {
			usleep(5000);
			q1hands_wake_signal(&m->samples);
		}
		kill(getpid(), SIGKILL);
	}
	uint32_t seen = 1;
	int woken = 0;
	t = q1hands_wake_now();
	while (seen < 21 && q1hands_wake_wait(&r->samples, seen, q1hands_wake_now() + 5000 * MS)) {
		seen = __atomic_load_n(&r->samples, __ATOMIC_ACQUIRE);
		woken++;
	}
	CHECK(seen == 21 && woken > 0);
	CHECK(q1hands_wake_now() - t < 4000 * MS); // woken, not timed out
	waitpid(child, NULL, 0);
	t = q1hands_wake_now();
	CHECK(!q1hands_wake_wait(&r->samples, seen, t + 20 * MS));
	CHECK(q1hands_wake_now() - t < 1000 * MS);

	// made again (q1handsd restarted): the same counters, the old maps still good
	struct q1hands_wake *again = q1hands_wake_make(path);
	CHECK(again && again->samples == 21);
	if (again)
		q1hands_wake_signal(&again->samples);
	CHECK(r->samples == 22);

	// signals do not end the wait early, and do not make it spin
	struct sigaction sa = {.sa_handler = nothing};
	sigaction(SIGALRM, &sa, NULL);
	ualarm(5000, 0);
	t = q1hands_wake_now();
	CHECK(!q1hands_wake_wait(&r->samples, 22, t + 40 * MS));
	CHECK(q1hands_wake_now() - t >= 40 * MS);

	// where a futex cannot work (an address that is not aligned), the wait still sleeps to its end
	static uint32_t odd[2];
	struct timespec c0, c1;
	clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c0);
	t = q1hands_wake_now();
	CHECK(syscall(SYS_futex, (char *)odd + 1, 0, 0, &(struct timespec){0, 1000}, NULL, 0) != 0);
	CHECK(!q1hands_wake_wait((const uint32_t *)((const char *)odd + 1), 0, t + 100 * MS));
	clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c1);
	CHECK((c1.tv_sec - c0.tv_sec) * 1000 * MS + (c1.tv_nsec - c0.tv_nsec) < 30 * MS);

	// q1handsd's longest wait: its own rate unless the results announce samples
	CHECK(q1hands_wake_period(1000 * MS, 0, 11 * MS) == 11 * MS);
	CHECK(q1hands_wake_period(1000 * MS, 900 * MS, 11 * MS) == Q1HANDS_WAKE_IDLE_NS);
	CHECK(q1hands_wake_period(1000 * MS, 600 * MS, 11 * MS) == 11 * MS);

	unlink(path);
	rmdir(dir);
	printf(fails ? "test_q1hands_wake: %d failure(s)\n" : "test_q1hands_wake: ok\n", fails);
	return fails ? 1 : 0;
}
