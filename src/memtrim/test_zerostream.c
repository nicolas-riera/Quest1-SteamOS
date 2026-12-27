// Test of quest1_zerostream.h (tests/test_native.py): this program's own memset of a shared mapping takes no memory and leaves zeros; any
// other memset is the real one. Build: gcc -std=gnu11 -O2 -Wl,-z,relro,-z,now test_zerostream.c -ldl
#define _GNU_SOURCE
#undef NDEBUG
#include "quest1_zerostream.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/syscall.h>

static long taken(int fd)
{
	struct stat s;
	assert(fstat(fd, &s) == 0);
	return (long)s.st_blocks * 512;
}

static int all_are(const unsigned char *p, size_t n, unsigned char c)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] != c)
			return 0;
	return 1;
}

int main(void)
{
	volatile size_t size = 25 * (1u << 20) + 16; // (volatile: the compiler is to call memset)
	const int fd = (int)syscall(SYS_memfd_create, "stream", 0);
	assert(fd >= 0 && ftruncate(fd, (off_t)size) == 0);
	unsigned char *shared = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	assert(shared != MAP_FAILED);

	memset(shared, 0, size);
	assert(taken(fd) >= (long)size); // as Steam does it: all of it is there

	assert(zerostream_init() == 1);
	memset(shared, 7, size);
	assert(all_are(shared, size, 7) && taken(fd) >= (long)size);
	memset(shared + 100, 0, size - 200); // neither end on a page
	assert(all_are(shared, 100, 7) && all_are(shared + size - 100, 100, 7));
	assert(taken(fd) <= 4 * sysconf(_SC_PAGESIZE));
	assert(all_are(shared + 100, size - 200, 0));

	const long before = taken(fd); // (read: a page that is only read may be there now)
	memset(shared, 3, 4096);
	memset(shared, 0, 4096); // a small one
	assert(all_are(shared, 4096, 0) && taken(fd) <= before + 4096);

	unsigned char *own = malloc(size); // a private one: the kernel refuses
	assert(own);
	memset(own, 5, size);
	memset(own, 0, size);
	assert(all_are(own, size, 0));
	puts("ok");
	return 0;
}
