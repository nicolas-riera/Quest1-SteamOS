/* The stubs around the driver's functions stay executable once the first is given out: a function that one
 * thread looked up took that right from the whole block, and ended another thread that was calling one
 * (2026-12-30). Each stub reads its own function, and a table that is full gives the function itself.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <sys/mman.h>

static int protections;

static int counted_mprotect(void *at, size_t n, int prot)
{
	protections++;
	return mprotect(at, n, prot);
}
#define mprotect counted_mprotect
#include "quest1_fextls.c"

static char functions[MAX_WRAP + 8];

static void *literal(const uint32_t *insn)
{
	return *(void **)(insn + (*insn >> 5 & 0x7ffff));
}

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%d: %s\n", __LINE__, #c); return 1; } } while (0)

int main(void)
{
	const uint32_t *stub, *first = wrap_vk(&functions[0]);
	int i, once = protections;

	CHECK((void *)first != &functions[0] && once == 1);
	for (i = 0; i < MAX_WRAP; i++) {
		stub = wrap_vk(&functions[i]);
		CHECK(stub == first + 4 * i);
		CHECK((stub[0] & 0xff00001f) == 0x58000010 && literal(stub) == &functions[i]);
		CHECK((stub[1] & 0xff00001f) == 0x58000011 && literal(stub + 1) == (void *)q1_vk_generic);
		CHECK(stub[2] == 0xd61f0220);
	}
	CHECK(wrap_vk(&functions[5]) == first + 20);
	CHECK(wrap_vk(&functions[MAX_WRAP]) == &functions[MAX_WRAP]);
	CHECK(!wrap_vk(NULL));
	CHECK(protections == once);
	return 0;
}
