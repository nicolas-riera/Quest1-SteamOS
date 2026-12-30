// SPDX-License-Identifier: MIT
// q1_hangwatch.h: what q1-hangwatch reads out of a /proc/PID/task/TID/stat line, and when it speaks. No system calls: test_hangwatch.c.
#ifndef Q1_HANGWATCH_H
#define Q1_HANGWATCH_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HANG_INTERVAL_S 5
#define HANG_AGAIN_S 60   // the same thread in D is reported once a minute
#define HANG_BEAT_S 60    // load, memory and swap, once a minute
#define HANG_KERNEL_FROM 3 // user threads that stand still at once: then the kernel's own count too
#define HANG_STACKS 24     // in one go. pstore keeps 128 KB: 150 stacks a minute pushed the start of the hang out of it (2026-12-27)
#define HANG_RT_SHARE 0.8 // of a CPU, by one real-time thread over an interval
#define HANG_DEAD_S 60    // the storage has done nothing for this long with requests waiting: its driver gives a request 30 s

struct hang_thread {
	int tid, pid;
	char comm[20];
	char state; //!< 'D' for a user thread, 'K' for a kernel thread in D: some of them idle in it
	int policy; //!< 1 FIFO, 2 RR
	int rt_priority, cpu;
	unsigned long long ticks;
	double reported; //!< when it was last reported in D, 0: never
};

//! Whether a stat line is a kernel thread's that is not real time: about 450 of the 1100, seldom of use (hang_wants_kernel), so they are read once a minute only.
static inline int hang_is_quiet(const char *line)
{
	const char *p = strrchr(line, ')');
	unsigned long flags = 0;
	for (int field = 3; p && field <= 41; field++) {
		p = strchr(p + 1, ' ');
		if (p && field == 9)
			flags = strtoul(p, NULL, 10);
		if (p && field == 41)
			return (flags & 0x00200000) && atoi(p) != 1 && atoi(p) != 2;
	}
	return 0;
}

//! Fills *t from a stat line; 0 if it is neither in D nor real time (most of the 1100 threads: they are not looked at further), or no such line.
static inline int hang_parse(const char *line, struct hang_thread *t)
{
	const char *open = strchr(line, '('), *close = strrchr(line, ')'); // (the name may hold brackets and spaces itself)
	if (!open || !close || close < open || close[1] != ' ')
		return 0;
	unsigned long flags = 0;
	unsigned long long user = 0, system = 0;
	int field = 3, cpu = 0, prio = 0, policy = 0;
	const char state = close[2];
	for (const char *p = close + 2; p && *p; field++) {
		if (field == 9)
			flags = strtoul(p, NULL, 10);
		else if (field == 14)
			user = strtoull(p, NULL, 10);
		else if (field == 15)
			system = strtoull(p, NULL, 10);
		else if (field == 39)
			cpu = atoi(p);
		else if (field == 40)
			prio = atoi(p);
		else if (field == 41) {
			policy = atoi(p);
			break;
		}
		p = strchr(p, ' ');
		p = p ? p + 1 : NULL;
	}
	if (field != 41)
		return 0;
	t->state = state != 'D' ? 'S' : flags & 0x00200000 ? 'K' : 'D'; // PF_KTHREAD
	if (t->state == 'S' && policy != 1 && policy != 2)
		return 0;
	const size_t n = (size_t)(close - open - 1) < sizeof(t->comm) - 1 ? (size_t)(close - open - 1) : sizeof(t->comm) - 1;
	memcpy(t->comm, open + 1, n);
	t->comm[n] = 0;
	t->policy = policy;
	t->rt_priority = prio;
	t->cpu = cpu;
	t->ticks = user + system;
	t->reported = 0;
	return 1;
}

//! Whether a thread stood still in D now and one interval ago (before: NULL if it was not there).
static inline int hang_stands(const struct hang_thread *now, const struct hang_thread *before, char state)
{
	return before && now->state == state && before->state == state;
}

//! The threads to report, their places in now[] to out[]: in D in both samples, and not within the last minute. Kernel threads come first, and only
//! with HANG_KERNEL_FROM user threads or more: then the one that they all wait for may be among them (2026-12-27: the storage's wake, behind a lock
//! that the GPU's bus vote held; the log had 150 threads that waited for the storage, and not why).
static inline int hang_choose(const struct hang_thread *now, const struct hang_thread *const *before, int n, double t, int *out)
{
	int users = 0, chosen = 0;
	for (int i = 0; i < n; i++)
		users += hang_stands(&now[i], before[i], 'D');
	for (int kernel = users >= HANG_KERNEL_FROM; kernel >= 0; kernel--)
		for (int i = 0; i < n; i++)
			if (hang_stands(&now[i], before[i], kernel ? 'K' : 'D') && (before[i]->reported == 0 || t - before[i]->reported > HANG_AGAIN_S))
				out[chosen++] = i;
	return chosen;
}

//! Whether the next scan is to read the kernel's threads that hang_is_quiet leaves out.
static inline int hang_wants_kernel(const struct hang_thread *now, int n)
{
	int users = 0;
	for (int i = 0; i < n; i++)
		users += now[i].state == 'D';
	return users >= HANG_KERNEL_FROM;
}

//! The share of a CPU that a real-time thread used, if it is to be reported; else 0.
static inline double hang_spins(const struct hang_thread *now, const struct hang_thread *before, double seconds, long hz)
{
	if ((now->policy != 1 && now->policy != 2) || now->ticks < before->ticks || seconds <= 0)
		return 0;
	const double share = (double)(now->ticks - before->ticks) / (double)hz / seconds;
	return share > HANG_RT_SHARE ? share : 0;
}

//! Whether a name in /sys/block is a disk of the storage's (sda...). zram and the loops wait for these.
static inline int hang_is_disk(const char *name)
{
	return !strncmp(name, "sd", 2) && name[2] && strspn(name + 2, "abcdefghijklmnopqrstuvwxyz") == strlen(name + 2);
}

//! Adds what a disk's stat file says: its reads and writes completed, and the requests that wait.
static inline void hang_disk(const char *stat, long long *done, long long *waiting)
{
	long long reads, writes, waits;
	if (sscanf(stat, "%lld %*s %*s %*s %lld %*s %*s %*s %lld", &reads, &writes, &waits) != 3)
		return;
	*done += reads + writes;
	*waiting += waits;
}

struct hang_storage {
	long long done; //!< at the last look at which something had been done
	double since;   //!< when that was
};

//! For how many seconds the disks have done nothing with requests waiting.
static inline double hang_storage_look(struct hang_storage *s, double now, long long done, long long waiting)
{
	if (done != s->done || !waiting) {
		s->done = done;
		s->since = now;
	}
	return now - s->since;
}

#endif
