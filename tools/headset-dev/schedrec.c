// schedrec.c SECONDS OUT NAME...: every 0.1 s, how long each thread of the named processes ran and how long it waited for a CPU, by the kernel's own count
// (/proc/PID/task/TID/schedstat: ns). For what a script cannot follow when the headset is busy: startmon.py's own sampler was held up in just the moments it
// was for (2026-12-25). As root on the headset; its files stay open, so a round of 250 threads is about a millisecond on a small core.
// Build: aarch64-linux-gnu-gcc -std=gnu11 -O2 -static -o schedrec schedrec.c
// OUT: "t MONO_NS", then "s TID RUN_NS WAIT_NS" for each thread whose times moved, "n TID PID PROCESS|THREAD" when one is first seen, "v" + faults, swap in, out
// (pages), MB available, both clusters' and the GPU's MHz.
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MOST 1024
static struct { int tid, fd; unsigned long long run, wait; } th[MOST];
static int n;

static int64_t now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000ll + t.tv_nsec;
}

static int slurp(const char *path, char *b, int size)
{
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	const int r = fd >= 0 ? (int)read(fd, b, size - 1) : -1;
	if (fd >= 0)
		close(fd);
	b[r > 0 ? r : 0] = 0;
	return r;
}

static long key(const char *text, const char *name)
{
	const char *p = strstr(text, name);
	return p ? atol(p + strlen(name)) : 0;
}

//! The threads there are now: those not known are opened
static void scan(FILE *f, char **names, int count)
{
	DIR *proc = opendir("/proc");
	char p[300], comm[64], tc[64];
	for (struct dirent *e; proc && (e = readdir(proc));) {
		if (!isdigit((unsigned char)e->d_name[0]))
			continue;
		snprintf(p, sizeof(p), "/proc/%s/comm", e->d_name);
		if (slurp(p, comm, sizeof(comm)) <= 0)
			continue;
		comm[strcspn(comm, "\n")] = 0;
		int wanted = 0;
		for (int i = 0; i < count && !wanted; i++)
			wanted = !strncmp(comm, names[i], strlen(names[i]));
		if (!wanted)
			continue;
		snprintf(p, sizeof(p), "/proc/%s/task", e->d_name);
		DIR *task = opendir(p);
		for (struct dirent *t; task && (t = readdir(task));) {
			const int tid = atoi(t->d_name);
			int known = tid <= 0;
			for (int i = 0; i < n && !known; i++)
				known = th[i].tid == tid;
			if (known || n == MOST)
				continue;
			snprintf(p, sizeof(p), "/proc/%s/task/%d/comm", e->d_name, tid);
			slurp(p, tc, sizeof(tc));
			tc[strcspn(tc, "\n")] = 0;
			snprintf(p, sizeof(p), "/proc/%s/task/%d/schedstat", e->d_name, tid);
			const int fd = open(p, O_RDONLY | O_CLOEXEC);
			if (fd < 0)
				continue;
			th[n].tid = tid, th[n].fd = fd, th[n].run = th[n].wait = 0;
			n++;
			fprintf(f, "n %d %s %s|%s\n", tid, e->d_name, comm, tc);
		}
		if (task)
			closedir(task);
	}
	if (proc)
		closedir(proc);
}

int main(int c, char **v)
{
	if (c < 4)
		return fprintf(stderr, "schedrec SECONDS OUT NAME...\n"), 2;
	FILE *f = fopen(v[2], "w");
	if (!f)
		return perror(v[2]), 1;
	static char buf[1 << 20];
	setvbuf(f, buf, _IOFBF, sizeof(buf));
	cpu_set_t little; // (the tracking's CPUs: not vrcompositor's)
	CPU_ZERO(&little);
	for (int i = 0; i < 4; i++)
		CPU_SET(i, &little);
	sched_setaffinity(0, sizeof(little), &little);
	sched_setscheduler(0, SCHED_FIFO, &(struct sched_param){.sched_priority = 1});
	const int64_t t0 = now(), end = t0 + atoll(v[1]) * 1000000000ll;
	char b[8192], m[2048];
	for (int64_t k = 0, at = t0; at < end; k++) {
		if (k % 5 == 0)
			scan(f, v + 3, c - 3);
		fprintf(f, "t %lld\n", (long long)now());
		for (int i = 0; i < n; i++) {
			unsigned long long run, wait;
			const int r = th[i].fd >= 0 ? (int)pread(th[i].fd, b, 127, 0) : -1;
			b[r > 0 ? r : 0] = 0;
			if (sscanf(b, "%llu %llu", &run, &wait) != 2) {
				if (th[i].fd >= 0)
					close(th[i].fd);
				th[i].fd = -1; // (it ended)
				continue;
			}
			if (run != th[i].run || wait != th[i].wait)
				fprintf(f, "s %d %llu %llu\n", th[i].tid, run, wait);
			th[i].run = run, th[i].wait = wait;
		}
		slurp("/proc/vmstat", b, sizeof(b));
		slurp("/proc/meminfo", m, sizeof(m));
		char a4[32], a0[32], g[32];
		slurp("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", a0, sizeof(a0));
		slurp("/sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq", a4, sizeof(a4));
		slurp("/sys/class/kgsl/kgsl-3d0/gpuclk", g, sizeof(g));
		fprintf(f, "v %ld %ld %ld %ld %ld %ld %ld\n", key(b, "pgmajfault "), key(b, "pswpin "), key(b, "pswpout "), key(m, "MemAvailable:") / 1024, atol(a0) / 1000,
		        atol(a4) / 1000, atol(g) / 1000000);
		at = t0 + (k + 1) * 100000000ll;
		const struct timespec w = {at / 1000000000, at % 1000000000};
		clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &w, NULL);
	}
	return fclose(f) != 0;
}
