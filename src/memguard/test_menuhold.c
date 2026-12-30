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
	// the web UIs stand still beside a game once the dashboard was left alone for a while, and go on at once for anything else
	assert(!menuhold_wanted(1, 1, 0, MENUHOLD_AFTER_S - 1, 0));
	assert(menuhold_wanted(1, 1, 0, MENUHOLD_AFTER_S, 0) && menuhold_wanted(1, 1, 0, 0, 1));
	assert(!menuhold_wanted(1, 1, 1, 999, 1)); // woken
	assert(!menuhold_wanted(1, 0, 0, 0, 1));   // the dashboard shows
	assert(!menuhold_wanted(0, 1, 0, 999, 1) && !menuhold_wanted(0, 1, 0, 999, 0)); // no game
	// a game's first picture takes SteamVR's "Next up" away; a hitch does not wake its page
	assert(menuhold_first_picture(0, 5) && menuhold_first_picture(1000000000ull, 1000000000ull + MENUHOLD_PICTURE_S * 1000000000ull));
	assert(!menuhold_first_picture(1000000000ull, 1900000000ull) && !menuhold_first_picture(9, 8));
	// only while the game loads: its pictures come steadily for a while, or it has run for long
	assert(menuhold_loads(0, 30) && !menuhold_loads(1, 30) && !menuhold_loads(0, MENUHOLD_LOADING_S));
	struct menuhold_steady s = {0};
	unsigned long long at = 1000000000ull;
	int told = 0;
	for (int i = 0; i < 200; i++, at += 14000000ull) // 2.8 s at 72, then a pause of its loading
		told += menuhold_plays(&s, at);
	assert(!told);
	at += 400000000ull;
	const unsigned long long from = at;
	for (int i = 0; i < 1000 && !told; i++, at += 50000000ull) // 20 a second are enough
		told += menuhold_plays(&s, at);
	assert(told == 1 && at - 50000000ull - from == MENUHOLD_STEADY_S * 1000000000ull);
	for (int i = 0; i < 1000; i++, at += 14000000ull)
		told += menuhold_plays(&s, at);
	assert(told == 1); // once
	// SteamVR's page waits for the game's first picture before it stands still, but not for ever
	assert(!menuhold_pictured(0, 20) && menuhold_pictured(1, 0) && menuhold_pictured(0, MENUHOLD_UNPICTURED_S));
	// Gorilla Tag, 2026-12-29: 6 s after its wake the page still read itself back, and was stopped with "Next up" on the panels
	assert(menuhold_busy(1000, 1000 + 2 * MENUHOLD_BUSY_FAULTS, 2) && !menuhold_busy(1000, 1010, 1) && !menuhold_busy(1000, 10, 1) && !menuhold_busy(0, 999, 0));
	assert(!menuhold_panel_ends(0, 3, 0) && menuhold_panel_ends(1, MENUHOLD_PANEL_S, 0) && !menuhold_panel_ends(1, MENUHOLD_PANEL_S, 1));
	assert(menuhold_panel_ends(1, MENUHOLD_PANEL_MOST_S, 1));
	assert(menuhold_faults("330972 (steam) (x) S 1 2 3 4 5 6 77 8 991 10 11") == 991 && menuhold_faults("") == 0);
	// their graphics process: only with little memory, and only the first in the browser's life: Steam ends its pages at the third
	assert(gpudrop_wanted(1, GPUDROP_AFTER_S, GPUDROP_BELOW_MB - 1) && !gpudrop_wanted(0, 999, 100));
	assert(!gpudrop_wanted(1, GPUDROP_AFTER_S - 1, 100) && !gpudrop_wanted(1, 999, GPUDROP_BELOW_MB));
	assert(gpudrop_is_first(5000, 5000, 100) && gpudrop_is_first(5000, 5180, 100) && !gpudrop_is_first(5000, 5000 + 100 * GPUDROP_FIRST_S, 100));
	assert(!gpudrop_is_first(0, 100, 100) && !gpudrop_is_first(5000, 0, 100)); // one of them is gone
	assert(GPUDROP_FIRST_S < MENUHOLD_AFTER_S + GPUDROP_AFTER_S); // (no second one is that young)
	assert(gpudrop_start("330972 (steam) (x) S 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 3528512 20 21") == 3528512 && gpudrop_start("") == 0);
	assert(gpudrop_is_browser("/x/steamwebhelper\0-lang=en\0", 28) && !gpudrop_is_browser("/x/steamwebhelper\0--type=zygote\0", 33) && !gpudrop_is_browser("", 0));
#define IS_GPU(cmd) gpudrop_is_gpu(cmd, sizeof(cmd) - 1)
	assert(IS_GPU("/x/steamwebhelper\0--type=gpu-process\0--a\0") && !IS_GPU("/x/steamwebhelper\0--type=renderer\0"));
	assert(!IS_GPU("/x/steamwebhelper\0--type=gpu-process-x\0") && !gpudrop_is_gpu("", 0));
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
