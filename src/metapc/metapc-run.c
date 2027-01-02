// metapc-run ID COMMAND...: starts one of the player's Meta PC games (the launch options of its entry in Steam: metapc-run ID %command%). In its way it puts
// Meta's four signed libraries with ours behind them, a Windows folder of its own that stays when the game is uninstalled (its saves), and the signal
// that a headset is there (metapc-start.exe). It answers the game's two questions, "is it owned?" and "who plays?" (a number), by asking Meta each time
// (metapc-store owned|who ID, beside this program), and starts nothing without a yes. No answer is kept, and only this game's number is asked for. The game's own folder stays as it came.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

// what goes beside Meta's libraries: from this system's folder into the player's, which the container of Steam's games sees
static const char *const ours[] = {"LibOVRRTImpl64_1.dll", "LibOVRRTImpl32_1.dll", "LibOVRPlatformImpl64_1.dll", "LibOVRPlatformImpl32_1.dll", "metapc-start.exe"};

static char dir[PATH_MAX];
static const char folders[] = "/usr/local/bin:/usr/bin:/bin"; // Steam starts a game without a PATH, and C's own one leaves out the first
static char word[24]; // why the store program had no answer: one of its words (encore/rules.h)

static const char *answer(const char *what, const char *app)
{
	int p[2];
	if (pipe2(p, O_CLOEXEC))
		return "unknown\n";
	const pid_t k = fork();
	if (!k) {
		char tool[PATH_MAX + 16];
		snprintf(tool, sizeof(tool), "%s/metapc-store", dir);
		dup2(p[1], 1);
		alarm(35);
		execl(tool, tool, what, app, (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	char got[256];
	size_t n = 0;
	ssize_t r;
	while (n < sizeof(got) - 1 && ((r = read(p[0], got + n, sizeof(got) - 1 - n)) > 0 || (r < 0 && errno == EINTR)))
		n += r > 0 ? (size_t)r : 0;
	got[n] = 0;
	close(p[0]);
	int st = -1;
	while (k > 0 && waitpid(k, &st, 0) < 0 && errno == EINTR)
		;
	if (k < 0 || !WIFEXITED(st) || WEXITSTATUS(st)) {
		if (sscanf(got, "{\"error\":\"%23[a-z-]\"", word) != 1)
			strcpy(word, "meta");
		return "unknown\n";
	}
	if (!strcmp(what, "who")) {
		static char who[40];
		unsigned long long id;
		return sscanf(got, "{\"who\":\"%llu\"}", &id) == 1 && id ? snprintf(who, sizeof(who), "%llu\n", id), who : "unknown\n";
	}
	return !strcmp(got, "{\"entitled\":true}\n") ? "yes\n" : !strcmp(got, "{\"entitled\":false}\n") ? "no\n" : "unknown\n";
}

//! A file of ours where it is not yet, or from another version. Whole or not at all: a game that runs may have the old one open
static int place(const char *from, const char *to)
{
	struct stat a, b;
	if (stat(from, &a))
		return -1;
	if (!stat(to, &b) && a.st_size == b.st_size && a.st_mtime == b.st_mtime)
		return 0;
	char part[PATH_MAX + 8], block[65536];
	if (snprintf(part, sizeof(part), "%s.new", to) >= (int)sizeof(part))
		return -1;
	const int in = open(from, O_RDONLY | O_CLOEXEC), out = open(part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	ssize_t n = in < 0 || out < 0 ? -1 : 1;
	while (n > 0 && (n = read(in, block, sizeof(block))) > 0)
		if (write(out, block, (size_t)n) != n)
			n = -1;
	const struct timespec times[2] = {a.st_mtim, a.st_mtim};
	if (!n)
		futimens(out, times);
	if (in >= 0)
		close(in);
	if (out >= 0)
		close(out);
	return n || rename(part, to) ? unlink(part), -1 : 0;
}

//! Steam's menu is closed, once, as Encore's games do it (encore/helper.h). Nobody waits for it
static void close_menu(void)
{
	static int done;
	if (done++)
		return;
	const pid_t k = fork();
	if (!k) {
		if (fork())
			_exit(0);
		unsetenv("LD_PRELOAD");
		setenv("PATH", folders, 0);
		alarm(10);
		execlp("vrdash", "vrdash", "close", (char *)NULL);
		_exit(127);
	}
	if (k > 0)
		waitpid(k, NULL, 0);
}

int main(int n, char **a)
{
	if (n < 3 || !a[1][0] || strspn(a[1], "0123456789") != strlen(a[1]) || strlen(a[1]) > 20)
		return fprintf(stderr, "metapc-run ID COMMAND...\n"), 2;
	const ssize_t l = readlink("/proc/self/exe", dir, sizeof(dir) - 1);
	if (l <= 0)
		return 1;
	dir[l] = 0;
	dirname(dir);
	// the player's folder: the same as the window's (src/metapc/metapc-store)
	char data[PATH_MAX / 2], lib[PATH_MAX], t[PATH_MAX * 2];
	const char *home = getenv("XDG_DATA_HOME"), *user = getenv("HOME");
	const int whole = home && *home ? snprintf(data, sizeof(data), "%s/meta-pc/data", home) : snprintf(data, sizeof(data), "%s/.local/share/meta-pc/data", user ? user : "");
	if (whole >= (int)sizeof(data))
		return 1;
	// held until the game ends: it is not uninstalled or renewed meanwhile (encore/pc_games.h)
	snprintf(t, sizeof(t), "%s/locks/game-%s.lock", data, a[1]);
	const int lock = open(t, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		return fprintf(stderr, "metapc-run: %s runs already, or is being installed\n", a[1]), 1;
	// No game starts without Meta's yes, as in Encore: whether it asks for itself or not. The window says why, on its page
	const char *const mine = answer("owned", a[1]);
	if (strcmp(mine, "yes\n")) {
		snprintf(t, sizeof(t), "%s %s", a[1], !strcmp(mine, "no\n") ? "not-owned" : *word ? word : "meta");
		fprintf(stderr, "metapc-run: not started: %s\n", t);
		close(lock);
		setenv("ENCORE_SHOW", t, 1);
		setenv("PATH", folders, 0);
		execlp("metapc", "metapc", (char *)NULL);
		return 1;
	}
	// Meta's signed libraries: here since the installation, fetched once more when one is not as it was
	snprintf(lib, sizeof(lib), "%s/fronts", data);
	answer("fronts", lib);
	for (size_t i = 0; i < sizeof(ours) / sizeof(*ours); i++) {
		char from[PATH_MAX + 64], to[PATH_MAX + 64];
		snprintf(from, sizeof(from), "%s/%s", dir, ours[i]), snprintf(to, sizeof(to), "%s/%s", lib, ours[i]);
		if (place(from, to))
			fprintf(stderr, "metapc-run: %s is not in its place\n", ours[i]);
	}
	// Steam would give an entry that is added again another Windows folder, and the saves would be gone with the old one
	snprintf(t, sizeof(t), "%s/windows", data), mkdir(t, 0700);
	snprintf(t, sizeof(t), "%s/windows/%s", data, a[1]), mkdir(t, 0700);
	setenv("STEAM_COMPAT_DATA_PATH", t, 1);
	const int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in at = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t k = sizeof(at);
	if (s < 0 || bind(s, (struct sockaddr *)&at, sizeof(at)) || listen(s, 4) || getsockname(s, (struct sockaddr *)&at, &k))
		return perror("metapc-run"), 1;
	snprintf(t, sizeof(t), "%d", ntohs(at.sin_port)), setenv("QUEST1_METAPC_ASK", t, 1);
	snprintf(t, sizeof(t), "Z:%s", lib);
	for (char *c = t; *c; c++)
		if (*c == '/')
			*c = '\\';
	setenv("LIBOVR_DLL_DIR", t, 1), setenv("WINEPATH", t, 1);
	const pid_t game = fork();
	if (!game) {
		// the starter goes before the game's own program: Proton's "run GAME.exe ..."
		char **c = calloc((size_t)n + 2, sizeof(*c)), start[PATH_MAX + 32];
		int k = 0, put = 0;
		snprintf(start, sizeof(start), "%s/metapc-start.exe", lib);
		for (int i = 2; c && i < n; i++) {
			const size_t m = strlen(a[i]);
			if (!put && m > 4 && !strcasecmp(a[i] + m - 4, ".exe") && !access(start, R_OK))
				c[k++] = start, put = 1;
			c[k++] = a[i];
		}
		if (c)
			execvp(c[0], c);
		perror(a[2]), _exit(127);
	}
	signal(SIGPIPE, SIG_IGN);
	for (int st;;) {
		if (game < 0 || waitpid(game, &st, WNOHANG) == game)
			return game < 0 ? 1 : WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
		struct pollfd p = {s, POLLIN, 0};
		if (poll(&p, 1, 500) <= 0)
			continue;
		const int c = accept4(s, NULL, NULL, SOCK_CLOEXEC);
		if (c < 0)
			continue;
		char ask[64] = "", want[64];
		struct timeval limit = {2, 0};
		setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
		const ssize_t r = recv(c, ask, sizeof(ask) - 1, 0);
		if (r > 0 && !strcmp(ask, "shown\n"))
			close_menu();
		snprintf(want, sizeof(want), "owned %s\n", a[1]);
		const char *say = r > 0 && !strcmp(ask, want) ? answer("owned", a[1]) : r > 0 && !strcmp(ask, "who\n") ? answer("who", a[1]) : "unknown\n";
		send(c, say, strlen(say), 0);
		close(c);
	}
}
