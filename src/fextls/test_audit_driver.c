/* A stand-in for the libraries around Meta's driver (tests/test_fextls_audit.py), in a folder named vendor, as
 * quest1_fextls looks for them: it reads the stack guard at +40 like Android's compiler does, keeps a value for each
 * thread as libgsl, libcutils and libc++ do, and starts a thread of its own as libgsl does. arm64 only. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>

static pthread_key_t key;
static int key_made;
int driver_destroyed, driver_guards; /* values given to the destructor; guards that changed under a function */

static long word(long at)
{
	char *tp;
	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(tp));
	return *(volatile long *)(tp + at);
}

/* what -fstack-protector does around a function's body */
#define GUARDED(body) do { \
	long guard_ = word(40); \
	body; \
	if (word(40) != guard_) \
		__atomic_add_fetch(&driver_guards, 1, __ATOMIC_RELAXED); \
} while (0)

__attribute__((noinline)) static void allocate(void)
{
	void *volatile p; /* or the compiler leaves a pair out */
	void *q = NULL;

	free(p = malloc(100));
	free(p = calloc(3, 100));
	free(p = realloc(p = malloc(10), 1000));
	free(p = memalign(64, 100));
	if (posix_memalign(&q, 64, 100) == 0)
		free(q);
}

static void destroy(void *value)
{
	GUARDED({
		if (value == &key)
			__atomic_add_fetch(&driver_destroyed, 1, __ATOMIC_RELAXED);
		allocate();
	});
}

long driver_allocate(void)
{
	GUARDED(allocate());
	return 0;
}

long driver_make_key(void)
{
	int r = 0;
	GUARDED(if (!key_made) { r = pthread_key_create(&key, destroy); key_made = 1; });
	return r;
}

/* the value of the call before */
long driver_keep(void)
{
	long had = pthread_getspecific(key) == &key;
	pthread_setspecific(key, &key);
	return had;
}

/* Bionic's own word: there, and the same at each call */
long driver_bionic(void)
{
	long *area = (long *)word(-8);
	if (!area)
		return -1;
	return ++area[100];
}

/* an open that fails goes through ld.so's error path, which jumps back by an address in the thread's block */
long driver_open(const char *name)
{
	return dlopen(name, RTLD_NOW) != NULL;
}

long driver_errno(int value)
{
	errno = value;
	return 0;
}

/* a function of the program, called back on the driver's side, as FEX's callbacks are */
long driver_call(long (*function)(void))
{
	volatile long r = function();
	return r;
}

static void *own_thread(void *arg)
{
	GUARDED(allocate());
	driver_keep();
	if (arg)
		pthread_exit(&key);
	return &key;
}

/* 0: its result came back */
long driver_thread(int leaves_by_exit)
{
	pthread_t t;
	void *result = NULL;
	long r = -1;

	GUARDED({
		if (pthread_create(&t, NULL, own_thread, leaves_by_exit ? &key : NULL) == 0) {
			pthread_join(t, &result);
			r = result != &key;
		}
	});
	return r;
}
