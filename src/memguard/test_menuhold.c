// Unit test of q1_menuhold.h and q1_prefetch.h (tests/test_native.py): when the web UIs stand still beside a game, and what they had in memory then.
// Linux only, as q1-memguard is: process_vm_readv, /proc/PID/pagemap.
#undef NDEBUG
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>

#include "q1_menuhold.h"
#include "q1_prefetch.h"

int main(void)
{
	// the web UIs stand still beside a PC game once the dashboard was left alone for a while, and go on at once for anything else
	assert(!menuhold_wanted(1, 1, 0, MENUHOLD_AFTER_S - 1, 0));
	assert(menuhold_wanted(1, 1, 0, MENUHOLD_AFTER_S, 0) && menuhold_wanted(1, 1, 0, 0, 1));
	assert(!menuhold_wanted(1, 1, 1, 999, 1)); // woken
	assert(!menuhold_wanted(1, 0, 0, 0, 1));   // the dashboard shows
	assert(!menuhold_wanted(0, 1, 0, 999, 1) && !menuhold_wanted(0, 1, 0, 999, 0)); // no game of Steam's
	// the pages that they had are noted as runs
	assert(prefetch_kind(1ull << 63) == 1 && prefetch_kind(1ull << 63 | 1ull << 61) == 2 && prefetch_kind(1ull << 62) == 0);
	static struct prefetch_run runs[PREFETCH_RUNS];
	static struct prefetch p = {.run = runs};
	assert(prefetch_file(&p, "/usr/lib/libcef.so") == 0 && prefetch_file(&p, "/usr/lib/libc.so.6") == 1 && prefetch_file(&p, "/usr/lib/libcef.so") == 0);
	assert(prefetch_file(&p, "") == -1 && prefetch_file(&p, "/dev/shm/x") == -1 && prefetch_file(&p, "[heap]") == -1 && prefetch_file(&p, "/x (deleted)") == -1);
	for (int i = 0; i < 300; i++)
		prefetch_add(&p, 7, 0x10000 + i * 4096ull);
	prefetch_add(&p, 8, 0x10000 + 300 * 4096ull); // the next page, of another process
	prefetch_add(&p, 8, 0x10000);
	assert(p.n == 4 && p.pages == 302 && runs[0].pages == 256 && runs[1].pages == 44 && runs[1].at == 0x10000 + 256 * 4096ull);
	for (int i = 0; i < PREFETCH_RUNS + 10; i++)
		prefetch_add(&p, 9, i * 8192ull);
	assert(p.n == PREFETCH_RUNS); // full: the rest comes back by itself
	// from this very process: its own page by its address, its program's by the place in the file
	p.n = p.files = 0;
	p.pages = 0;
	static volatile char own[8192];
	own[4096] = 1;
	prefetch_note(&p, getpid());
	int mine = 0, program = 0;
	for (int i = 0; i < p.n; i++) {
		mine += runs[i].pid == getpid() && (uintptr_t)&own[4096] >= runs[i].at && (uintptr_t)&own[4096] < runs[i].at + runs[i].pages * 4096ull;
		program += runs[i].pid < 0 && strstr(p.file[-1 - runs[i].pid], "/t") != NULL;
	}
	assert(mine == 1 && program > 0);
	puts("ok");
	return 0;
}
