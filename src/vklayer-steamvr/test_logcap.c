// Unit test of quest1_logcap.h: the switch is off only for "log=off", and a log file past its cap moves to <path>.1
// (the older one replaced) while writing goes on in a new file, so a process never holds more than twice the cap.
// Build: gcc -std=gnu11 -O2 test_logcap.c -o test_logcap
#include "quest1_logcap.h"

#include <stdlib.h>
#include <unistd.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

static char dir[] = "/tmp/q1logcapXXXXXX";

static bool conf_says(const char *text)
{
	char path[64];
	snprintf(path, sizeof(path), "%s/log.conf", dir);
	FILE *f = fopen(path, "w");
	fputs(text, f);
	fclose(f);
	return q1_log_enabled(path);
}

static long size_of(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

int main(void)
{
	if (!mkdtemp(dir))
		return 2;

	char missing[64];
	snprintf(missing, sizeof(missing), "%s/none.conf", dir);
	CHECK(q1_log_enabled(missing)); // no setting: on
	CHECK(!conf_says("log=off\n"));
	CHECK(!conf_says("# quest1-log on|off\n  log = off\r\n"));
	CHECK(conf_says("log=on\n"));
	CHECK(conf_says("log=offline\n")); // not "off"
	CHECK(conf_says("logx=off\n"));
	CHECK(conf_says("# log=off\n"));
	CHECK(conf_says("log=off\nlog=on\n")); // the last line wins
	CHECK(conf_says(""));

	char path[64], old[64];
	snprintf(path, sizeof(path), "%s/x.log", dir);
	snprintf(old, sizeof(old), "%s/x.log.1", dir);
	const long cap = 1000;
	FILE *f = fopen(path, "a");
	setvbuf(f, NULL, _IOLBF, 0);
	long peak = 0;
	for (int i = 0; i < 500; i++) {
		f = q1_log_cap(f, path, cap);
		CHECK(f != NULL);
		if (!f)
			break;
		fprintf(f, "line %03d of the log, some text\n", i); // 32 bytes
		long both = size_of(path) + (size_of(old) > 0 ? size_of(old) : 0);
		if (both > peak)
			peak = both;
	}
	CHECK(size_of(path) > 0 && size_of(path) <= cap + 32);
	CHECK(size_of(old) >= cap && size_of(old) <= cap + 32);
	CHECK(peak <= 2 * (cap + 32));
	// the newest line is in the file, and the old copy holds the lines just before the current file's first
	if (f)
		fclose(f);
	f = fopen(path, "r");
	char first[64] = "", last[64] = "", line[64];
	while (f && fgets(line, sizeof(line), f)) {
		if (!first[0])
			strcpy(first, line);
		strcpy(last, line);
	}
	if (f)
		fclose(f);
	CHECK(strncmp(last, "line 499", 8) == 0);
	FILE *o = fopen(old, "r");
	char olast[64] = "";
	while (o && fgets(line, sizeof(line), o))
		strcpy(olast, line);
	if (o)
		fclose(o);
	CHECK(atoi(first + 5) == atoi(olast + 5) + 1);

	// under the cap: the same file goes on
	snprintf(path, sizeof(path), "%s/y.log", dir);
	f = fopen(path, "a");
	fputs("short\n", f);
	fflush(f);
	CHECK(q1_log_cap(f, path, cap) == f);
	fclose(f);

	char cmd[96];
	snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
	if (system(cmd) != 0)
		return 2;
	if (fails)
		return 1;
	printf("test_logcap: ok\n");
	return 0;
}
