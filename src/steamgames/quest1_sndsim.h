// quest1_sndsim.h: the parts of q1-sndsim (src/steamgames/q1_sndsim.c) that can be checked on their own.
//
// Steam Audio (phonon.dll) runs its sound simulation on one thread of a game made with Unity: 81 to 85 % of a core in Budget Cuts' lobby
// (2026-12-28). Wine runs it on a thread named "wine_threadpool", as it does other work of its thread pool, so the thread is known by
// where it is: in FEX's translated copies of phonon.dll (the game's x86 code runs through FEX on this headset).
#ifndef QUEST1_SNDSIM_H
#define QUEST1_SNDSIM_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SNDSIM_HOT 45     //!< % of one core over SNDSIM_CORE seconds
#define SNDSIM_CORE 2     //!< seconds over which a thread's time is taken
#define SNDSIM_SAMPLES 8  //!< looks where the thread is this many times ...
#define SNDSIM_IN 4       //!< ... and it has to be inside phonon.dll in this many of them
#define SNDSIM_ON 20      //!< ms it runs ...
#define SNDSIM_OFF 380    //!< ... in every SNDSIM_ON + SNDSIM_OFF ms: 95 % paused gave Budget Cuts' lobby 22.1-23.1 -> 25.9-26.5 pictures a second
#define SNDSIM_TRIES 20   //!< times pace() lets the thread go on 1 ms when it is not in translated code, and looks again

//! utime + stime (clock ticks) and the parent's pid from /proc/PID/task/TID/stat. 0 if the file is not one.
static int sndsim_stat(const char *stat, int *ppid, unsigned long long *ticks)
{
	const char *p = strrchr(stat, ')');
	*ppid = 0;
	*ticks = 0;
	if (!p)
		return 0;
	int f = 0, ok = 0;
	unsigned long long ut = 0, st = 0;
	for (p += 1; *p && f < 13; f++) {
		while (*p == ' ' || *p == '\n')
			p++;
		if (!*p)
			break;
		const char *e = p;
		while (*e && *e != ' ' && *e != '\n')
			e++;
		char t[32];
		size_t l = (size_t)(e - p);
		if (l >= sizeof t)
			l = sizeof t - 1;
		memcpy(t, p, l);
		t[l] = 0;
		// after the name: 0 state, 1 ppid, ..., 11 utime (field 14), 12 stime (field 15)
		if (f == 1)
			*ppid = atoi(t);
		else if (f == 11)
			ut = strtoull(t, NULL, 10);
		else if (f == 12) {
			st = strtoull(t, NULL, 10);
			ok = 1;
		}
		p = e;
	}
	if (ok)
		*ticks = ut + st;
	return ok;
}

//! Does this process environment (NUL-separated, `n` bytes) carry the stamp q1-proton puts on the game it starts: QUEST1_SNDSIM_PID=<pid>?
//! Steam's container reparents the game away from Proton's process, so q1-proton marks the game's environment instead.
static int sndsim_tagged(const char *env, size_t n, long pid)
{
	char need[48];
	int l = snprintf(need, sizeof need, "QUEST1_SNDSIM_PID=%ld", pid);
	const char *p = env, *end = env + n;
	while (p < end) {
		size_t l2 = strnlen(p, (size_t)(end - p));
		if ((int)l2 == l && !memcmp(p, need, (size_t)l))
			return 1;
		p += l2 + 1;
	}
	return 0;
}

//! Was the thread busy enough over SNDSIM_CORE seconds to be the simulation?
static int sndsim_hot(unsigned long long delta, long hz)
{
	return delta * 100 >= (unsigned long long)(SNDSIM_HOT * SNDSIM_CORE) * (unsigned long long)hz;
}

//! A file name that is Steam Audio's: phonon.dll or phonon_*.dll, any case.
static int sndsim_is_phonon_dll(const char *name)
{
	const char *b = strrchr(name, '/');
	b = b ? b + 1 : name;
	size_t n = strlen(b);
	return n >= 10 && !strncasecmp(b, "phonon", 6) && !strcasecmp(b + n - 4, ".dll");
}

//! Is this mapping one of our own aligned copies (pe_name in quest1_games_pe.h) of a file with one of these inodes? Named "<device>-<inode>-..." in hex.
static int sndsim_is_cached(const char *map, const unsigned long *ino, int n)
{
	for (int i = 0; i < n; i++) {
		char need[32];
		snprintf(need, sizeof need, "-%lx-", ino[i]);
		if (strstr(map, need))
			return 1;
	}
	return 0;
}

//! Is this mapping FEX's translated code that is not a module's cached copy: its JIT area, named [anon:FEXMemJIT] (test_sndsim.c)?
static int sndsim_is_jit(const char *map)
{
	return strstr(map, "FEXMemJIT") != NULL;
}
#endif
