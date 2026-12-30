/* The program of tests/test_fextls_audit.py, built with the name FEX and started with LD_AUDIT=libquest1_fextls.so:
 * the library works only there, in a link namespace with a libc of its own.
 *   FEX keys      the program's pthread keys stay its own
 *   FEX ended     the memory that ended threads leave (arm64)
 *   FEX lookup    functions looked up while another thread calls one (arm64)
 *   FEX stacks    threads with the default stack, and with a neighbour that goes away (arm64)
 *   FEX driver L  what the library L, test_audit_driver.c, keeps and starts (arm64)
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define KEYS 4
#define STACK (256 * 1024)

static pthread_key_t keys[KEYS];
static int wrong;

static void destroyed(void *value)
{
	fprintf(stderr, "a destructor got %p, which nobody set\n", value);
	wrong = 1;
}

static void *plain_thread(void *arg)
{
	void *volatile p = malloc(100);

	free(p);
	for (int i = 0; i < KEYS; i++)
		if (pthread_getspecific(keys[i])) {
			fprintf(stderr, "key %d has %p, which nobody set\n", i, pthread_getspecific(keys[i]));
			wrong = 1;
		}
	return arg;
}

static int check_keys(void)
{
	pthread_t t;

	for (int i = 0; i < KEYS; i++)
		pthread_key_create(&keys[i], destroyed);
	plain_thread(NULL);
	for (int i = 0; i < 20; i++) {
		pthread_create(&t, NULL, plain_thread, NULL);
		pthread_join(t, NULL);
	}
	return wrong;
}

#if defined(__aarch64__)
void *android_dlopen(const char *, int);
void *android_dlsym(void *, const char *);

/* FEX brings its own allocator, whose thread-local state lies where Android code has its stack guard: the program's
 * own variables start at +16. */
void *__libc_malloc(size_t);
void *__libc_calloc(size_t, size_t);
void *__libc_realloc(void *, size_t);
void *__libc_memalign(size_t, size_t);
void __libc_free(void *);
static __thread long allocator_state[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };

static void allocator_ran(void)
{
	for (int i = 0; i < 8; i++)
		((volatile long *)allocator_state)[i]++;
}
void *malloc(size_t n) { allocator_ran(); return __libc_malloc(n); }
void *calloc(size_t n, size_t m) { allocator_ran(); return __libc_calloc(n, m); }
void *realloc(void *p, size_t n) { allocator_ran(); return __libc_realloc(p, n); }
void *memalign(size_t a, size_t n) { allocator_ran(); return __libc_memalign(a, n); }
int posix_memalign(void **p, size_t a, size_t n) { allocator_ran(); return (*p = __libc_memalign(a, n)) ? 0 : ENOMEM; }
void free(void *p) { allocator_ran(); __libc_free(p); }

static long (*thread_pointer)(void);
static long (*volatile first)(long);
static volatile int stop;

static void *driver_thread(void *arg)
{
	long own;

	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(own));
	if (thread_pointer() == own) {
		fprintf(stderr, "the function ran on the thread's own pointer\n");
		wrong = 1;
	}
	return arg;
}

/* mapped, not resident: an emulator keeps more of its own for each thread than a record has */
static long mapped_kb(void)
{
	long pages = 0;
	FILE *f = fopen("/proc/self/statm", "r");

	if (!f || fscanf(f, "%ld", &pages) != 1)
		exit(3);
	fclose(f);
	return pages * (sysconf(_SC_PAGESIZE) / 1024);
}

static int check_ended(void)
{
	/* one stack for all, so that the threads' own memory does not count */
	char *map = mmap(NULL, STACK + 2 * 65536, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	pthread_attr_t attr;
	pthread_t t;
	long before = 0;

	thread_pointer = (long (*)(void))android_dlsym(NULL, "thread_pointer");
	mprotect(map + 65536, STACK, PROT_READ | PROT_WRITE);
	pthread_attr_init(&attr);
	pthread_attr_setstack(&attr, map + 65536, STACK);
	for (int i = 0; i < 420; i++) {
		if (i == 20)
			before = mapped_kb();
		if (pthread_create(&t, &attr, driver_thread, NULL) != 0)
			return 2;
		pthread_join(t, NULL);
	}
	printf("%ld KB for 400 ended threads\n", mapped_kb() - before);
	return wrong;
}

static void *stacked_thread(void *arg)
{
	char *neighbour = arg;

	driver_thread(NULL);
	if (neighbour)
		munmap(neighbour, 65536);
	return driver_thread(NULL);
}

static int check_stacks(void)
{
	pthread_attr_t attr;
	pthread_t t;
	char *map;

	thread_pointer = (long (*)(void))android_dlsym(NULL, "thread_pointer");
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 8 << 20);
	if (pthread_create(&t, &attr, stacked_thread, NULL) != 0)
		return 2;
	pthread_join(t, NULL);
	/* the stack and the 64 KB above it are one mapping, until the second part goes */
	map = mmap(NULL, STACK + 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	pthread_attr_setstack(&attr, map, STACK);
	if (pthread_create(&t, &attr, stacked_thread, map + STACK) != 0)
		return 2;
	pthread_join(t, NULL);
	return wrong;
}

static void *driver;

static long (*from_driver(const char *name))(long)
{
	return (long (*)(long))android_dlsym(driver, name);
}

#define WANT(value, wanted) do { \
	long got_ = (long)(value); \
	if (got_ != (wanted)) { \
		fprintf(stderr, "%d: %s is %ld\n", __LINE__, #value, got_); \
		wrong = 1; \
	} \
} while (0)

static void *user_thread(void *arg)
{
	long before;

	WANT(from_driver("driver_keep")(0), 0);
	WANT(from_driver("driver_keep")(0), 1);
	before = allocator_state[3];
	WANT(from_driver("driver_allocate")(0), 0);
	WANT(allocator_state[3] > before, 1); /* what the allocator changed meanwhile stays */
	WANT(from_driver("driver_keep")(0), 1);
	before = from_driver("driver_bionic")(0);
	WANT(before > 0, 1);
	WANT(from_driver("driver_bionic")(0), before + 1);
	errno = 0;
	from_driver("driver_errno")(EXDEV);
	WANT(errno, EXDEV);
	WANT(from_driver("driver_open")((long)"libnowhere.so.7"), 0);
	WANT(from_driver("driver_open")((long)"libnowhere.so.7"), 0);
	return arg;
}

static int check_driver(const char *path)
{
	int *destroyed, *guards;
	pthread_t t;

	driver = android_dlopen(path, RTLD_NOW);
	if (!driver) {
		fprintf(stderr, "%s\n", dlerror());
		return 2;
	}
	/* not by android_dlsym, which gives stubs */
	destroyed = dlsym(driver, "driver_destroyed");
	guards = dlsym(driver, "driver_guards");
	WANT(from_driver("driver_make_key")(0), 0);
	pthread_create(&t, NULL, user_thread, NULL);
	pthread_join(t, NULL);
	WANT(*destroyed, 1);
	user_thread(NULL);
	WANT(from_driver("driver_thread")(0), 0);
	WANT(*destroyed, 2);
	WANT(from_driver("driver_thread")(1), 0);
	WANT(*destroyed, 3);
	WANT(*guards, 0);
	return wrong;
}

static void *calling_thread(void *arg)
{
	long n = 0;

	for (; !stop; n++)
		if (first(n) != n + 1)
			wrong = 1;
	return arg;
}

static int check_lookup(void)
{
	pthread_t t;
	char name[16];

	first = (long (*)(long))android_dlsym(NULL, "0");
	pthread_create(&t, NULL, calling_thread, NULL);
	usleep(100000);
	for (int i = 1; i < 1000; i++) {
		snprintf(name, sizeof name, "%d", i);
		if (((long (*)(long))android_dlsym(NULL, name))(i) != i + 1)
			wrong = 1;
	}
	stop = 1;
	pthread_join(t, NULL);
	return wrong;
}
#endif

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "";

	if (!strcmp(what, "keys"))
		return check_keys();
#if defined(__aarch64__)
	if (!strcmp(what, "ended"))
		return check_ended();
	if (!strcmp(what, "lookup"))
		return check_lookup();
	if (!strcmp(what, "stacks"))
		return check_stacks();
	if (!strcmp(what, "driver") && argc > 2)
		return check_driver(argv[2]);
#endif
	return 2;
}
