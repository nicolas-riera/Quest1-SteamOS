/* gamescopeid: LD_PRELOAD shim for Steam's Plat_IsGamescope() (libtier0_s.so), which is just
 * getenv("GAMESCOPE_WAYLAND_DISPLAY") != "". The Steam UI's quick menu shows its Performance tab inside VR only
 * when the web UI's IN_GAMESCOPE is true (steamui.js, QuickAccess tabs: `(!IsAnyVRWindow || IN_GAMESCOPE)`), and
 * steamui.so computes IN_GAMESCOPE from that one call (the "&IN_GAMESCOPE=true" config parameter). Setting the
 * variable for the whole client is not an option: the 40-odd other callers then take gamescope paths (Remote Play's
 * capture reads gamescope's PipeWire node instead of the ScreenCast portal, wayland init, X atoms...). So only the
 * call sites listed here answer yes, every other caller gets libtier0's real answer.
 *
 * That call site is found by the calls around it (config_site.h), so that a client update does not lose it.
 * GAMESCOPEID_TRUE=mod:hexoff[,...]  these call sites (module basename : return address offset in module) get 1 instead
 * GAMESCOPEID_LOG=<file>             log each distinct caller (module:offset, process, answer) once
 *
 * Whether a call site is listed is worked out once and kept by return address: Steam's browser process calls this
 * often enough on its main thread that the dladdr, snprintf and getenv of each call were 3 % of that thread's samples
 * (perf, 2026-12-04). Unlisted call sites still get libtier0's answer at each call.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config_site.h"

static void *seen[256];
static int nseen;

//! call sites already looked at (open addressing by return address): the address, with bit 0 set when it is listed
//! (aarch64 return addresses are 4-byte aligned)
#define SITES 512
static _Atomic uintptr_t sites[SITES];

static int log_on(void)
{
	static int on = -1;
	if (on < 0)
		on = getenv("GAMESCOPEID_LOG") != NULL;
	return on;
}

static unsigned char real_answer(void)
{
	static unsigned char (*real)(void);
	if (!real)
		real = (unsigned char (*)(void))dlsym(RTLD_NEXT, "Plat_IsGamescope");
	return real ? real() : 0;
}

//! Whether ret is the call that gives the web UI its IN_GAMESCOPE (config_site.h); steamui.so's GOT is bound at its load
static int in_gamescope_site(void *ret, const Dl_info *di)
{
#ifdef __aarch64__
	const char *s = strrchr(di->dli_fname, '/');
	if (strcmp(s ? s + 1 : di->dli_fname, "steamui.so"))
		return 0;
	const uint32_t *end = (const uint32_t *)ret - 1;
	for (const uint32_t *p = end - 1; p >= end - CONFIG_SITE_BACK && (const void *)p > di->dli_fbase; p--) {
		const uintptr_t stub = insn_bl_target(*p, (uintptr_t)p);
		Dl_info in;
		if (!stub || !dladdr((void *)stub, &in) || in.dli_fbase != di->dli_fbase)
			continue;
		const uintptr_t slot = insn_plt_slot((const uint32_t *)stub, stub);
		if (!slot || !dladdr((void *)slot, &in) || in.dli_fbase != di->dli_fbase)
			continue;
		// by name: libtier0_s.so is not in the global scope, where dlsym would look for it
		if (dladdr(*(void *const *)slot, &in) && in.dli_sname && !strcmp(in.dli_sname, "Plat_ShouldUseSteamDeckClientBranch"))
			return 1;
	}
#else
	(void)ret, (void)di;
#endif
	return 0;
}

static unsigned char impl(void *ret) __attribute__((noinline));
static unsigned char impl(void *ret)
{
	Dl_info di;
	char key[256] = "?";
	int answer = 0;
	const char *list = getenv("GAMESCOPEID_TRUE");
	if (dladdr(ret, &di) && di.dli_fname) {
		answer = !list && in_gamescope_site(ret, &di);
		const char *s = strrchr(di.dli_fname, '/');
		snprintf(key, sizeof key, "%s:%lx", s ? s + 1 : di.dli_fname, (unsigned long)((char *)ret - (char *)di.dli_fbase));
	}
	size_t kl = strlen(key);
	for (const char *p = list ? list : ""; *p;) {
		const char *e = strchr(p, ',');
		size_t tl = e ? (size_t)(e - p) : strlen(p);
		if (tl == kl && !strncmp(p, key, tl))
			answer = 1;
		p += tl + (e ? 1 : 0);
	}
	const int listed = answer;
	if (!answer)
		answer = real_answer();
	unsigned h = (unsigned)(((uintptr_t)ret >> 2) % SITES);
	for (unsigned k = 0; k < 8; k++) {
		uintptr_t expected = 0;
		if (atomic_compare_exchange_strong(&sites[(h + k) % SITES], &expected, (uintptr_t)ret | (listed ? 1 : 0)) ||
		    (expected & ~(uintptr_t)3) == (uintptr_t)ret)
			break;
	}
	const char *log = getenv("GAMESCOPEID_LOG");
	if (log) {
		int i;
		for (i = 0; i < nseen; i++)
			if (seen[i] == ret)
				break;
		if (i == nseen && nseen < 256) {
			seen[nseen++] = ret;
			int fd = open(log, O_WRONLY | O_APPEND | O_CREAT, 0644);
			if (fd >= 0) {
				char line[512], exe[128] = "?";
				ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
				if (n > 0)
					exe[n] = 0;
				int l = snprintf(line, sizeof line, "%s pid %d %s -> %d\n", key, getpid(), strrchr(exe, '/') ? strrchr(exe, '/') + 1 : exe, answer);
				if (write(fd, line, l) < 0) {}
				close(fd);
			}
		}
	}
	return (unsigned char)answer;
}

unsigned char Plat_IsGamescope(void)
{
	void *ret = __builtin_return_address(0);
	unsigned h = (unsigned)(((uintptr_t)ret >> 2) % SITES);
	if (!log_on())
		for (unsigned k = 0; k < 8; k++) {
			uintptr_t v = atomic_load(&sites[(h + k) % SITES]);
			if ((v & ~(uintptr_t)3) == (uintptr_t)ret)
				return (v & 1) ? 1 : real_answer();
			if (!v)
				break;
		}
	return impl(ret);
}
