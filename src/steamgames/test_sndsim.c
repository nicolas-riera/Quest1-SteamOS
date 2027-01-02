// test_sndsim.c: the parts of q1-sndsim that can be checked anywhere (quest1_sndsim.h).
#include <stdio.h>
#include <string.h>
#include "quest1_sndsim.h"

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

int main(void)
{
	int ppid = -1;
	unsigned long long ticks = 0;
	// state, ppid 1000, pgrp, session, tty, tpgid, flags, minflt, cminflt, majflt, cmajflt, utime 55, stime 6, then cut
	const char *stat = "1234 (wine (thread) pool) S 1000 1234 1234 0 -1 4194560 1 0 0 0 55 6 0 0 20 0 1\n";
	CHECK(sndsim_stat(stat, &ppid, &ticks));
	CHECK(ppid == 1000 && ticks == 61);
	CHECK(!sndsim_stat("1234 (no closing parenthesis", &ppid, &ticks));
	CHECK(!sndsim_stat("1234 (short) S 1000 1234 1234 0 -1 4194560 1 0 0 0 55\n", &ppid, &ticks));

	// 45 % of one core over 2 s at 100 ticks a second: 90 ticks; 89 is short
	CHECK(sndsim_hot(90, 100) && !sndsim_hot(89, 100) && sndsim_hot(162, 100) && !sndsim_hot(0, 100));

	CHECK(sndsim_is_phonon_dll("phonon.dll") && sndsim_is_phonon_dll("/x/y/Plugins/PHONON_x64.DLL"));
	CHECK(!sndsim_is_phonon_dll("/x/y/phonon.dll.bak") && !sndsim_is_phonon_dll("/x/y/other.dll") && !sndsim_is_phonon_dll("phonon"));

	// our aligned copy of a module's piece: <device>-<inode>-<offset>-... in hex (Budget Cuts' phonon.dll was 1e00cf). test_games_pe.c checks that
	// quest1_games_pe.h really makes such names
	const unsigned long inos[] = {0x1e00cf, 0x2a};
	const char *cache = "/home/steamos/.cache/quest1/pe/80a-1e00cf-400-313000-a32e00-6b319cb2.1c49197b-6b319d3a.33e185f6";
	CHECK(sndsim_is_cached(cache, inos, 2));
	CHECK(sndsim_is_cached("/x/80a-2a-400-0-0-1.2-3.4", inos, 2));
	CHECK(!sndsim_is_cached("/home/steamos/.cache/quest1/pe/80a-1e00d0-400-313000-a32e00-6b319cb2.1c49197b", inos, 2));
	CHECK(!sndsim_is_cached("[anon:FEXMemJIT]", inos, 2));
	CHECK(sndsim_is_jit("[anon:FEXMemJIT]") && !sndsim_is_jit("/lib/aarch64-linux-gnu/libc.so.6") && !sndsim_is_jit(cache));
	// the stamp q1-proton puts on the game: "QUEST1_SNDSIM_PID=<its pid>", its own entry in the game's environment
	static const char env[] = "HOME=/home/steamos\0QUEST1_VR_SIZE=800x890\0QUEST1_SNDSIM_PID=4242\0PATH=/usr/bin\0";
	size_t el = sizeof env - 1;
	CHECK(sndsim_tagged(env, el, 4242));
	CHECK(!sndsim_tagged(env, el, 424));
	CHECK(!sndsim_tagged(env, el, 42420));
	CHECK(!sndsim_tagged("QUEST1_SNDSIM_PID=4242x\0", 21, 4242));
	CHECK(!sndsim_tagged("", 0, 4242));
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
