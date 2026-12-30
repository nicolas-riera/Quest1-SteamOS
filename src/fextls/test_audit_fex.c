/* The program of tests/test_fextls_audit.py, built with the name FEX and started with LD_AUDIT=libquest1_fextls.so:
 * the library works only there, in a link namespace with a libc of its own.
 *   FEX keys      the program's pthread keys stay its own
 *   FEX ended     the memory that ended threads leave (arm64)
 *   FEX lookup    functions looked up while another thread calls one (arm64)
 *   FEX stack     a thread on the default stack gets the TLS copy (arm64)
 *   FEX keep      a word written on that copy is still there at the next call (arm64)
 */
#define _GNU_SOURCE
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
void *android_dlsym(void *, const char *);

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
	/* a stack between two holes: its mapping is that of the thread alone, small enough for a copy */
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
			before = resident_kb();
		if (pthread_create(&t, &attr, driver_thread, NULL) != 0)
			return 2;
		pthread_join(t, NULL);
	}
	printf("%ld KB for 400 ended threads\n", resident_kb() - before);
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
#endif
	return 2;
}
