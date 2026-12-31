/* A library that the program opens while threads run (tests/test_fextls_audit.py): its thread-local variable is too large
 * for the room that glibc keeps in each thread's block, so it is found through the thread's table of modules, which moves
 * as it grows. Opening it calls the program, from inside dlopen. */
#define _GNU_SOURCE
#include <dlfcn.h>

static __thread long words[1024];

long *late_word(void)
{
	return &words[5];
}

__attribute__((constructor)) static void opened(void)
{
	void (*tell)(void) = (void (*)(void))dlsym(RTLD_DEFAULT, "library_opened");
	if (tell)
		tell();
}
