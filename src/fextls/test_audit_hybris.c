/* A stand-in for libhybris-common.so.1 (tests/test_fextls_audit.py): quest1_fextls puts its hook on the two
 * functions, as on the headset, and what android_dlsym gives is called through the library's stubs. arm64 only. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static long thread_pointer(void)
{
	long value;
	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(value));
	return value;
}

/* 1200 functions: x + 1 */
extern char many[];
__asm__(".text\n.align 4\nmany:\n.rept 1200\n\tadd x0, x0, #1\n\tret\n.endr\n");

__attribute__((noinline)) void *android_dlopen(const char *name, int flag)
{
	volatile int f = flag;
	return f ? (void *)name : NULL;
}

__attribute__((noinline)) void *android_dlsym(void *handle, const char *name)
{
	void *volatile h = handle;
	if (h)
		return NULL;
	return !strcmp(name, "thread_pointer") ? (void *)thread_pointer : many + 8 * atoi(name);
}
