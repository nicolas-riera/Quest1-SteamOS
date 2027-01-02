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
// hidden, or while a game wants memory and the dashboard has stayed shown since that game started, has the kernel
// compress their memory into zram first (q1_webtrim.h, 2026-12-21, 2026-12-27).
//
// Beside a game, Steam's or Encore's, both web UIs stand still while the dashboard is hidden (q1_menuhold.h, 2026-12-27), and what
// SteamVR holds without touching it is compressed once (q1_vrcold.h).
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../vklayer-steamvr/quest1_logcap.h" // q1_log_enabled: quest1-log's switch
#include "q1_menuhold.h"
#include "q1_prefetch.h"
#include "q1_hoard.h"
#include "q1_vrcold.h"
#include "q1_webtrim.h"

#ifndef LOW_MB
#define LOW_MB 80
#endif
#ifndef LOW_S
#define LOW_S 2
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

// The first process of that name, -1 none
static int named(const char *name)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	int pid = -1;
	while (d && pid < 0 && (e = readdir(d))) {
		char path[64], comm[32];
		if (!isdigit((unsigned char)e->d_name[0]))
			continue;
		snprintf(path, sizeof(path), "/proc/%d/comm", atoi(e->d_name));
		if (read_into(path, comm, sizeof(comm)) > 0 && !strncmp(comm, name, strlen(name)) && comm[strlen(name)] == '\n')
			pid = atoi(e->d_name);
	}
	if (d)
		closedir(d);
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

static int menus_held; // (q1_menuhold.h)
static int short_asked; // a game needs nearly all the memory there is (short_step): its limits hold from then on, not from when WEBTRIM_SHORT has begun
static double panel_until; // SteamVR's page alone goes on until then (menuhold_wake_panel), 0: it does not
static double panel_since; // and since when
static int game_pictured; // the game has had a picture (menuhold_pictured)
static int game_played;   // and shows them steadily (menuhold_loads)
static pid_t noter;    // the child that notes what they had in memory (menus_stop)
static struct noted {
	struct prefetch what;
	struct prefetch_run runs[PREFETCH_RUNS];
} *had; // shared with that child

//! Whether that child is still at it.
static int menus_noting(void)
{
	if (noter > 0 && waitpid(noter, NULL, WNOHANG) != 0)
		noter = 0;
	return noter > 0;
}

//! The pages of both web UIs that are in memory now.
static void menus_note(struct prefetch *to)
{
	to->n = to->files = 0;
	to->pages = 0;
	for (size_t u = 0; u < sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS); u++) {
		char path[192], procs[4096];
		snprintf(path, sizeof(path), WEBTRIM_SLICE "%s/%s/cgroup.procs", WEBTRIM_UNITS[u].unit, WEBTRIM_UNITS[u].group);
		if (!WEBTRIM_UNITS[u].keep_mb || read_into(path, procs, sizeof(procs)) <= 0)
			continue;
		for (char *pid = strtok(procs, "\n"); pid; pid = strtok(NULL, "\n"))
			prefetch_note(to, atoi(pid));
	}
}

//! The major faults so far of a web UI's processes.
static long long menus_faults(enum menuhold_page page)
{
	char path[192], procs[4096], stat[1024];
	long long sum = 0;
	snprintf(path, sizeof(path), WEBTRIM_SLICE "%s/webui/cgroup.procs", page == MENUHOLD_STEAM ? "steam.service" : "quest1-frame-dashboard.service");
	if (read_into(path, procs, sizeof(procs)) <= 0)
		return 0;
	for (char *pid = strtok(procs, "\n"); pid; pid = strtok(NULL, "\n")) {
		snprintf(path, sizeof(path), "/proc/%s/stat", pid);
		if (read_into(path, stat, sizeof(stat)) > 0)
			sum += menuhold_faults(stat);
	}
	return sum;
}

//! pictured: SteamVR's page stands still too; without a picture of the game's yet it goes on, until unpictured_until at most
static void menus_stop(long avail_mb, int pictured, double t, double unpictured_until)
{
	menus_held = 1;
	const int n = pictured ? menuhold_signal(SIGSTOP) : menuhold_signal_to(MENUHOLD_STEAM, MENUHOLD_STEAM, SIGSTOP);
	panel_since = t;
	panel_until = pictured ? 0 : unpictured_until;
	if (!had) {
		struct noted *const m = mmap(NULL, sizeof(*m), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
		if (m == MAP_FAILED)
			return;
		had = m;
		had->what.run = had->runs;
	}
	had->what.n = 0;
	// in a child, since this process is real time: it reads the map of every page of up to 20 processes. Their memory is not taken down
	// to MENUHOLD_KEEP_MB before it is done (webtrim)
	noter = fork();
	if (noter == 0) {
		const struct sched_param normal = {.sched_priority = 0};
		sched_setscheduler(0, SCHED_OTHER, &normal);
		setpriority(PRIO_PROCESS, 0, 10);
		menus_note(&had->what);
		say("the menus' web UIs stand still beside a game (%d processes, %ld MB in memory, %ld MB available)\n", n, had->what.pages >> 8, avail_mb);
		_exit(0);
	}
}

static void menus_go_on(long avail_mb)
{
	menus_held = 0;
	panel_until = 0; // (both go on, for longer than a panel needs)
	const int n = menuhold_signal(SIGCONT);
	if (menus_noting()) // not done yet, so nothing was taken from them either: there is nothing to read back
		kill(noter, SIGKILL);
	else if (had)
		prefetch_start(&had->what);
	say("the menus' web UIs go on (%d processes, %ld MB available)\n", n, avail_mb);
}

//! Ends the graphics process of Steam's stopped web UI, if it is the browser's first (q1_menuhold.h).
static void menus_gpudrop(long avail_mb)
{
	char procs[4096];
	if (read_into(WEBTRIM_SLICE "steam.service/webui/cgroup.procs", procs, sizeof(procs)) <= 0)
		return;
	long long browser = 0, gpu = 0;
	int gpu_pid = 0;
	for (char *pid = strtok(procs, "\n"); pid; pid = strtok(NULL, "\n")) {
		char path[32], args[8192], stat[1024];
		snprintf(path, sizeof(path), "/proc/%s/cmdline", pid);
		const long size = read_into(path, args, sizeof(args));
		snprintf(path, sizeof(path), "/proc/%s/stat", pid);
		if (size <= 0 || read_into(path, stat, sizeof(stat)) <= 0)
			continue;
		if (gpudrop_is_gpu(args, (size_t)size)) {
			gpu = gpudrop_start(stat);
			gpu_pid = atoi(pid);
		} else if (gpudrop_is_browser(args, (size_t)size) && strstr(args, "steamwebhelper")) {
			const long long at = gpudrop_start(stat);
			browser = !browser || at < browser ? at : browser;
		}
	}
	if (gpu_pid > 0 && gpudrop_is_first(browser, gpu, sysconf(_SC_CLK_TCK)) && kill(gpu_pid, SIGKILL) == 0)
		say("the graphics process of Steam's web UI ended beside a game (pid %d, %ld MB available)\n", gpu_pid, avail_mb);
}

static double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

//! Somebody has asked for a panel of SteamVR's (menuhold_wake_panel): its page goes on for a moment, or is not stopped before that.
static void menus_panel(void)
{
	if (access(MENUHOLD_WAKE_PANEL, F_OK) != 0)
		return;
	unlink(MENUHOLD_WAKE_PANEL);
	game_pictured = 1; // (or the lenses were moved: then "Next up" is seen to by the wake alone, as before)
	panel_since = now_s();
	panel_until = panel_since + MENUHOLD_PANEL_S;
	if (menus_held)
		say("SteamVR's web UI goes on for a panel (%d processes)\n", menuhold_signal_to(MENUHOLD_STEAMVR, MENUHOLD_STEAMVR, SIGCONT));
}

//! Waits for ms, or while the menus stand still until the dashboard's flag goes or somebody has woken them: they are not to wait for the next
//! look. Whether that is so. Any other file that comes or goes there does not end the wait: the storage's faults a second are taken over WINDOW
//! looks, and a few that came early made one burst look like a thrash.
static int menus_wait(int ms)
{
	static int fd = -1, watch = -1;
	if (fd < 0)
		fd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	if (fd >= 0 && watch < 0) // (/run/user/1000 comes with the session)
		watch = inotify_add_watch(fd, "/run/user/1000", IN_CREATE | IN_DELETE | IN_ONLYDIR);
	if (!menus_held || watch < 0) {
		usleep((useconds_t)ms * 1000);
		return 0;
	}
	const double end = now_s() + ms / 1e3;
	for (double left = ms / 1e3; left > 0; left = end - now_s()) {
		struct pollfd p = {fd, POLLIN, 0};
		if (poll(&p, 1, (int)(left * 1e3) + 1) <= 0)
			return 0;
		char events[4096];
		while (read(fd, events, sizeof(events)) > 0) {
		}
		menus_panel();
		if (access(MENUHOLD_WAKE, F_OK) == 0 || access(WEBTRIM_FLAG, F_OK) != 0)
			return 1;
	}
	return 0;
}

//! SteamVR's own memory that it does not touch, beside a game (q1_vrcold.h).
static void vrcold(double t, int a_game, long avail_mb)
{
	static double since, last = -1;
	static pid_t packer;
	const char *const current = WEBTRIM_SLICE VRCOLD_UNIT "/memory.current", *const high_path = WEBTRIM_SLICE VRCOLD_UNIT "/memory.high";
	char val[64];
	since = a_game ? (since ? since : t) : 0;
	if (!a_game)
		last = -1;
	if (packer > 0 && waitpid(packer, NULL, WNOHANG) != 0)
		packer = 0;
	if (packer > 0 || !a_game || read_into(current, val, sizeof(val)) < 0)
		return;
	const long long used = atoll(val), high = vrcold_high(t - since, last < 0 ? -1 : t - last, used);
	if (high < 0)
		return;
	last = t;
	say("SteamVR's memory that it leaves alone is packed beside a game (%lld MB, %ld MB available)\n", used >> 20, avail_mb);
	packer = fork(); // (as for the web UIs: this process is real time)
	if (packer == 0) {
		reclaim_to(current, high_path, used, high, 1);
		_exit(write_str(high_path, "max") == 0 ? 0 : 1);
	}
}

//! Once a second (q1_webtrim.h): the web UIs' processes into their own cgroup, its protection while the dashboard is
//! shown, and a step of its trimming if memory is short while it is hidden, or while a game wants memory and the
//! dashboard has stayed shown since that game started.
static void webtrim(double t, long avail_mb)
{
	static double hidden_since;
	static int trimming[sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS)];
	static pid_t reclaimer[sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS)];
	static int gaming, braking;
	static pid_t braker;
	static int seen_hidden;
	static int was_game;
	static double left_alone; // since when the dashboard is hidden and nobody has woken the web UIs
	const int hidden = access(WEBTRIM_FLAG, F_OK) == 0;
	hidden_since = hidden ? (hidden_since ? hidden_since : t) : 0;
	char asked[16], game[16];
	const char *const a = read_into(WEBTRIM_WANTED, asked, sizeof(asked)) > 0 ? asked : NULL;
	long wanted = webtrim_wanted(a, a && read_into(WEBTRIM_GAME_PID, game, sizeof(game)) > 0 ? game : NULL, is_alive);
	int a_game = wanted > 0; // Encore's says so itself, one that Steam starts is looked for below
	for (size_t u = 0; u < sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS); u++) {
		const struct webtrim_unit *w = &WEBTRIM_UNITS[u];
		char base[128], path[192], procs[12288], val[64];
		snprintf(base, sizeof(base), WEBTRIM_SLICE "%s", w->unit);
		snprintf(path, sizeof(path), "%s/main/cgroup.procs", base);
		long got = read_into(path, procs, sizeof(procs) / 2);
		if (got < 0) {
			if (u == 0) { // Steam's unit is gone: a game it started is gone with it
				seen_hidden = webtrim_seen_hidden(seen_hidden, wanted > 0, was_game, hidden);
				was_game = wanted > 0;
			}
			continue; // stopped, or a unit that does not delegate (an older install)
		}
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
		if (u == 0) { // a game Steam started, before the cgroup steps that can stop this unit's trim
			if (wanted <= 0) {
				char scan[12288];
				memcpy(scan, procs, (size_t)got + 1);
				for (char *pid = strtok(scan, "\n"); pid; pid = strtok(NULL, "\n")) {
					char link[32], args[4096];
					snprintf(link, sizeof(link), "/proc/%s/cmdline", pid);
					const long size = read_into(link, args, sizeof(args));
					if (size > 0 && webtrim_is_game(args, (size_t)size)) {
						wanted = WEBTRIM_GAME_MB;
						a_game = 1;
						break;
					}
				}
			}
			seen_hidden = webtrim_seen_hidden(seen_hidden, wanted > 0, was_game, hidden);
			was_game = wanted > 0;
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
		const int panel = panel_until && !strcmp(w->exe, "vrwebhelper"); // (it draws one: not while it stands still)
		const long keep_mb = !w->keep_mb ? 0 : panel ? w->game_keep_mb : menus_held && !menus_noting() ? MENUHOLD_KEEP_MB : wanted > 0 ? w->game_keep_mb : w->keep_mb;
		// a game keeps the menus trimmed while the dashboard has stayed shown since it started. Shown again after
		// a hide, the player asked for them, and the trim stops.
		const long long high = webtrim_step(webtrim_trim_now(hidden, wanted, seen_hidden),
						   hidden ? t - hidden_since : 0, avail_mb, used, keep_mb, wanted);
		if ((high >= 0) != trimming[u]) {
			trimming[u] = high >= 0;
			say("%s: web UI %s (%lld MB, %ld MB available)\n", w->unit,
			    trimming[u] ? wanted > 0 ? "trimmed for a game" : "trimmed, memory is short and the dashboard hidden"
					: "no longer trimmed",
			    used >> 20, avail_mb);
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
	gaming = wanted > 0;

	// a game that needs nearly all there is (short_step)
	static pid_t changer;
	static enum short_run run;
	static int cut;
	static double last_game;
	const int is_short = access(WEBTRIM_SHORT_STATE, F_OK) == 0, to_short = short_step(is_short, wanted, avail_mb);
	short_asked = to_short;
	last_game = wanted > 0 || !last_game ? t : last_game;
	if (changer > 0 && waitpid(changer, NULL, WNOHANG) != 0)
		changer = 0;
	run = changer > 0 ? run : SHORT_IDLE;
	const enum short_do todo = short_next(is_short, to_short, wanted > 0, run, cut, t - last_game);
	if (todo == SHORT_STOP) {
		cut = 1;
		kill(-changer, SIGTERM); // (swapoff leaves the file in use then)
	} else if (todo != SHORT_NOTHING && access(WEBTRIM_SHORT, X_OK) == 0) {
		const int on = todo == SHORT_ON;
		say("a game %s (%ld MB available)\n", on ? "needs nearly all the memory there is" : "that needed nearly all the memory is gone", avail_mb);
		run = on ? SHORT_BEGINS : SHORT_ENDS;
		cut = 0;
		changer = fork();
		if (changer == 0) {
			const struct sched_param normal = {.sched_priority = 0};
			setpgid(0, 0);
			sched_setscheduler(0, SCHED_OTHER, &normal);
			execl(WEBTRIM_SHORT, WEBTRIM_SHORT, on ? "on" : "off", (char *)NULL);
			_exit(1);
		}
		if (changer > 0)
			setpgid(changer, changer); // (whichever of the two comes first)
	}

	const int woken = access(MENUHOLD_WAKE, F_OK) == 0;
	if (woken)
		unlink(MENUHOLD_WAKE);
	static double game_since, faults_at, woken_at;
	static long long faults_were[MENUHOLD_PAGES];
	if (!a_game || !game_since) {
		game_since = a_game ? t : 0;
		game_pictured = game_played = 0;
	}
	if (access(MENUHOLD_PLAYED, F_OK) == 0) {
		unlink(MENUHOLD_PLAYED);
		game_played = a_game;
	}
	const int loads = a_game && menuhold_loads(game_played, t - game_since);
	menus_panel();
	int busy[MENUHOLD_PAGES] = {0};
	const int look = loads && hidden && (!menus_held || panel_until);
	for (int i = 0; look && i < MENUHOLD_PAGES; i++) {
		const long long faults = menus_faults(i);
		busy[i] = faults_at && menuhold_busy(faults_were[i], faults, t - faults_at);
		faults_were[i] = faults;
	}
	faults_at = look ? t : 0;
	woken_at = woken ? t : woken_at;
	if (panel_until && menuhold_panel_ends(t >= panel_until, t - panel_since, busy[MENUHOLD_STEAMVR])) {
		panel_until = 0;
		if (menus_held)
			menuhold_signal_to(MENUHOLD_STEAMVR, MENUHOLD_STEAMVR, SIGSTOP);
	}
	left_alone = hidden && !woken ? (left_alone ? left_alone : t) : 0;
	if (left_alone && !menus_held && game_pictured && (busy[MENUHOLD_STEAM] || busy[MENUHOLD_STEAMVR]) && t - woken_at < MENUHOLD_BUSY_MOST_S)
		left_alone = t; // (what was asked of them may not be drawn yet, the volume's bar, or not be taken away again)
	while (waitpid(-1, NULL, WNOHANG) > 0) { // (the readers of menus_go_on; whoever waits for another child of ours is told that it is gone)
	}
	if (menuhold_wanted(loads, hidden, woken || (panel_until && !menus_held), left_alone ? t - left_alone : 0, menus_held) != menus_held) {
		if (menus_held)
			menus_go_on(avail_mb);
		else
			menus_stop(avail_mb, menuhold_pictured(game_pictured, t - game_since), t, game_since + MENUHOLD_UNPICTURED_S);
	}
	static double held_since;
	static int looked; // once in each pause
	held_since = menus_held ? (held_since ? held_since : t) : 0;
	looked = menus_held && looked;
	if (!looked && gpudrop_wanted(menus_held, held_since ? t - held_since : 0, avail_mb)) {
		looked = 1;
		menus_gpudrop(avail_mb);
	}

	vrcold(t, a_game, avail_mb);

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

//! Nobody else would let the menus go on.
static void go_on_and_end(int sig)
{
	menuhold_signal(SIGCONT);
	signal(sig, SIG_DFL);
	raise(sig);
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
	signal(SIGTERM, go_on_and_end);
	signal(SIGINT, go_on_and_end);
	menuhold_signal(SIGCONT); // (one before this may have been killed while they stood still)
	write_str(WEBTRIM_SLICE "steam.service/main/memory.high", "max"); // (one before this ended with a game held back)
	write_str(WEBTRIM_SLICE VRCOLD_UNIT "/memory.high", "max");       // (or while it packed SteamVR's memory)
	double low_since = 0, thrash_since = 0, mire = 0, looked_at = 0, quiet_until = 0, logged_at = 0;
	double win_t[WINDOW] = {0};
	long win_f[WINDOW] = {0};
	unsigned int n = 0;
	int nothing_logged = 0;
	double nothing_since = 0, danger_at = 0;
	for (;;) {
		if (menus_wait(POLL_MS))
			menus_go_on(field(meminfo, "MemAvailable:") >> 10);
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

		const struct guard_limits *const lim = &GUARD_LIMITS[short_asked || access(WEBTRIM_SHORT_STATE, F_OK) == 0];
		low_since = avail_mb < LOW_MB ? (low_since ? low_since : t) : 0;
		thrash_since = avail_mb < lim->thrash_mb ? (thrash_since ? thrash_since : t) : 0;
		const int low = low_since && low_ends(lim, t - low_since, LOW_S, field(meminfo, "SwapFree:") >> 10, rate);
		const int thrash = thrash_since && t - thrash_since >= THRASH_S && n >= WINDOW && rate >= lim->thrash_faults;
		mire = n >= WINDOW ? mire_held(lim, mire, t - looked_at, avail_mb, rate) : 0;
		looked_at = t;
		const int mired = mire >= lim->mire_s;
		if ((avail_mb < THRASH_MB * 3 / 4 || (avail_mb < 2 * THRASH_MB && rate >= THRASH_FAULTS / 2)) &&
		    t - logged_at >= PRESSURE_LOG_S) {
			say("pressure: %ld MB available, swap %ld MB used, %.0f storage faults/s (%d s average)\n", avail_mb,
			    (field(meminfo, "SwapTotal:") - field(meminfo, "SwapFree:")) >> 10, rate, THRASH_S);
			logged_at = t;
		}
		if (low || thrash || mired)
			danger_at = t;
		nothing_since = avail_mb >= MIRE_MB ? 0 : hoard_nothing(nothing_since, danger_at, t);
		if ((!low && !thrash && !mired) || t < quiet_until)
			continue;

		const int compositor = named("vrcompositor");
		const long hoard = compositor > 0 ? hoard_mb("/sys/class/kgsl/kgsl/proc", compositor) : 0;
		if (compositor > 0 && (hoard_is_one(hoard) || hoard_last_resort(nothing_since, t)) && kill(compositor, SIGKILL) == 0) {
			say("%ld MB available, %.0f storage faults/s: SteamVR starts again, its compositor kept %ld MB of pictures\n", avail_mb, rate, hoard);
			nothing_since = 0;
			low_since = thrash_since = mire = 0;
			quiet_until = t + COOLDOWN_S;
			continue;
		}

		char comm[64] = "?";
		long mb = 0;
		int pid = pick_victim(&mb, comm, sizeof(comm));
		if (pid < 0) {
			if (!nothing_logged++)
				say("%ld MB available, %.0f storage faults/s: nothing of %d MB or more to end\n", avail_mb, rate,
				    VICTIM_MIN_MB);
			nothing_since = nothing_since ? nothing_since : t;
			quiet_until = t + COOLDOWN_S;
			continue;
		}
		nothing_logged = 0;
		nothing_since = 0;
		if (kill(pid, SIGKILL) == 0) {
			say("%ld MB available, %.0f storage faults/s: ended %s (pid %d, %ld MB resident)\n", avail_mb, rate, comm,
			    pid, mb);
			// Encore tells the user why a game went (src/questgames, encore/ending.h): by its time, SteamVR kills with the same signal
			FILE *f = fopen("/run/q1-memguard-ended", "we");
			if (f) {
				// (the kernel's log is written over within minutes, and with it why: 2026-12-29)
				fprintf(f, "%d\n%ld MB available, %.0f storage faults/s, %s%s: %s, %ld MB resident\n", pid, avail_mb, rate,
					low ? "low" : thrash ? "thrash" : "mire", lim == GUARD_LIMITS ? "" : " in a game's short time", comm, mb);
				fclose(f);
			}
		}
		low_since = thrash_since = mire = 0;
		quiet_until = t + COOLDOWN_S;
	}
}
