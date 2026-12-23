// SPDX-License-Identifier: MIT
/*
 * The hands' samples announced instead of looked for (2026-12-23, docs/hand-tracking.md "Woken by each sample"): two
 * counters in a small file on the tmpfs, each a futex. trackingservice's engine library (q1engines.c) counts each hand
 * result once trackingservice has it, q1handsd waits on that; q1handsd counts each new sample it has published in
 * q1hands_shm.h, driver_quest1 waits on that. Before, q1handsd and the driver each looked 90 times a second: ~11 ms of a
 * sample's age.
 *
 * Every wait has an end time, whatever the writer does, and a counter whose writer is gone simply stops: the readers are
 * then back to looking at their own rate. The file is kept across restarts of q1handsd (never truncated), so the maps of
 * the others stay good. Plain C, the same for bionic and glibc: no errno, which glibc's header takes from a function that
 * bionic lacks (trackingservice would not start: tests/test_bionic_symbols.py).
 */
#pragma once

#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define Q1HANDS_WAKE_PATH "/run/q1track/hands-wake"
#define Q1HANDS_WAKE_SIZE 64

struct q1hands_wake {
	uint32_t results; /* written by trackingservice (uid 1000): +1 per hand result */
	uint32_t samples; /* written by q1handsd: +1 per new sample published */
};

static inline int64_t q1hands_wake_now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* The file mapped, or NULL (not made yet: try again later) */
static inline struct q1hands_wake *q1hands_wake_map(const char *path, int write)
{
	const int fd = open(path, (write ? O_RDWR : O_RDONLY) | O_CLOEXEC);
	if (fd < 0)
		return NULL;
	struct stat st;
	void *m = MAP_FAILED;
	if (fstat(fd, &st) == 0 && st.st_size >= Q1HANDS_WAKE_SIZE)
		m = mmap(NULL, Q1HANDS_WAKE_SIZE, write ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	return m == MAP_FAILED ? NULL : (struct q1hands_wake *)m;
}

/* q1handsd (root) makes it, for uid 1000 to write and everyone to read */
static inline struct q1hands_wake *q1hands_wake_make(const char *path)
{
	const int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0)
		return NULL;
	int ok = fchmod(fd, 0644) == 0 && ftruncate(fd, Q1HANDS_WAKE_SIZE) == 0;
	if (geteuid() == 0)
		ok = fchown(fd, 1000, 1000) == 0 && ok;
	close(fd);
	return ok ? q1hands_wake_map(path, 1) : NULL;
}

static inline void q1hands_wake_signal(uint32_t *count)
{
	__atomic_add_fetch(count, 1, __ATOMIC_RELEASE);
	syscall(SYS_futex, count, 1 /* FUTEX_WAKE */, 0x7fffffff, NULL, NULL, 0);
}

/* Until the count is not `seen` any more or the time is `until` (CLOCK_MONOTONIC ns): whether it changed */
static inline int q1hands_wake_wait(const uint32_t *count, uint32_t seen, int64_t until)
{
	for (;;) {
		if (__atomic_load_n(count, __ATOMIC_ACQUIRE) != seen)
			return 1;
		const int64_t now = q1hands_wake_now(), left = until - now;
		if (left <= 0)
			return 0;
		struct timespec ts;
		ts.tv_sec = left / 1000000000;
		ts.tv_nsec = left % 1000000000;
		if (syscall(SYS_futex, count, 0 /* FUTEX_WAIT */, seen, &ts, NULL, 0) != 0 &&
		    __atomic_load_n(count, __ATOMIC_ACQUIRE) == seen && q1hands_wake_now() < until) {
			/* neither changed nor timed out: a signal, or no futex here. Never a busy loop */
			ts.tv_sec = 0;
			ts.tv_nsec = left < 1000000 ? left : 1000000;
			nanosleep(&ts, NULL);
		}
	}
}

/* How long q1handsd waits at most: while the results announce new samples, 40 ms (a controller's press and the driver's
 * mode request are seen by then); else, with Meta's own engine or none, its own rate. */
#define Q1HANDS_WAKE_IDLE_NS 40000000LL
#define Q1HANDS_WAKE_LIVE_NS 300000000LL
static inline int64_t q1hands_wake_period(int64_t now, int64_t announced, int64_t own_period)
{
	return announced && now - announced < Q1HANDS_WAKE_LIVE_NS ? Q1HANDS_WAKE_IDLE_NS : own_period;
}
