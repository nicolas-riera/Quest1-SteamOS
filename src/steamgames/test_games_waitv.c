// test_games_waitv.c: quest1_games_waitv.h: processes that give and take from shared semaphores as Wine's fsync does. Nothing may be lost,
// and nobody may be left asleep. Exits 0 when every check passes. Built and run by tests/test_native.py, on Linux.
#define _GNU_SOURCE
#define WAITV_TEST // ours, also on a kernel that has the call
#include "quest1_games_waitv.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>

#define SEMAPHORES 24
#define GIVES 100000
#define ROUNDS 20000

struct page {
	struct {
		_Alignas(16) _Atomic int count; // as far from each other as Wine's
	} s[SEMAPHORES], ping[8];
	_Atomic long taken;
	_Atomic int done;
};
static struct page *page;

static void give(_Atomic int *s)
{
	atomic_fetch_add(s, 1);
	waitv_syscall(SYS_futex, (long)s, WAITV_WAKE, 1, 0, 0, 0);
}

//! One from any of them; false after `ms`
static bool take(_Atomic int **of, unsigned n, long ms)
{
	struct timespec end;
	clock_gettime(CLOCK_MONOTONIC, &end);
	end.tv_sec += ms / 1000;
	for (;;) {
		struct waitv_one w[8];
		for (unsigned i = 0; i < n; i++) {
			int v = atomic_load(of[i]);
			while (v > 0)
				if (atomic_compare_exchange_strong(of[i], &v, v - 1))
					return true;
			w[i] = (struct waitv_one){0, (uintptr_t)of[i], 2, 0};
		}
		if (waitv_syscall(WAITV_CALL, (long)w, n, 0, (long)&end, CLOCK_MONOTONIC, 0) < 0 && errno == ETIMEDOUT)
			return false;
	}
}

static void *taker(void *arg)
{
	const unsigned me = (unsigned)(uintptr_t)arg;
	uint64_t x = (me + 1) * 0x9E3779B97F4A7C15ull;
	for (;;) {
		_Atomic int *of[8];
		unsigned n = 0;
		x = x * 6364136223846793005ull + 1442695040888963407ull;
		for (unsigned i = 0; i < 1 + (x >> 33) % 5; i++)
			of[n++] = &page->s[((x >> 40) + i * 5) % SEMAPHORES].count;
		of[n++] = &page->s[me * 2].count; // two of its own, so that every semaphore always has a taker
		of[n++] = &page->s[me * 2 + 1].count;
		const bool last = atomic_load(&page->done);
		if (take(of, n, 1000))
			atomic_fetch_add(&page->taken, 1);
		else if (last)
			return NULL;
	}
}

static void *giver(void *arg)
{
	for (unsigned i = 0; i < GIVES / 2; i++)
		give(&page->s[(i * 7 + (unsigned)(uintptr_t)arg) % SEMAPHORES].count);
	return NULL;
}

static void *sleeper(void *arg)
{
	_Atomic int **of = arg;
	return take(of, 2, 5000) ? arg : NULL;
}

//! Two pages with their futexes at the same places: who waits for one page's is woken for those alone, and once.
static const char *needless(void)
{
	struct page *other = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	_Atomic int *of[2] = {&page->ping[0].count, &page->ping[1].count};
	struct waitv_shared *s = waitv_file();
	pthread_t t;
	void *got;
	if (other == MAP_FAILED || pthread_create(&t, NULL, sleeper, of))
		return "no thread";
	unsigned k = WAITV_SLOTS;
	for (int ms = 0; ms < 2000 && k == WAITV_SLOTS; ms++) {
		waitv_raw(SYS_nanosleep, (long)&(struct timespec){0, 1000000}, 0, 0, 0, 0, 0);
		for (unsigned i = 0; i < WAITV_SLOTS; i++)
			if (atomic_load(&s->waiting[waitv_place((uintptr_t)of[1])][i / 64]) >> (i & 63) & 1 && atomic_load(&s->slot[i].process) == waitv_me())
				k = i;
	}
	if (k == WAITV_SLOTS)
		return "nobody waits";
	give(&other->ping[0].count);
	if (atomic_load(&s->slot[k].woken))
		return "woken for another page's";
	give(&page->ping[1].count);
	if (pthread_join(t, &got) || !got)
		return "not woken for its own";
	munmap(other, 4096);
	return NULL;
}

static int wait_for(pid_t *p, int n)
{
	int bad = 0;
	for (int i = 0; i < n; i++) {
		int status;
		bad |= waitpid(p[i], &status, 0) != p[i] || status;
	}
	return bad;
}

int main(void)
{
	page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (page == MAP_FAILED || !waitv_file())
		return 2;
	if (waitv_syscall(WAITV_CALL, 0, 0, 0, 0, 0, 0) != -1 || errno != EINVAL) // Wine's question
		return printf("FAIL: the call is not there\n"), 1;

	const char *wrong = needless();
	if (wrong)
		return printf("FAIL: %s\n", wrong), 1;

	pid_t takers[3], other_giver; // one gives from outside, one beside those that take
	for (unsigned p = 0; p < 3; p++)
		if (!(takers[p] = fork())) {
			pthread_t t[4], g;
			if (!p)
				pthread_create(&g, NULL, giver, (void *)1);
			for (unsigned i = 0; i < 4; i++)
				pthread_create(&t[i], NULL, taker, (void *)(uintptr_t)(p * 4 + i));
			for (unsigned i = 0; i < 4; i++)
				pthread_join(t[i], NULL);
			if (!p)
				pthread_join(g, NULL);
			_exit(0);
		}
	if (!(other_giver = fork())) {
		giver(NULL);
		_exit(0);
	}
	int bad = wait_for(&other_giver, 1);
	for (int ms = 0; ms < 60000 && atomic_load(&page->taken) < GIVES; ms++)
		waitv_raw(SYS_nanosleep, (long)&(struct timespec){0, 1000000}, 0, 0, 0, 0, 0);
	atomic_store(&page->done, 1);
	bad |= wait_for(takers, 3);
	int left = 0;
	for (unsigned i = 0; i < SEMAPHORES; i++)
		left += atomic_load(&page->s[i].count);
	if (bad || left || atomic_load(&page->taken) != GIVES)
		return printf("FAIL: %d given, %ld taken, %d left\n", GIVES, atomic_load(&page->taken), left), 1;

	// to and fro between two processes, waiting for one and for four
	for (unsigned n = 1; n <= 4; n += 3) {
		_Atomic int *there[4], *back[4];
		for (unsigned i = 0; i < 4; i++) {
			there[i] = &page->ping[i].count;
			back[i] = &page->ping[4 + i].count;
		}
		pid_t other = fork();
		if (!other) {
			for (unsigned i = 0; i < ROUNDS; i++) {
				if (!take(there, n, 5000))
					_exit(1);
				give(back[i % n]);
			}
			_exit(0);
		}
		for (unsigned i = 0; i < ROUNDS; i++) {
			give(there[i % n]);
			if (!take(back, n, 5000))
				return printf("FAIL: a wake-up was lost, waiting for %u\n", n), 1;
		}
		if (wait_for(&other, 1))
			return printf("FAIL: the other process\n"), 1;
	}
	printf("ok\n");
	return 0;
}
