// q1-sndsim: pauses Steam Audio's simulation thread (phonon.dll) in the PC game that q1-proton starts.
//
// Steam Audio runs its simulation (the echoes and how walls muffle sound) on one thread at nearly a whole core. Budget Cuts' lobby drew
// 22.1 to 23.1 pictures a second; with that thread paused 380 ms of every 400 ms, 25.9 to 26.5, and 22.1 to 22.9 again once it was left
// alone (2026-12-28, docs/pc-games.md). The game still plays all its sounds; only these effects are updated in steps of 0.4 s.
//
// q1-proton starts this beside a game only when its launch options ask for it (QUEST1_SNDSIM=1), as the user, with its own pid as
// --parent. It looks at the threads of that process's descendants named "wine_threadpool" (Wine's pool, where the simulation runs),
// finds phonon.dll in the game's folder, and checks where a busy one is: the state of a thread translated by FEX is at x28 and holds its
// guest registers, which point into our aligned copies of the x86 module it runs (quest1_games_pe.h, named <device>-<inode>-...). Only a thread seen inside
// phonon.dll in SNDSIM_IN of SNDSIM_SAMPLES is paused, and only that thread: a sound that is not Steam Audio's, or a thread that is not
// phonon.dll, is left alone. Ends when the game does.
//
// Before the thread is held it is looked at again, by its own pc: only inside FEX's translated code (a cached copy or its JIT area)
// is it held. Elsewhere - in Wine's heap, FEX's runtime, a mutex of libc or of phonon.dll's host library - it could hold a lock that
// the thread drawing and the one mixing the sound wait for. There it is let go for 1 ms and looked at again, SNDSIM_TRIES times, and
// then runs on until the next look. A lock of phonon's own inside its translated code is still held; how long a picture waits for it
// has not been measured yet.
//
// QUEST1_SNDSIM=1 in a game's launch options asks for it; QUEST1_SNDSIM_ON / QUEST1_SNDSIM_OFF (ms) make it gentler.
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "quest1_sndsim.h"

static FILE *logf_;
static void logline(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	if (logf_) {
		fprintf(logf_, "%ld ", (long)time(NULL));
		vfprintf(logf_, fmt, ap);
		fputc('\n', logf_);
		fflush(logf_);
	}
	va_end(ap);
}

#define MAXINOS 16
#define MAXMAPS 4096
#define MAXDONE 64

static int on_ms = SNDSIM_ON, off_ms = SNDSIM_OFF;

static void msleep(long ms)
{
	struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
	while (nanosleep(&ts, &ts) && errno == EINTR) {}
}

static int slurp(const char *path, char *buf, size_t n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t r = read(fd, buf, n - 1);
	close(fd);
	if (r < 0)
		return -1;
	buf[r] = 0;
	return (int)r;
}

static int alive(pid_t p)
{
	return p > 0 && kill(p, 0) == 0;
}

//! Is p the root itself or one of its descendants? Root: /proc/PID/stat, parent: ppid.
static int under(pid_t p, pid_t root);

//! Is this process one of the game's? q1-proton stamps the game's environment with QUEST1_SNDSIM_PID=<its pid>; the parent chain is kept
//! as a fallback (2026-12-28: the game hung under pressure-vessel beside steam, not under Proton's process).
static int in_game(pid_t pid, pid_t parent)
{
	char path[64], env[65536];
	snprintf(path, sizeof path, "/proc/%d/environ", pid);
	int n = slurp(path, env, sizeof env);
	if (n > 0 && sndsim_tagged(env, (size_t)n, parent))
		return 1;
	return under(pid, parent);
}

static int under(pid_t p, pid_t root)
{
	for (int n = 0; n < 64 && p > 1; n++) {
		if (p == root)
			return 1;
		char path[64], buf[1024];
		snprintf(path, sizeof path, "/proc/%d/stat", p);
		if (slurp(path, buf, sizeof buf) <= 0)
			return 0;
		int ppid;
		unsigned long long ticks;
		if (!sndsim_stat(buf, &ppid, &ticks))
			return 0;
		p = ppid;
	}
	return 0;
}

static int ticks_now(pid_t pid, pid_t tid, unsigned long long *ticks)
{
	char path[96], buf[1024];
	snprintf(path, sizeof path, "/proc/%d/task/%d/stat", pid, tid);
	if (slurp(path, buf, sizeof buf) <= 0)
		return 0;
	int ppid;
	return sndsim_stat(buf, &ppid, ticks);
}

//! The inodes of phonon*.dll files under one folder, to `depth` folders down.
static int find_inodes(const char *dir, unsigned long *ino, int n, int depth, int *seen)
{
	if (depth > 6 || *seen > 40000)
		return n;
	DIR *d = opendir(dir);
	if (!d)
		return n;
	struct dirent *e;
	while ((e = readdir(d)) && n < MAXINOS) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char path[PATH_MAX];
		if (snprintf(path, sizeof path, "%s/%s", dir, e->d_name) >= (int)sizeof path)
			continue;
		struct stat st;
		if (lstat(path, &st))
			continue;
		(*seen)++;
		if (S_ISDIR(st.st_mode))
			n = find_inodes(path, ino, n, depth + 1, seen);
		else if (S_ISREG(st.st_mode) && sndsim_is_phonon_dll(e->d_name))
			ino[n++] = (unsigned long)st.st_ino;
	}
	closedir(d);
	return n;
}

struct map
{
	unsigned long lo, hi;
	char perms[8];
	char name[512];
};

static int read_maps(pid_t pid, struct map *m, int max)
{
	char path[64], line[1200];
	snprintf(path, sizeof path, "/proc/%d/maps", pid);
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	int n = 0;
	while (n < max && fgets(line, sizeof line, f)) {
		unsigned long lo, hi;
		char perms[8] = "", name[512] = "";
		if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %511[^\n]", &lo, &hi, perms, name) < 3)
			continue;
		m[n].lo = lo;
		m[n].hi = hi;
		snprintf(m[n].perms, sizeof m[n].perms, "%s", perms);
		char *nm = name;
		while (*nm == ' ' || *nm == '\t')
			nm++;
		snprintf(m[n].name, sizeof m[n].name, "%s", nm);
		n++;
	}
	fclose(f);
	return n;
}

//! Whether the FEX guest state of the stopped thread points into a cached copy of one of these inodes.
static int in_cached_module(pid_t tid, const struct map *maps, int nmaps, const unsigned long *ino, int ninos)
{
	struct
	{
		unsigned long x[31], sp, pc, ps;
	} r;
	struct iovec io = {&r, sizeof r};
	if (ptrace(PTRACE_GETREGSET, tid, (void *)NT_PRSTATUS, &io))
		return 0;
	unsigned long state = r.x[28]; // smp.c: a thread translated by FEX keeps its guest registers here
	for (int i = 0; i < 48; i++) {
		errno = 0;
		unsigned long v = (unsigned long)ptrace(PTRACE_PEEKDATA, tid, (void *)(state + 8 * i), 0);
		if (errno || !v)
			continue;
		for (int m = 0; m < nmaps; m++)
			if (v >= maps[m].lo && v < maps[m].hi) {
				if (maps[m].perms[2] == 'x' && sndsim_is_cached(maps[m].name, ino, ninos))
					return 1;
				break;
			}
	}
	return 0;
}

//! Whether the stopped thread itself is in FEX's translated code (a cached copy of phonon.dll, or the JIT area), and not in a library:
//! inside a library it may hold a lock that other threads wait for. Takes its own pc, not its guest registers.
static int in_translated(pid_t tid, const struct map *maps, int nmaps, const unsigned long *ino, int ninos)
{
	struct
	{
		unsigned long x[31], sp, pc, ps;
	} r;
	struct iovec io = {&r, sizeof r};
	if (ptrace(PTRACE_GETREGSET, tid, (void *)NT_PRSTATUS, &io))
		return 0;
	for (int m = 0; m < nmaps; m++)
		if (r.pc >= maps[m].lo && r.pc < maps[m].hi)
			return maps[m].perms[2] == 'x' && (sndsim_is_cached(maps[m].name, ino, ninos) || sndsim_is_jit(maps[m].name));
	return 0;
}

//! How many of SNDSIM_SAMPLES times the thread is inside one of the modules.
static int samples_in(pid_t tid, const struct map *maps, int nmaps, const unsigned long *ino, int ninos)
{
	int n = 0;
	if (ptrace(PTRACE_SEIZE, tid, 0, 0))
		return 0;
	for (int k = 0; k < SNDSIM_SAMPLES; k++) {
		int st;
		if (ptrace(PTRACE_INTERRUPT, tid, 0, 0) || waitpid(tid, &st, __WALL) < 0 || !WIFSTOPPED(st))
			break;
		n += in_cached_module(tid, maps, nmaps, ino, ninos);
		ptrace(PTRACE_CONT, tid, 0, 0);
		msleep(60);
	}
	ptrace(PTRACE_INTERRUPT, tid, 0, 0);
	int st;
	if (waitpid(tid, &st, __WALL) > 0 && WIFSTOPPED(st))
		ptrace(PTRACE_DETACH, tid, 0, 0);
	return n;
}

//! Pause the thread off_ms of every on_ms + off_ms until it ends, only while it is in translated code: elsewhere it is let go for
//! 1 ms and looked at again, SNDSIM_TRIES times at most, and then runs on to the next turn.
static void pace(pid_t tid, const struct map *maps, int nmaps, const unsigned long *ino, int ninos)
{
	int st;
	if (ptrace(PTRACE_SEIZE, tid, 0, 0)) {
		logline("thread %d: cannot seize: %s", tid, strerror(errno));
		return;
	}
	logline("pausing thread %d: %d ms of every %d", tid, off_ms, on_ms + off_ms);
	unsigned long held = 0, skipped = 0;
	for (;;) {
		if (ptrace(PTRACE_INTERRUPT, tid, 0, 0) || waitpid(tid, &st, __WALL) < 0 || !WIFSTOPPED(st))
			break;
		int sig = (st >> 16) ? 0 : WSTOPSIG(st), on = in_translated(tid, maps, nmaps, ino, ninos);
		for (int k = 0; !on && k < SNDSIM_TRIES; k++) {
			ptrace(PTRACE_CONT, tid, 0, sig);
			msleep(1);
			if (ptrace(PTRACE_INTERRUPT, tid, 0, 0) || waitpid(tid, &st, __WALL) < 0 || !WIFSTOPPED(st))
				goto out;
			sig = (st >> 16) ? 0 : WSTOPSIG(st);
			on = in_translated(tid, maps, nmaps, ino, ninos);
		}
		if (on) {
			held++;
			msleep(off_ms);
		} else {
			skipped++;
		}
		ptrace(PTRACE_CONT, tid, 0, sig);
		msleep(on_ms);
	}
out:
	ptrace(PTRACE_DETACH, tid, 0, 0);
	logline("thread %d ended: held %lu turns, let %lu run on (not in translated code)", tid, held, skipped);
}

struct checked
{
	pid_t pid, tid;
};
static struct checked done[MAXDONE];
static int ndone, next_done; //!< a ring: when full the oldest is forgotten, so later threads are looked at too

static int was_checked(pid_t pid, pid_t tid)
{
	for (int i = 0; i < ndone; i++)
		if (done[i].pid == pid && done[i].tid == tid)
			return 1;
	return 0;
}

static void mark_checked(pid_t pid, pid_t tid)
{
	done[next_done].pid = pid;
	done[next_done].tid = tid;
	next_done = (next_done + 1) % MAXDONE;
	if (ndone < MAXDONE)
		ndone++;
}

static void look(pid_t parent)
{
	long hz = sysconf(_SC_CLK_TCK);
	DIR *d = opendir("/proc");
	if (!d)
		return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] < '1' || e->d_name[0] > '9')
			continue;
		pid_t pid = (pid_t)atoi(e->d_name);
		if (!in_game(pid, parent))
			continue;
		char tdir[64];
		snprintf(tdir, sizeof tdir, "/proc/%d/task", pid);
		DIR *td = opendir(tdir);
		if (!td)
			continue;
		struct dirent *te;
		while ((te = readdir(td))) {
			if (te->d_name[0] < '1' || te->d_name[0] > '9')
				continue;
			pid_t tid = (pid_t)atoi(te->d_name);
			if (was_checked(pid, tid))
				continue;
			char path[96], buf[256];
			snprintf(path, sizeof path, "/proc/%d/task/%d/comm", pid, tid);
			if (slurp(path, buf, sizeof buf) <= 0)
				continue;
			buf[strcspn(buf, "\n")] = 0;
			if (strcmp(buf, "wine_threadpool"))
				continue;
			unsigned long long t0, t1;
			if (!ticks_now(pid, tid, &t0))
				continue;
			msleep(SNDSIM_CORE * 1000);
			if (!ticks_now(pid, tid, &t1))
				continue;
			unsigned long long delta = t1 > t0 ? t1 - t0 : 0;
			if (!sndsim_hot(delta, hz))
				continue;
			char cwd[PATH_MAX], root[64];
			snprintf(root, sizeof root, "/proc/%d/cwd", pid);
			ssize_t cl = readlink(root, cwd, sizeof cwd - 1);
			unsigned long ino[MAXINOS];
			int seen = 0, ninos = 0;
			if (cl > 0) {
				cwd[cl] = 0;
				ninos = find_inodes(cwd, ino, 0, 0, &seen);
			}
			if (!ninos) {
				logline("thread %d (pid %d) is busy (%llu ticks in %d s) but has no phonon.dll under %s", tid, pid, delta,
			       SNDSIM_CORE, cl > 0 ? cwd : "?");
				mark_checked(pid, tid);
				continue;
			}
			struct map *maps = malloc(sizeof *maps * MAXMAPS);
			if (!maps)
				continue;
			int nmaps = read_maps(pid, maps, MAXMAPS);
			int n = nmaps ? samples_in(tid, maps, nmaps, ino, ninos) : 0;
			logline("thread %d (pid %d): %llu ticks in %d s, %d of %d samples in phonon.dll (inode %lx)", tid, pid, delta,
			       SNDSIM_CORE, n, SNDSIM_SAMPLES, ino[0]);
			mark_checked(pid, tid);
			if (n >= SNDSIM_IN)
				pace(tid, maps, nmaps, ino, ninos); // ends with the thread: the maps are held until then
			free(maps);
		}
		closedir(td);
	}
	closedir(d);
}

int main(int argc, char **argv)
{
	pid_t parent = -1;
	const char *on = getenv("QUEST1_SNDSIM_ON"), *off = getenv("QUEST1_SNDSIM_OFF");
	if (on && atoi(on) > 0)
		on_ms = atoi(on) > 1000 ? 1000 : atoi(on);
	if (off && atoi(off) >= 0)
		off_ms = atoi(off) > 5000 ? 5000 : atoi(off);
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--parent") && i + 1 < argc)
			parent = (pid_t)atoi(argv[++i]);
		else
			parent = -1;
	}
	if (parent <= 1) {
		fprintf(stderr, "usage: q1-sndsim --parent PID   (QUEST1_SNDSIM_ON, QUEST1_SNDSIM_OFF: ms)\n");
		return 2;
	}
	// Steam's container has no syslog; a small log file beside the cache shows what it did.
	const char *logp = getenv("QUEST1_SNDSIM_LOG");
	char home_log[PATH_MAX];
	if (!logp || !*logp) {
		const char *home = getenv("HOME");
		if (home && *home) {
			snprintf(home_log, sizeof home_log, "%s/.cache/quest1/q1-sndsim.log", home);
			logp = home_log;
		} else {
			logp = "/tmp/q1-sndsim.log";
		}
	}
	logf_ = fopen(logp, "a");
	if (!logf_ && strcmp(logp, "/tmp/q1-sndsim.log"))
		logf_ = fopen("/tmp/q1-sndsim.log", "a");
	logline("beside pid %d: %d ms on, %d ms off", parent, on_ms, off_ms);
	while (alive(parent)) {
		look(parent);
		for (int i = 0; i < 5 && alive(parent); i++)
			msleep(1000);
	}
	if (logf_)
		fclose(logf_);
	return 0;
}
