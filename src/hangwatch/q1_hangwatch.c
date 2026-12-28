// SPDX-License-Identifier: MIT
// q1-hangwatch: logs what blocks the headset, into the kernel log (kept across a reboot in pstore's console-ramoops, which an Android
// `adb bugreport` shows as LAST KMSG).
//
// The kernel has neither the hung task detector nor the lockup detector. On 2026-11-08 the headset stopped answering SSH for 35 min while Monado
// and journald kept running, then froze when the panels came on, and nothing in the log said why. Every 5 s this reads /proc and writes to
// /dev/kmsg only when something is wrong:
//   - a user thread in uninterruptible sleep (D) in two samples in a row: its kernel stack (once per thread and minute). Kernel
//     threads are left out, unless three user threads stand still at once (hang_choose);
//   - a real-time thread that used more than 80 % of a CPU over the last interval (a spinning RT thread starves the per-CPU kworkers of its
//     CPU, and anything waiting for them hangs);
//   - a heartbeat once a minute: load, available memory, pages swapped in and out a second.
// And it restarts the headset when its storage is dead: requests that wait, and not one done for HANG_DEAD_S. The storage's driver gives a request
// 30 s, so nothing that still works looks like that. Nobody can do anything then but hold the power button: no program gets a page of a file or
// of the swap any more (worn, 2026-12-27). What was logged is still there after the restart.
//
// It runs SCHED_FIFO 1 (above every normal thread, below the display, tracking and audio threads) with its memory locked, so that it still runs
// when normal threads starve it or the disk stalls. A scan reads about 1100 stat files; in slices, since in one go whatever ran on its CPU
// waited for two to four frames (2026-12-22).
//
// In C since 2026-12-27. As a Python script it held 59 MB of locked memory: mlockall() took glibc's whole locale archive (46 MB) with it, which
// Python maps as it starts, and Python's own 12 MB.
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "q1_hangwatch.h"

#define MOST 2048   // threads that are in D or real time at once (about 90)
#define SLICE 48    // a scan stops for PAUSE_US every SLICE files
#define PAUSE_US 3000
#define READERS 8   // stack readers that are still blocked
#define DISKS 32

static int kmsg = -1;
static struct hang_thread lists[2][MOST];
static const struct hang_thread *earlier[MOST]; // the same thread in the last scan, or NULL
static int still[MOST];
static unsigned char quiet[65536 / 8]; // by process ID: hang_is_quiet

static double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

__attribute__((format(printf, 1, 2))) static void say(const char *fmt, ...)
{
	char line[900] = "<4>q1hang: ";
	const size_t head = strlen(line);
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line + head, sizeof(line) - head - 1, fmt, ap);
	va_end(ap);
	n = n < 0 ? 0 : n > (int)(sizeof(line) - head - 2) ? (int)(sizeof(line) - head - 2) : n;
	line[head + (size_t)n] = '\n';
	if (write(kmsg, line, head + (size_t)n + 1) < 0) {
		// (nowhere to say it)
	}
}

static ssize_t read_file(const char *path, char *buf, size_t size)
{
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		buf[0] = 0;
		return -1;
	}
	size_t got = 0;
	for (ssize_t n; got < size - 1 && (n = read(fd, buf + got, size - 1 - got)) > 0;)
		got += (size_t)n;
	close(fd);
	buf[got] = 0;
	return (ssize_t)got;
}

//! /proc/PID/task/TID/stack takes the task's exec lock: a task blocked in execve on a page from a stalled disk holds it, and a plain read would hang
//! this loop too (2026-11-08). So a child reads it, and is given up after 0.3 s.
static void read_stack(int pid, int tid, char *buf, size_t size)
{
	static pid_t blocked[READERS];
	int slot = -1, pipes[2];
	for (int i = 0; i < READERS; i++) {
		if (blocked[i] > 0 && waitpid(blocked[i], NULL, WNOHANG) != 0)
			blocked[i] = 0;
		if (blocked[i] == 0)
			slot = i;
	}
	snprintf(buf, size, slot < 0 ? "(not read: earlier reads still blocked)" : "(not readable: the task holds its exec lock)");
	if (slot < 0 || pipe2(pipes, O_CLOEXEC) != 0)
		return;
	const pid_t child = fork();
	if (child == 0) {
		char path[64], text[800];
		snprintf(path, sizeof(path), "/proc/%d/task/%d/stack", pid, tid);
		const ssize_t n = read_file(path, text, sizeof(text));
		_exit(n > 0 && write(pipes[1], text, (size_t)n) == n ? 0 : 1);
	}
	close(pipes[1]);
	struct pollfd p = {pipes[0], POLLIN, 0};
	ssize_t n = 0;
	if (child > 0 && poll(&p, 1, 300) > 0)
		n = read(pipes[0], buf, size - 1);
	close(pipes[0]);
	if (n > 0) {
		buf[n] = 0;
		for (char *c = buf; *c; c++)
			if (*c == '\n')
				*c = '|';
	}
	if (child > 0 && waitpid(child, NULL, n > 0 ? 0 : WNOHANG) == 0)
		blocked[slot] = child;
}

//! kernel: also the kernel's threads that are not real time.
static int scan(struct hang_thread *list, int kernel)
{
	static int scans;
	int n = 0, files = 0;
	if (scans++ % (60 / HANG_INTERVAL_S) == 0)
		memset(quiet, 0, sizeof(quiet)); // (an ID may be another process's by now)
	DIR *all = opendir("/proc");
	for (struct dirent *p; all && (p = readdir(all));) {
		if (p->d_name[0] < '1' || p->d_name[0] > '9')
			continue;
		const unsigned pid = (unsigned)atoi(p->d_name);
		if (!kernel && pid < 65536 && quiet[pid / 8] >> pid % 8 & 1)
			continue;
		char path[300], line[1024];
		snprintf(path, sizeof(path), "/proc/%s/task", p->d_name);
		DIR *tasks = opendir(path);
		for (struct dirent *t; tasks && (t = readdir(tasks));) {
			if (t->d_name[0] < '1' || t->d_name[0] > '9')
				continue;
			if (++files % SLICE == 0)
				usleep(PAUSE_US);
			snprintf(path, sizeof(path), "/proc/%.20s/task/%.20s/stat", p->d_name, t->d_name);
			if (read_file(path, line, sizeof(line)) <= 0)
				continue;
			if (!kernel && pid < 65536 && hang_is_quiet(line))
				quiet[pid / 8] |= (unsigned char)(1 << pid % 8);
			else if (n < MOST && hang_parse(line, &list[n])) {
				list[n].pid = (int)pid;
				list[n].tid = atoi(t->d_name);
				n++;
			}
		}
		if (tasks)
			closedir(tasks);
	}
	if (all)
		closedir(all);
	return n;
}

//! For how long the storage has been dead (hang_storage_look); *waiting: the requests that wait.
static double storage(double t, long long *waiting)
{
	static struct hang_storage state = {.done = -1};
	static char disks[DISKS][16];
	static int n = -1;
	if (n < 0) { // (once: they do not come and go)
		n = 0;
		DIR *all = opendir("/sys/block");
		for (struct dirent *d; all && n < DISKS && (d = readdir(all));)
			if (hang_is_disk(d->d_name) && strlen(d->d_name) < sizeof(disks[0]))
				strcpy(disks[n++], d->d_name);
		if (all)
			closedir(all);
	}
	long long done = 0;
	*waiting = 0;
	for (int i = 0; i < n; i++) {
		char path[64], line[512];
		snprintf(path, sizeof(path), "/sys/block/%s/stat", disks[i]);
		if (read_file(path, line, sizeof(line)) > 0)
			hang_disk(line, &done, waiting);
	}
	return hang_storage_look(&state, t, done, *waiting);
}

//! At once, by the kernel: a clean one would wait for the storage.
static void restart(void)
{
	const int fd = open("/proc/sysrq-trigger", O_WRONLY | O_CLOEXEC);
	if (fd < 0 || write(fd, "b", 1) != 1)
		say("the headset can't be restarted");
	if (fd >= 0)
		close(fd);
}

static long value(const char *text, const char *key)
{
	const char *p = strstr(text, key);
	return p ? atol(p + strlen(key)) : 0;
}

static void beat(double t)
{
	static double last;
	static long in, out;
	static char text[16384]; // vmstat
	char load[64];
	if (last > 0 && t - last < HANG_BEAT_S)
		return;
	read_file("/proc/loadavg", load, sizeof(load));
	for (int spaces = 0, i = 0; load[i]; i++)
		if (load[i] == ' ' && ++spaces == 3)
			load[i--] = 0;
	read_file("/proc/meminfo", text, sizeof(text));
	const long available = value(text, "MemAvailable:") / 1024;
	read_file("/proc/vmstat", text, sizeof(text));
	const long now_in = value(text, "\npswpin "), now_out = value(text, "\npswpout ");
	if (last > 0)
		say("load %s, available %ld MB, swap in %.0f out %.0f pages/s", load, available, (double)(now_in - in) / (t - last),
		    (double)(now_out - out) / (t - last));
	else
		say("load %s, available %ld MB", load, available);
	last = t;
	in = now_in;
	out = now_out;
}

int main(void)
{
	mlockall(MCL_CURRENT | MCL_FUTURE);
	const struct sched_param prio = {.sched_priority = 1};
	sched_setscheduler(0, SCHED_FIFO, &prio);
	kmsg = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	if (kmsg < 0)
		return 1;
	const long hz = sysconf(_SC_CLK_TCK);
	int old = 0, had = scan(lists[0], 0);
	double before = now_s();
	long long waiting;
	storage(before, &waiting);
	say("started");
	for (;;) {
		sleep(HANG_INTERVAL_S);
		struct hang_thread *now = lists[!old], *was = lists[old];
		const int n = scan(now, hang_wants_kernel(was, had));
		const double t = now_s(), dt = t - before;
		for (int i = 0; i < n; i++) {
			earlier[i] = NULL;
			for (int k = 0; k < had && !earlier[i]; k++)
				earlier[i] = was[k].tid == now[i].tid ? &was[k] : NULL;
			now[i].reported = earlier[i] ? earlier[i]->reported : 0;
		}
		const int stands = hang_choose(now, earlier, n, t, still);
		if (stands > HANG_STACKS)
			say("%d more threads in D", stands - HANG_STACKS);
		for (int k = 0; k < stands; k++) {
			struct hang_thread *const h = &now[still[k]];
			h->reported = t;
			if (k >= HANG_STACKS)
				continue;
			char path[64], where[64], stack[760];
			snprintf(path, sizeof(path), "/proc/%d/task/%d/wchan", h->pid, h->tid);
			read_file(path, where, sizeof(where));
			read_stack(h->pid, h->tid, stack, sizeof(stack));
			say("D for >%.0f s: %s pid %d tid %d wchan %s: %s", dt, h->comm, h->pid, h->tid, where, stack);
		}
		for (int i = 0; i < n; i++) {
			const struct hang_thread *const p = earlier[i];
			if (!p)
				continue;
			const double share = hang_spins(&now[i], p, dt, hz);
			if (share > 0)
				say("RT thread %s pid %d tid %d (%s %d, cpu %d) ran %.0f %% of a CPU over %.0f s", now[i].comm, now[i].pid, now[i].tid,
				    now[i].policy == 1 ? "FIFO" : "RR", now[i].rt_priority, now[i].cpu, share * 100, dt);
		}
		const double dead = storage(t, &waiting);
		if (dead >= HANG_DEAD_S) {
			say("the storage has done nothing for %.0f s, %lld requests wait: the headset restarts", dead, waiting);
			usleep(500000); // (the log's last lines)
			restart();
		}
		beat(t);
		old = !old;
		had = n;
		before = t;
	}
}
