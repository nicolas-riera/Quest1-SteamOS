// q1-memguard: when the headset runs out of memory, end the biggest app before everything freezes.
//
// 2026-12-01: the user streamed (Steam Link VR) with the dashboard and Chromium open; the whole stack froze and only
// the power button brought the headset back. The kernel log of that boot had nearly every thread in D state in
// bt_get / wait_on_page_bit_killable: program pages read back from storage again and again (docs/performance.md).
// Linux 4.4 has no PSI and the kernel's OOM killer only acts once nothing at all can be reclaimed, long after the
// headset stopped answering. Android has lmkd for that; Holo has nothing.
//
// Every half second this reads /proc/meminfo and /proc/vmstat. When MemAvailable stays under LOW_MB for LOW_S
// seconds and that is a danger (low_ends in q1_webtrim.h, since 2026-12-26), or stays under THRASH_MB while pages are read back from storage at THRASH_FAULTS a second or more on
// average over the last THRASH_S seconds (major faults, less those served by zram: see storage_faults), or that goes on for long with more available
// (mire_since in q1_webtrim.h, since 2026-12-27), it kills the biggest app (resident memory, at least
// VICTIM_MIN_MB). Apps are processes of flatpak apps (their exe under /app/: Chromium, Discover installs) and games
// from Steam's library (their exe under a steamapps/ folder) or from Encore (its engine runs them). An app's child processes go first (a Chromium tab is a
// process of its own: one tab goes, not the browser), the app's own process only when no child is big enough.
// With no app to end, the last resort is Steam's web UI (2026-12-12), once one of its renderers, the steamwebhelper
// processes that Chromium itself marks as the ones to end first (oom_score_adj 300 and more), is big enough. Its
// browser process is ended, and everything it started goes with it: Steam starts it again by itself within 5 s, a Steam
// Link VR stream goes on (68-71 fps meanwhile) and 860 MB come back at once. Until 2026-12-22 the renderer alone was
// ended: the browser that stayed then destroyed the overlays of the dead page, and SteamVR 2.19.3 crashed on it 5 times
// in ~26 with the dashboard shown (issue #12), 0 in 6 with the browser ended. On 2026-12-12 the
// headset froze with Steam, SteamVR and a stream only: nothing was an app, so nothing was ended. Steam itself,
// SteamVR, Monado, Meta's tracking, the desktop and the system are never ended: they are the headset.
//
// While memory is short (under 3/4 of THRASH_MB, or under twice that with storage faults at THRASH_FAULTS / 2 a
// second), one line every PRESSURE_LOG_S seconds goes to the kernel log, so that a freeze leaves its history in
// pstore. A Steam restart alone gives 500-700 faults/s with 1.5 GB available, and since vm.extra_free_kbytes (which
// MemAvailable subtracts, ~96 MB) an everyday stream with the dashboard dips to 156-161 MB: neither is worth a line.
// THRASH_FAULTS (2026-12-12): before the freeze of that day (old kernel) the same scenario peaked at 2288 major faults
// a second (zram's included) with 186 MB available; with the lazy ring trim, three stress cycles (Steam restart,
// stream, dashboard animated and clicked) never went past 996/s and never under 259 MB; five rounds of Chromium on
// YouTube over a stream and the dashboard went down to 191 MB, with storage faults never over ~450/s (2 s average)
// and the frame rate held. 700 storage faults/s held for 3 s under 200 MB is past anything a heavy but healthy load
// gave, and is acted on before the headset stops answering.
// Measured on the headset (2026-11-30/12-01): during a stream MemAvailable stays at 350-380 MB with 0-15 major
// faults a second, and dips to 110-163 MB for a moment as a stream starts or stops.
//
// Its memory is locked (mlockall) and it runs at a real-time priority so that it still runs while everything else
// waits for storage. What it does goes to the kernel log, which survives a reboot.
//
// It also puts Steam's and SteamVR's web UIs in a cgroup of their own and, when memory is short while the dashboard is
// hidden, has the kernel compress their memory into zram first (q1_webtrim.h, 2026-12-21).
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../vklayer-steamvr/quest1_logcap.h" // q1_log_enabled: quest1-log's switch
#include "q1_webtrim.h"

#ifndef LOW_MB
#define LOW_MB 80
#endif
#ifndef LOW_S
#define LOW_S 2
#endif
#ifndef THRASH_MB
#define THRASH_MB 200
#endif
#ifndef THRASH_FAULTS
#define THRASH_FAULTS 700
#endif
#ifndef THRASH_S
#define THRASH_S 3
#endif
#ifndef VICTIM_MIN_MB
#define VICTIM_MIN_MB 100
#endif
#ifndef RENDERER_MIN_ADJ
#define RENDERER_MIN_ADJ 300 // Chromium: renderers 300 and up; its browser 0, GPU and utility processes 200
#endif
#define PRESSURE_LOG_S 10
#define POLL_MS 500
#define WINDOW (THRASH_S * 1000 / POLL_MS) // samples in the major fault average
#define COOLDOWN_S 10 // after a kill: the victim's memory takes a moment to come back

static int kmsg = -1;

static void say(const char *fmt, ...)
{
	char line[512];
	va_list ap;
	va_start(ap, fmt);
	int n = snprintf(line, sizeof(line), "<4>q1-memguard: ");
	n += vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof(line) - 1)
		n = (int)sizeof(line) - 1;
	if (kmsg < 0 || write(kmsg, line, (size_t)n) < 0)
		fputs(line + 3, stderr);
}

//! The value of key (in kB) in an already-read /proc file, -1 if missing.
static long field(const char *text, const char *key)
{
	const char *p = strstr(text, key);
	return p ? strtol(p + strlen(key), NULL, 10) : -1;
}

static long read_into(const char *path, char *buf, size_t size);

//! Major faults that went to storage: all of them less zram's reads. 2026-12-12: Chromium on YouTube over a stream
//! and Steam's dashboard took swap to 1 GB (zram) with up to 7300 major faults in 2 s, 90-99 % of them zram's
//! (decompressed in memory, microseconds); the frame rate held, the files read from storage stayed under 450 a
//! second. The freezes were storage (threads in the block layer's tag wait): that is what is counted. With
//! vm.page-cluster 0 (holo-perf.sh) a swap fault is one zram read, so the subtraction is exact; a swap-in from the
//! swap file on userdata stays counted, it is storage.
static long storage_faults(long majfault)
{
	char path[32], buf[256];
	long zr = 0;
	for (int i = 0; i < 4; i++) {
		snprintf(path, sizeof(path), "/sys/block/zram%d/stat", i);
		if (read_into(path, buf, sizeof(buf)) > 0)
			zr += strtol(buf, NULL, 10);
	}
	return majfault - zr;
}

static long read_into(const char *path, char *buf, size_t size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t n = read(fd, buf, size - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = 0;
	return n;
}

static int is_app(int pid)
{
	char path[64], exe[512];
	snprintf(path, sizeof(path), "/proc/%d/exe", pid);
	ssize_t n = readlink(path, exe, sizeof(exe) - 1);
	if (n <= 0)
		return 0;
	exe[n] = 0;
	return !strncmp(exe, "/app/", 5) || strstr(exe, "/steamapps/") != NULL || strstr(exe, "/encore/engine/") != NULL;
}

static int oom_adj(int pid)
{
	char path[64], buf[32];
	snprintf(path, sizeof(path), "/proc/%d/oom_score_adj", pid);
	return read_into(path, buf, sizeof(buf)) > 0 ? atoi(buf) : 0;
}

//! The browser process of a web UI's renderer: up the parents (the zygote) while they are steamwebhelpers.
static int browser_of(int pid)
{
	static char status[4096];
	for (int depth = 0; depth < 4; depth++) {
		char path[64];
		snprintf(path, sizeof(path), "/proc/%d/status", pid);
		if (read_into(path, status, sizeof(status)) <= 0)
			break;
		const int parent = (int)field(status, "PPid:");
		snprintf(path, sizeof(path), "/proc/%d/status", parent);
		if (parent <= 1 || read_into(path, status, sizeof(status)) <= 0 ||
		    strncmp(status, "Name:\tsteamwebhelper\n", 21))
			break;
		pid = parent;
	}
	return pid;
}

//! Scan /proc once: under pressure this runs at real-time priority. A smaller app child still wins
//! over its browser, and any eligible app wins over Steam's UI renderer.
static int pick_victim(long *mb, char *comm, size_t comm_size)
{
	enum priority { NONE, RENDERER, APP, CHILD } best_priority = NONE;
	static char status[4096];
	DIR *d = opendir("/proc");
	struct dirent *e;
	int best = -1;
	long best_kb = 0;
	while (d && (e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0]))
			continue;
		int pid = atoi(e->d_name);
		char path[64];
		snprintf(path, sizeof(path), "/proc/%d/status", pid);
		if (read_into(path, status, sizeof(status)) <= 0)
			continue;
		long kb = field(status, "VmRSS:");
		if (kb <= ((long)VICTIM_MIN_MB << 10) || (best_priority == CHILD && kb <= best_kb))
			continue;

		enum priority priority;
		if (is_app(pid))
			priority = is_app((int)field(status, "PPid:")) ? CHILD : APP;
		else if (best_priority <= RENDERER && !strncmp(status, "Name:\tsteamwebhelper\n", 21) &&
		         oom_adj(pid) >= RENDERER_MIN_ADJ)
			priority = RENDERER;
		else
			continue;
		if (priority < best_priority || (priority == best_priority && kb <= best_kb))
			continue;
		best_priority = priority;
		best = pid;
		best_kb = kb;
		const char *name = strstr(status, "Name:");
		if (name) {
			name += 5;
			while (*name == ' ' || *name == '\t')
				name++;
			size_t i = 0;
			while (name[i] && name[i] != '\n' && i + 1 < comm_size) {
				comm[i] = name[i];
				i++;
			}
			comm[i] = 0;
		}
	}
	if (d)
		closedir(d);
	if (best_priority == RENDERER) {
		best = browser_of(best);
		snprintf(comm, comm_size, "steamwebhelper (Steam's web UI)");
	}
	*mb = best_kb >> 10;
	return best;
}

static int write_str(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	const ssize_t n = write(fd, s, strlen(s));
	close(fd);
	return n == (ssize_t)strlen(s) ? 0 : -1;
}

//! Writes mb megabytes to a cgroup's memory.low unless it holds them already.
static void set_low(const char *cgroup, long mb)
{
	char path[256], val[32];
	snprintf(path, sizeof(path), "%s/memory.low", cgroup);
	if (read_into(path, val, sizeof(val)) < 0 || atoll(val) == (long long)mb << 20)
		return;
	snprintf(val, sizeof(val), "%lld", (long long)mb << 20);
	write_str(path, val);
}

//! In a child: brings a cgroup's memory (its memory.current, `used` now) down to `high`, by writers side by side at a normal priority. A write of
//! memory.high under the usage reclaims down to it there and then, in the writer.
static void reclaim_to(const char *current, const char *memory_high, long long used, long long high, int writers)
{
	const struct sched_param normal = {.sched_priority = 0};
	sched_setscheduler(0, SCHED_OTHER, &normal);
	setpriority(PRIO_PROCESS, 0, 10);
	// a game's step is large: several writers, each on a CPU of its own, share it in small ones and look at the usage
	// before each. In one write each they went far past it: 700 MB to 4 instead of 300 (2026-12-25)
	const long long step = (long long)WEBTRIM_STEP_MB << 20;
	char val[64];
	pid_t other = 1;
	for (int i = 1; i < writers && other > 0; i++)
		other = fork();
	for (long long left = (used - high) / writers; left > 0 && read_into(current, val, sizeof(val)) > 0; left -= step) {
		const long long now = atoll(val);
		if (now <= high)
			break;
		snprintf(val, sizeof(val), "%lld", now - step > high ? now - step : high);
		write_str(memory_high, val);
	}
	if (other == 0)
		_exit(0);
	while (wait(NULL) > 0)
		;
}

static int is_alive(long pid)
{
	return kill((pid_t)pid, 0) == 0 || errno != ESRCH;
}

static int web_gaming, web_hidden; //!< what webtrim() saw last
static int web_braked_s;	   //!< the seconds that this game's own memory has been held back

//! The web UIs' processes, ended together (webaway_ends in q1_webtrim.h).
static void end_web_uis(long avail_mb, double rate)
{
	int n = 0;
	unlink(WEBAWAY_ASKED);
	const int fd = open(WEBAWAY_FILE, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0)
		return; // they would be back at once
	close(fd);
	for (size_t u = 0; u < sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS); u++) {
		char path[192], procs[8192];
		if (strcmp(WEBTRIM_UNITS[u].group, "webui"))
			continue;
		snprintf(path, sizeof(path), WEBTRIM_SLICE "%s/webui/cgroup.procs", WEBTRIM_UNITS[u].unit);
		if (read_into(path, procs, sizeof(procs)) <= 0)
			continue;
		for (char *pid = strtok(procs, "\n"); pid; pid = strtok(NULL, "\n"))
			n += atoi(pid) > 1 && kill((pid_t)atoi(pid), SIGKILL) == 0;
	}
	say("%ld MB available, %.0f storage faults/s: the web UIs make room for a game, %d processes ended until it is over or the dashboard is opened\n", avail_mb,
	    rate, n);
}

//! Once a second (q1_webtrim.h): the web UIs' processes into their own cgroup, its protection while the dashboard is
//! shown, and a step of its trimming if memory is short while it is hidden.
static void webtrim(double t, long avail_mb)
{
	static double hidden_since;
	static int trimming[sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS)];
	static pid_t reclaimer[sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS)];
	static int gaming, braking;
	static pid_t braker;
	const int hidden = access(WEBTRIM_FLAG, F_OK) == 0;
	hidden_since = hidden ? (hidden_since ? hidden_since : t) : 0;
	char asked[16], game[16];
	const char *const a = read_into(WEBTRIM_WANTED, asked, sizeof(asked)) > 0 ? asked : NULL;
	long wanted = webtrim_wanted(a, a && read_into(WEBTRIM_GAME_PID, game, sizeof(game)) > 0 ? game : NULL, is_alive);
	for (size_t u = 0; u < sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS); u++) {
		const struct webtrim_unit *w = &WEBTRIM_UNITS[u];
		char base[128], path[192], procs[12288], val[64];
		snprintf(base, sizeof(base), WEBTRIM_SLICE "%s", w->unit);
		snprintf(path, sizeof(path), "%s/main/cgroup.procs", base);
		long got = read_into(path, procs, sizeof(procs) / 2);
		if (got < 0)
			continue; // stopped, or a unit that does not delegate (an older install)
		// and those of its ExecStartPre/Post commands, which systemd keeps in ".control": vrwebhelper is started by
		// the dashboard unit's `vrdash show`
		snprintf(path, sizeof(path), "%s/.control/cgroup.procs", base);
		long more = read_into(path, procs + got, sizeof(procs) / 4);
		got += more > 0 ? more : 0;
		procs[got] = 0;
		for (size_t i = 0; i < sizeof(w->also) / sizeof(*w->also) && w->also[i]; i++) {
			snprintf(path, sizeof(path), WEBTRIM_SLICE "%s/cgroup.procs", w->also[i]);
			more = read_into(path, procs + got, sizeof(procs) - (size_t)got);
			got += more > 0 ? more : 0;
			procs[got] = 0;
		}
		snprintf(path, sizeof(path), "%s/%s", base, w->group);
		if (mkdir(path, 0755) < 0 && errno != EEXIST)
			continue;
		// the memory controller for the subgroups: allowed since the unit's own cgroup holds no process (all in main)
		snprintf(path, sizeof(path), "%s/cgroup.subtree_control", base);
		if (read_into(path, val, sizeof(val)) < 0 || (!strstr(val, "memory") && write_str(path, "+memory") < 0))
			continue;
		snprintf(path, sizeof(path), "%s/%s/cgroup.procs", base, w->group);
		for (char *pid = strtok(procs, "\n"); pid; pid = strtok(NULL, "\n")) {
			char link[32], exe[512];
			snprintf(link, sizeof(link), "/proc/%s/exe", pid);
			const ssize_t n = readlink(link, exe, sizeof(exe) - 1);
			if (n <= 0)
				continue;
			exe[n] = 0;
			if (webtrim_is_web(exe, w->exe))
				write_str(path, pid);
			if (wanted <= 0 && u == 0) { // Steam's own processes: a game among them?
				char args[4096];
				snprintf(link, sizeof(link), "/proc/%s/cmdline", pid);
				const long size = read_into(link, args, sizeof(args));
				if (size > 0 && webtrim_is_game(args, (size_t)size))
					wanted = WEBTRIM_GAME_MB;
			}
		}
		snprintf(path, sizeof(path), "%s/%s", base, w->group);
		set_low(path, hidden ? w->hidden_low_mb : w->low_mb);
		snprintf(path, sizeof(path), "%s/main", base);
		set_low(path, w->main_low_mb);
		if (w->unit_low_mb)
			set_low(base, w->unit_low_mb);
		char high_path[192];
		snprintf(high_path, sizeof(high_path), "%s/%s/memory.high", base, w->group);
		snprintf(path, sizeof(path), "%s/%s/memory.current", base, w->group);
		if (read_into(path, val, sizeof(val)) < 0)
			continue;
		if (reclaimer[u] > 0 && waitpid(reclaimer[u], NULL, WNOHANG) != 0)
			reclaimer[u] = 0;
		if (reclaimer[u] > 0)
			continue;
		const long long used = atoll(val);
		// one step as a game starts, seen or not: SteamVR hides the dashboard at the game's first picture, when it has loaded
		const long long high = webtrim_step(hidden || (wanted > 0 && !gaming), hidden ? t - hidden_since : 0, avail_mb,
						   used, wanted > 0 ? w->game_keep_mb : w->keep_mb, wanted);
		if ((high >= 0) != trimming[u]) {
			trimming[u] = high >= 0;
			say("%s: web UI %s (%lld MB, %ld MB available)\n", w->unit,
			    trimming[u] ? wanted > 0 ? "trimmed for a game" : "trimmed, memory is short and the dashboard hidden"
					: "no longer trimmed", used >> 20,
			    avail_mb);
		}
		if (high < 0)
			continue;
		// In a child, since this process is real time. The limit goes right after, so that the UI's own allocations are never held back.
		const pid_t pid = fork();
		if (pid == 0) {
			reclaim_to(path, high_path, used, high, wanted > 0 ? WEBTRIM_GAME_WRITERS : 1);
			_exit(write_str(high_path, "max") == 0 ? 0 : 1);
		}
		reclaimer[u] = pid > 0 ? pid : 0;
	}
	static pid_t dropper;
	if (dropper > 0 && waitpid(dropper, NULL, WNOHANG) != 0)
		dropper = 0;
	if (wanted > 0 && !gaming && dropper <= 0) {
		say("a game starts: the file cache is given back (%ld MB available)\n", avail_mb);
		dropper = fork();
		if (dropper == 0) {
			const struct sched_param normal = {.sched_priority = 0};
			sched_setscheduler(0, SCHED_OTHER, &normal);
			_exit(write_str(WEBTRIM_DROP, "1") == 0 ? 0 : 1);
		}
	}
	gaming = web_gaming = wanted > 0;
	web_hidden = hidden;
	web_braked_s = gaming && hidden ? web_braked_s + (braking != 0) : 0;

	// a game's own cold pages (gamebrake_high): the limit stays until there is room again
	const char *const main_high = WEBTRIM_SLICE "steam.service/main/memory.high", *const main_used = WEBTRIM_SLICE "steam.service/main/memory.current";
	char val[64];
	if (braker > 0 && waitpid(braker, NULL, WNOHANG) != 0)
		braker = 0;
	if (braker > 0 || read_into(main_used, val, sizeof(val)) < 0)
		return;
	const long long used = atoll(val), high = gamebrake_high(braking, wanted, avail_mb, used);
	if ((high >= 0) != braking) {
		braking = high >= 0;
		say("a game's own memory %s (%lld MB, %ld MB available)\n", braking ? "makes room" : "is left alone again", used >> 20, avail_mb);
		if (!braking)
			write_str(main_high, "max");
	}
	if (high < 0)
		return;
	braker = fork(); // (a child: the writer is the one that reclaims)
	if (braker == 0) {
		reclaim_to(main_used, main_high, used, high, 2);
		snprintf(val, sizeof(val), "%lld", high);
		_exit(write_str(main_high, val) == 0 ? 0 : 1);
	}
}

static double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

int main(void)
{
	static char meminfo[4096], vmstat[16384];
	// with `quest1-log off` to stderr only, which that switch keeps out of the journal (device/q1-log.py)
	kmsg = q1_log_enabled(Q1_LOG_CONF) ? open("/dev/kmsg", O_WRONLY | O_CLOEXEC) : -1;
	if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0)
		say("mlockall failed, running anyway\n");
	struct sched_param sp = {.sched_priority = 1};
	sched_setscheduler(0, SCHED_FIFO, &sp);

	say("watching: MemAvailable under %d MB for %d s, under %d MB with %d storage faults/s for %d s, or under %d MB with %d for %d s\n", LOW_MB, LOW_S,
	    THRASH_MB, THRASH_FAULTS, THRASH_S, MIRE_MB, MIRE_FAULTS, MIRE_S);
	write_str(WEBTRIM_SLICE "steam.service/main/memory.high", "max"); // (one before this ended with a game held back)
	double low_since = 0, thrash_since = 0, mire = 0, quiet_until = 0, logged_at = 0, web_kept_until = 0;
	double win_t[WINDOW] = {0};
	long win_f[WINDOW] = {0};
	unsigned int n = 0;
	int nothing_logged = 0, web_away = 0;
	unlink(WEBAWAY_FILE); // (one before this ended while a game ran)
	for (;;) {
		usleep(POLL_MS * 1000);
		if (read_into("/proc/meminfo", meminfo, sizeof(meminfo)) <= 0 ||
		    read_into("/proc/vmstat", vmstat, sizeof(vmstat)) <= 0)
			continue;
		const double t = now_s();
		const long avail_mb = field(meminfo, "MemAvailable:") >> 10;
		const long faults = storage_faults(field(vmstat, "\npgmajfault "));
		// storage faults a second over the last THRASH_S seconds (a thrash comes in bursts: 0.5 s samples dip)
		const unsigned int old = n >= WINDOW ? n % WINDOW : 0;
		const double rate = n && t > win_t[old] ? (faults - win_f[old]) / (t - win_t[old]) : 0;
		win_t[n % WINDOW] = t;
		win_f[n % WINDOW] = faults;
		n++;
		if (n % 2 == 0)
			webtrim(t, avail_mb);

		low_since = avail_mb < LOW_MB ? (low_since ? low_since : t) : 0;
		thrash_since = avail_mb < THRASH_MB ? (thrash_since ? thrash_since : t) : 0;
		const int low = low_since && low_ends(t - low_since, LOW_S, field(meminfo, "SwapFree:") >> 10, rate);
		const int thrash = thrash_since && t - thrash_since >= THRASH_S && n >= WINDOW && rate >= THRASH_FAULTS;
		mire = n >= WINDOW ? mire_since(mire, t, avail_mb, rate) : 0;
		const int mired = mire && t - mire >= MIRE_S;
		if ((avail_mb < THRASH_MB * 3 / 4 || (avail_mb < 2 * THRASH_MB && rate >= THRASH_FAULTS / 2)) &&
		    t - logged_at >= PRESSURE_LOG_S) {
			say("pressure: %ld MB available, swap %ld MB used, %.0f storage faults/s (%d s average)\n", avail_mb,
			    (field(meminfo, "SwapTotal:") - field(meminfo, "SwapFree:")) >> 10, rate, THRASH_S);
			logged_at = t;
		}
		const int asked = web_away && access(WEBAWAY_ASKED, F_OK) == 0; // (vrwebhelper.sh takes that file away)
		if (web_away && (asked || !web_gaming || !web_hidden)) {
			unlink(WEBAWAY_FILE);
			web_away = 0;
			web_kept_until = asked ? t + WEBAWAY_KEPT_S : 0;
			say("%s: the web UIs start again (%ld MB available)\n", asked ? "the menu is asked for" : "the game is over", avail_mb);
		}
		if (t < quiet_until)
			continue;
		if (webaway_ends(web_gaming, web_hidden, web_away || t < web_kept_until, avail_mb, thrash_since && n >= WINDOW ? t - thrash_since : 0,
				 rate, web_braked_s, low || thrash || mired)) {
			end_web_uis(avail_mb, rate);
			web_away = 1;
			low_since = thrash_since = mire = 0;
			quiet_until = t + WEBAWAY_COOLDOWN_S;
			continue;
		}
		if (!low && !thrash && !mired)
			continue;

		char comm[64] = "?";
		long mb = 0;
		int pid = pick_victim(&mb, comm, sizeof(comm));
		if (pid < 0) {
			if (!nothing_logged++)
				say("%ld MB available, %.0f storage faults/s: nothing of %d MB or more to end\n", avail_mb, rate,
				    VICTIM_MIN_MB);
			quiet_until = t + COOLDOWN_S;
			continue;
		}
		nothing_logged = 0;
		if (kill(pid, SIGKILL) == 0) {
			say("%ld MB available, %.0f storage faults/s: ended %s (pid %d, %ld MB resident)\n", avail_mb, rate, comm,
			    pid, mb);
			// Encore tells the user why a game went (src/questgames, encore/ending.h): by its time, SteamVR kills with the same signal
			FILE *f = fopen("/run/q1-memguard-ended", "we");
			if (f) {
				fprintf(f, "%d\n", pid);
				fclose(f);
			}
		}
		low_since = thrash_since = mire = 0;
		quiet_until = t + COOLDOWN_S;
	}
}
