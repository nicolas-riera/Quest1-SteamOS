// test_lazy_ring.c: how long vrcompositor's upload ring keeps its pages (quest1_compat_ring.c), and what is asked of an older kernel.
// Exits non-zero on a failure. The kernel's side is kernel/kgsl-lazy.patch.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

typedef uint64_t VkDeviceSize;
#define LOG(...) fprintf(stderr, __VA_ARGS__)

static bool old_kernel; // it refuses what its `pad` was
static unsigned calls;
static uint32_t given[2]; // the last call the kernel took: age_ms, take_ms
static int fake_ioctl(int fd, unsigned long request, void *arg)
{
	(void)fd, (void)request;
	const uint32_t *a = arg;
	calls++;
	if (old_kernel && a[1]) {
		errno = EINVAL;
		return -1;
	}
	given[0] = a[0], given[1] = a[1];
	return 0;
}
#define ioctl fake_ioctl
#include "quest1_compat_ring.c"

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); \
			fails++; \
		} \
	} while (0)

int main(void)
{
	(void)lazy_hint;
	// vrcompositor: the GPU's queue stood still for 2.6 s while the controllers' textures were in the ring. Neither way out is as short
	struct lazy_trim_args t = lazy_trim_times("vrcompositor");
	CHECK(lazy_trim(3, &t) == 0 && calls == 1);
	CHECK(given[1] >= 3 * 2600);     // a new run takes an old one's pages
	CHECK(2 * given[0] >= 3 * 2600); // the trim: unmapped after one age, given back after another
	// Steam's browser goes round its ring all the time: the kernel's own second
	t = lazy_trim_times("steamwebhelper");
	CHECK(lazy_trim(3, &t) == 0 && given[0] == 2000 && given[1] == 0);
	// a kernel from before it: the trim goes on, with the longer age
	old_kernel = true, calls = 0;
	t = lazy_trim_times("vrcompositor");
	CHECK(lazy_trim(3, &t) == 0 && calls == 2 && given[1] == 0 && 2 * given[0] >= 3 * 2600 && t.take_ms == 0);
	return fails != 0;
}
