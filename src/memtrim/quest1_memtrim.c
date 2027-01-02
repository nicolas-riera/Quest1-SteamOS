// libquest1_memtrim.so: Steam's UI renderers give their freed heap back to the system.
//
// Measured 2026-12-01 (docs/performance.md): five minutes after Steam's start, the renderer of its UI
// (steamwebhelper, the gamepadui pages) had 537 MB of PSS, 237 MB of it in glibc's main heap. One
// malloc_trim(0) in that process (through gdb, as a test) brought it to 280 MB, and MemAvailable from 565 to
// 835 MB. That heap was free memory glibc kept: freed small chunks spread over the heap, which free() never
// returns (it only trims the heap's top). A fixed mmap threshold (GLIBC_TUNABLES) changed nothing. The same
// call gave 0-12 MB in every other big process (Steam's browser and GPU processes, steam, vrserver, the
// vrwebhelpers, Monado), so only these renderers matter.
//
// Preloaded into Steam (steam-q1). Active only in processes forked by a steamwebhelper zygote, that is
// Chromium's renderers. A zygote must stay single-threaded to fork, so nothing starts in it. In a forked
// child, the first pthread_create (renderers make threads at once) also starts one thread that wakes every
// TRIM_PERIOD_S seconds and calls malloc_trim(0) when glibc holds more than TRIM_FREE_MB of free memory in its
// arenas. Elsewhere (steam, the browser, games launched by Steam) pthread_create is passed through untouched.
//
// It also keeps steamwebhelper's browser process from freeing a VR overlay's texture holder twice
// (quest1_overlayholder.c), and makes its uploads of the VR pages plain copies (quest1_overlayupload.c); both are
// included below: one translation unit. And that process's message streams with Steam take memory as they are used (quest1_zerostream.h),
// and it runs its sound service itself (quest1_fewprocs.h).
//
// And in every process of Steam, a game's included: who does not get OpenGL on the GPU (quest1_glchoice.h).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <malloc.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "quest1_fewprocs.h"
#include "quest1_glchoice.h"
#include "quest1_overlayholder.c"
#include "quest1_overlayupload.c"
#include "quest1_zerostream.h"

#define TRIM_PERIOD_S 15
#define TRIM_FREE_MB 32

typedef int (*create_fn)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);

static int zygote;     // this image was started as a steamwebhelper zygote
static pid_t ctor_pid; // the zygote's own pid: children have another
static pid_t running;  // the pid the trim thread runs in (copied into children by fork, hence the compare)

static double now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

//! The process's resident memory in MB (/proc/self/statm), -1 if unreadable
static long rss_mb(void)
{
	long size, resident = -1;
	FILE *f = fopen("/proc/self/statm", "r");
	if (!f)
		return -1;
	if (fscanf(f, "%ld %ld", &size, &resident) != 2)
		resident = -1;
	fclose(f);
	return resident < 0 ? -1 : resident * (sysconf(_SC_PAGESIZE) / 1024) / 1024;
}

// A trim holds the arena's lock for 3-19 ms (2026-12-01, a 254 MB heap): it runs only when the process grew by
// TRIM_FREE_MB since the last one and glibc holds at least that much free. Free chunks stay free in glibc's
// count once their pages are given back, so that count alone would trim every period.
static void *trimmer(void *unused)
{
	pthread_setname_np(pthread_self(), "q1-memtrim");
	long base = 0; // resident MB right after the last trim (0: none yet)
	for (;;) {
		sleep(TRIM_PERIOD_S);
		const long rss = rss_mb();
		if (rss < 0 || (base && rss < base + TRIM_FREE_MB))
			continue;
		const struct mallinfo2 mi = mallinfo2();
		if (mi.fordblks < (size_t)TRIM_FREE_MB << 20)
			continue;
		const double t0 = now_ms();
		malloc_trim(0);
		const double ms = now_ms() - t0;
		base = rss_mb();
		fprintf(stderr, "q1-memtrim: renderer %d: %zu MB free in the heap, trimmed in %.1f ms: resident %ld -> %ld MB\n",
		        (int)getpid(), mi.fordblks >> 20, ms, rss, base);
	}
	return unused;
}

__attribute__((visibility("default"))) int pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                                                          void *(*fn)(void *), void *arg)
{
	static create_fn real;
	if (!real)
		real = (create_fn)dlsym(RTLD_NEXT, "pthread_create");
	const int r = real(thread, attr, fn, arg);
	if (zygote && r == 0) {
		const pid_t me = getpid();
		// claimed atomically: two threads of a new renderer making threads at once each started a trimmer
		// (2026-12-12 review)
		pid_t was = __atomic_load_n(&running, __ATOMIC_ACQUIRE);
		if (me != ctor_pid && was != me && __atomic_compare_exchange_n(&running, &was, me, 0, __ATOMIC_ACQ_REL,
		                                                               __ATOMIC_ACQUIRE)) {
			pthread_t t;
			pthread_attr_t a;
			pthread_attr_init(&a);
			pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
			pthread_attr_setstacksize(&a, 64 << 10);
			if (real(&t, &a, trimmer, NULL) != 0)
				__atomic_store_n(&running, was, __ATOMIC_RELEASE);
			pthread_attr_destroy(&a);
		}
	}
	return r;
}

//! (glibc gives a library's constructor the arguments that main gets, the same array)
__attribute__((constructor)) static void init(int argc, char **argv)
{
	char exe[256], cmd[4096];
	const ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (n <= 0)
		return;
	exe[n] = 0;
	glchoice_init(exe);
	const char *base = strrchr(exe, '/');
	if (strcmp(base ? base + 1 : exe, "steamwebhelper") != 0)
		return;
	FILE *f = fopen("/proc/self/cmdline", "r");
	if (!f)
		return;
	const size_t len = fread(cmd, 1, sizeof(cmd) - 1, f);
	fclose(f);
	int browser = 1; // no --type=: the browser process
	cmd[len] = 0;
	for (size_t i = 0; i < len; i += strlen(cmd + i) + 1) {
		if (strncmp(cmd + i, "--type=", 7) == 0)
			browser = 0;
		if (strcmp(cmd + i, "--type=zygote") == 0) {
			zygote = 1;
			ctor_pid = getpid();
			return;
		}
	}
	overlayupload_on = browser;
	if (browser) {
		overlayholder_init();
		const int own = fewprocs_arguments(argc, argv);
		fprintf(stderr, "q1-memtrim: the sound service %s; Steam's message streams %s\n", own ? "in the browser process" : "as it was",
		        zerostream_init() ? "take memory as used" : "as they were: steamwebhelper is another build");
	}
}
