/* A stand-in for libhybris-common.so.1 (tests/test_fextls_audit.py): quest1_fextls puts its hook on the two
 * functions, as on the headset, and what android_dlsym gives is called through the library's stubs. arm64 only. */
#include <dlfcn.h>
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

/* A word the driver keeps for the thread. The next call has to see it. */
static long keep_mark(void)
{
	uintptr_t tp;
	long *slot;

	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(tp));
	slot = (long *)(tp + 16);
	if (*slot == 0x5151)
		return 1;
	*slot = 0x5151;
	return 0;
}

__attribute__((noinline)) void *android_dlopen(const char *name, int flag)
{
	/* kept in a variable: a call in tail position would look like one of the audit library, which has a libc apart */
	void *volatile h = dlopen(name, flag);
	return h;
}

__attribute__((noinline)) void *android_dlsym(void *handle, const char *name)
{
	void *volatile h = handle;
	void *volatile found;
	if (h)
		return found = dlsym(h, name);
	if (!strcmp(name, "thread_pointer"))
		return (void *)thread_pointer;
	if (!strcmp(name, "keep_mark"))
		return (void *)keep_mark;
	return many + 8 * atoi(name);
}
