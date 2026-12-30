// sbtrace: LD_PRELOAD traffic logger for the SyncBoss char devices, to reverse-engineer the
// controller pairing (DM) protocol on the Quest 1 (docs/controllers-native.md, Touch Plus work).
//
// Preloaded into the sensors HAL (vendor.oculus.hardware.sensors@1.0-service). The bionic linker
// only loads preloads from an allowed namespace path (/odm/lib64), so this is shipped by shadowing
// the existing /odm/lib64/libq1wmrhal.so bind source (/data/local/tmp/libq1wmrhal.so): WMR
// controllers are off while it is in place. It records which fds are /dev/syncboss_control0 and
// syncboss0 at open() time, then hex-dumps their read()/write()/ioctl() traffic WHILE the flag file
// exists, so logging is off by default and only on during a deliberate pair attempt. The high-rate
// stream0 fd is deliberately NOT traced, to keep the hot path cheap.
//
//   touch /run/q1sbtrace     # start logging    rm /run/q1sbtrace   # stop
// Log: /run/q1sbtrace.log (hex, one line per transfer, bytes capped). Test-only.
//
// Build (bionic): B=/apex/com.android.runtime/lib64/bionic
//   gcc -std=gnu11 -O2 -shared -fPIC -mno-outline-atomics -nostdlib -fno-stack-protector \
//       -U_FORTIFY_SOURCE -fvisibility=hidden -Wl,-soname,libq1wmrhal.so -Wl,-z,now \
//       -Wl,--allow-shlib-undefined -o libsbtrace.so sbtrace.c $B/libc.so $B/libdl.so
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define EXPORT __attribute__((visibility("default")))

#define FLAG    "/run/q1sbtrace"
#define LOGFILE "/run/q1sbtrace.log"
#define MAXFD 1024
#define CAP 512          /* most bytes dumped per transfer */

enum { K_NONE = 0, K_CTRL, K_MAIN };
static unsigned char kind[MAXFD];

static ssize_t (*real_read)(int, void *, size_t);
static ssize_t (*real_write)(int, const void *, size_t);
static int (*real_open)(const char *, int, ...);
static int (*real_openat)(int, const char *, int, ...);
static int (*real_close)(int);
static int (*real_ioctl)(int, unsigned long, ...);

static void resolve(void)
{
	if (!real_read) real_read = dlsym(RTLD_NEXT, "read");
	if (!real_write) real_write = dlsym(RTLD_NEXT, "write");
	if (!real_open) real_open = dlsym(RTLD_NEXT, "open");
	if (!real_openat) real_openat = dlsym(RTLD_NEXT, "openat");
	if (!real_close) real_close = dlsym(RTLD_NEXT, "close");
	if (!real_ioctl) real_ioctl = dlsym(RTLD_NEXT, "ioctl");
}

static int flag_on(void) { return access(FLAG, F_OK) == 0; }

static unsigned char classify(const char *path)
{
	if (!path) return K_NONE;
	if (strstr(path, "syncboss_control0")) return K_CTRL;
	if (strstr(path, "syncboss_stream0")) return K_NONE; /* not traced (hot path) */
	if (strstr(path, "syncboss0")) return K_MAIN;
	return K_NONE;
}

/* cheap gate: array lookup only, no syscall */
static int tracked(int fd)
{
	if (fd < 0 || fd >= MAXFD) return 0;
	return kind[fd] == K_CTRL || kind[fd] == K_MAIN;
}

static const char *kindname(int fd) { return kind[fd] == K_CTRL ? "CTRL" : kind[fd] == K_MAIN ? "MAIN" : "?"; }

static int logfd = -1;
static void logline(const char *s, int n)
{
	if (logfd < 0) {
		logfd = real_open(LOGFILE, O_WRONLY | O_CREAT | O_APPEND, 0644);
		if (logfd < 0) return;
	}
	real_write(logfd, s, n);
}

static void dump(const char *dir, int fd, const unsigned char *buf, ssize_t n)
{
	char line[CAP * 2 + 128];
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	ssize_t cap = n > CAP ? CAP : n;
	int p = snprintf(line, sizeof line, "%ld.%06ld %s fd=%d %s len=%zd ",
			 (long)ts.tv_sec, ts.tv_nsec / 1000, dir, fd, kindname(fd), n);
	static const char hx[] = "0123456789abcdef";
	for (ssize_t i = 0; i < cap && p < (int)sizeof line - 3; i++) {
		line[p++] = hx[buf[i] >> 4];
		line[p++] = hx[buf[i] & 15];
	}
	line[p++] = '\n';
	logline(line, p);
}

EXPORT int open(const char *path, int flags, ...)
{
	resolve();
	mode_t m = 0;
	if (flags & O_CREAT) { va_list ap; va_start(ap, flags); m = va_arg(ap, int); va_end(ap); }
	int fd = real_open(path, flags, m);
	if (fd >= 0 && fd < MAXFD) kind[fd] = classify(path);
	return fd;
}

EXPORT int openat(int dirfd, const char *path, int flags, ...)
{
	resolve();
	mode_t m = 0;
	if (flags & O_CREAT) { va_list ap; va_start(ap, flags); m = va_arg(ap, int); va_end(ap); }
	int fd = real_openat(dirfd, path, flags, m);
	if (fd >= 0 && fd < MAXFD) kind[fd] = classify(path);
	return fd;
}

EXPORT int close(int fd)
{
	resolve();
	if (fd >= 0 && fd < MAXFD) kind[fd] = K_NONE;
	return real_close(fd);
}

EXPORT ssize_t read(int fd, void *buf, size_t count)
{
	resolve();
	ssize_t n = real_read(fd, buf, count);
	if (n > 0 && tracked(fd) && flag_on()) dump("R", fd, buf, n);
	return n;
}

EXPORT ssize_t write(int fd, const void *buf, size_t count)
{
	resolve();
	if (tracked(fd) && flag_on()) dump("W", fd, buf, count);
	return real_write(fd, buf, count);
}

EXPORT int ioctl(int fd, unsigned long req, ...)
{
	resolve();
	va_list ap; va_start(ap, req); void *arg = va_arg(ap, void *); va_end(ap);
	if (tracked(fd) && flag_on()) {
		char line[64];
		int p = snprintf(line, sizeof line, "I fd=%d %s ioctl=0x%lx\n", fd, kindname(fd), req);
		logline(line, p);
	}
	return real_ioctl(fd, req, arg);
}

__attribute__((constructor)) static void sbtrace_init(void)
{
	resolve();
	char line[64];
	int p = snprintf(line, sizeof line, "# sbtrace loaded pid=%d\n", (int)getpid());
	int lf = real_open(LOGFILE, O_WRONLY | O_CREAT | O_APPEND, 0644);
	if (lf >= 0) { real_write(lf, line, p); real_close(lf); }
}
