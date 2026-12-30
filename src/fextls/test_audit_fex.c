/* The program of tests/test_fextls_audit.py, built with the name FEX and started with LD_AUDIT=libquest1_fextls.so:
 * the library works only there, in a link namespace with a libc of its own.
 *   FEX keys      the program's pthread keys stay its own
 *   FEX ended     the memory that ended threads leave (arm64)
 *   FEX lookup    functions looked up while another thread calls one (arm64)
 *   FEX stack     a thread on the default stack gets the TLS copy (arm64)
 *   FEX keep      a word written on that copy is still there at the next call (arm64)
 *   FEX stacks    threads with an 8 MB stack, and with a neighbour that goes away (arm64)
 *   FEX driver L  what the library L, test_audit_driver.c, keeps and starts (arm64)
 *   FEX host L T  the thread's variables, changed on both sides of L's calls; T1, T2...: test_audit_tls.c (arm64)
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

/* What is mapped tells of a leak under an emulator too: /proc/self/maps has the program's own memory only. What is resident
 * is the figure of the headset (256 KB, 2026-12-30); an emulator keeps megabytes of its own there for each thread. */
static long mapped_kb(void)
{
	unsigned long a, b, sum = 0;
	char line[400];
	FILE *f = fopen("/proc/self/maps", "r");

	if (!f)
		exit(3);
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%lx-%lx", &a, &b) == 2 && strstr(line, " rw"))
			sum += b - a;
	fclose(f);
	return (long)(sum / 1024);
}

static long resident_kb(void)
{
	long pages = 0;
	FILE *f = fopen("/proc/self/statm", "r");

	if (!f || fscanf(f, "%*s %ld", &pages) != 1)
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
	long mapped = 0, resident = 0;

	thread_pointer = (long (*)(void))android_dlsym(NULL, "thread_pointer");
	mprotect(map + 65536, STACK, PROT_READ | PROT_WRITE);
	pthread_attr_init(&attr);
	pthread_attr_setstack(&attr, map + 65536, STACK);
	for (int i = 0; i < 420; i++) {
		if (i == 20) {
			mapped = mapped_kb();
			resident = resident_kb();
		}
		if (pthread_create(&t, &attr, driver_thread, NULL) != 0)
			return 2;
		pthread_join(t, NULL);
	}
	printf("%ld KB mapped, %ld KB resident for 400 ended threads\n", mapped_kb() - mapped, resident_kb() - resident);
	return wrong;
}

static void *default_thread(void *arg)
{
	long own;

	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(own));
	if (thread_pointer() == own) {
		fprintf(stderr, "the default stack ran on the thread's own pointer\n");
		wrong = 1;
	}
	return arg;
}

static int check_stack(void)
{
	pthread_t t;

	thread_pointer = (long (*)(void))android_dlsym(NULL, "thread_pointer");
	if (pthread_create(&t, NULL, default_thread, NULL) != 0)
		return 2;
	pthread_join(t, NULL);
	return wrong;
}

static int check_keep(void)
{
	long (*mark)(void);

	thread_pointer = (long (*)(void))android_dlsym(NULL, "thread_pointer");
	{
		long own;
		__asm__ volatile("mrs %0, tpidr_el0" : "=r"(own));
		if (thread_pointer() == own) {
			fprintf(stderr, "the mark was written on the thread's own pointer\n");
			return 1;
		}
	}
	mark = (long (*)(void))android_dlsym(NULL, "keep_mark");
	if (mark() != 0) {
		fprintf(stderr, "the first call already saw the mark\n");
		return 1;
	}
	if (mark() != 1) {
		fprintf(stderr, "the mark was gone at the next call\n");
		return 1;
	}
	return 0;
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

/* The program's side changes between two calls of the driver, and the driver's side calls the program back. */
#define LATE 24
static __thread long host_word;
static long *(*late_word)(void);

static long read_host_word(void)
{
	return host_word;
}

static long write_host_word(void)
{
	return host_word = 77;
}

static long late_address(void)
{
	return (long)late_word();
}

/* the first call of this thread comes from inside a dlopen; the error path of ld.so must not lead back there later */
static int opens;
void library_opened(void)
{
	if (opens++ == 0)
		WANT(from_driver("driver_open")((long)"libnowhere.so.7"), 0);
}

static void *host_thread(void *arg)
{
	char path[512];
	void *late;

	for (int i = 1; i <= LATE; i++) {
		snprintf(path, sizeof path, "%s%d.so", (char *)arg, i);
		late = dlopen(path, RTLD_NOW);
		if (!late) {
			fprintf(stderr, "%s\n", dlerror());
			wrong = 1;
			break;
		}
		late_word = (long *(*)(void))dlsym(late, "late_word");
		/* in turn: the driver's side meets the new module first, then the program's */
		if (i % 2) {
			long there = from_driver("driver_call")((long)late_address);
			WANT(late_address() == there, 1);
		} else {
			long here = late_address();
			WANT(from_driver("driver_call")((long)late_address) == here, 1);
		}
		host_word = i;
		WANT(from_driver("driver_call")((long)read_host_word), i);
	}
	from_driver("driver_call")((long)write_host_word);
	WANT(host_word, 77);
	WANT(from_driver("driver_open")((long)"libnowhere.so.7"), 0);
	WANT(dlopen("libnowhere.so.7", RTLD_NOW) != NULL, 0);
	return NULL;
}

static int check_host(const char *path, char *late)
{
	pthread_t t;

	driver = android_dlopen(path, RTLD_NOW);
	if (!driver) {
		fprintf(stderr, "%s\n", dlerror());
		return 2;
	}
	pthread_create(&t, NULL, host_thread, late);
	pthread_join(t, NULL);
	WANT(opens, LATE);
	WANT(*(int *)dlsym(driver, "driver_guards"), 0);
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
	if (!strcmp(what, "stack"))
		return check_stack();
	if (!strcmp(what, "keep"))
		return check_keep();
	if (!strcmp(what, "stacks"))
		return check_stacks();
	if (!strcmp(what, "driver") && argc > 2)
		return check_driver(argv[2]);
	if (!strcmp(what, "host") && argc > 3)
		return check_host(argv[2], argv[3]);
#endif
	return 2;
}
