// The layer's log files: one switch, and a cap (issue #116, docs/rootfs-build.md "Logs").
//
// Each process with the layer writes /tmp/quest1-compat-<program>.log, and /tmp is RAM. With no cap, vrcompositor's
// reached 66 000 lines (6.5 MB) in one boot of a day (2026-12-18), mostly its periodic stats, and a headset can stay
// up for days between boots (sleep). Past Q1_LOG_CAP bytes the file becomes <path>.1 (the one before goes) and a new
// one starts: at most twice the cap a process, ~4 hours of vrcompositor's stats in each.
//
// `quest1-log off` (device/q1-log.py) writes "log=off" in /etc/quest1/log.conf: the layer then logs nothing, to the
// file or to stderr. Read once per process, when it first logs.
#ifndef QUEST1_LOGCAP_H
#define QUEST1_LOGCAP_H

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define Q1_LOG_CONF "/etc/quest1/log.conf"
#define Q1_LOG_CAP (1L << 20)

// false only for a "log=off" line (spaces around allowed); no file, or anything else: on
static inline bool q1_log_enabled(const char *conf)
{
	FILE *f = fopen(conf, "r");
	if (!f)
		return true;
	bool on = true;
	char line[128];
	while (fgets(line, sizeof(line), f)) {
		char *p = line;
		while (*p == ' ' || *p == '\t')
			p++;
		if (strncmp(p, "log", 3) != 0)
			continue;
		p += 3;
		while (*p == ' ' || *p == '\t')
			p++;
		if (*p != '=')
			continue;
		p++;
		while (*p == ' ' || *p == '\t')
			p++;
		on = strncmp(p, "off", 3) != 0 || (p[3] && p[3] != '\n' && p[3] != '\r' && p[3] != ' ' && p[3] != '\t');
	}
	fclose(f);
	return on;
}

// The file to go on writing to: f, or a new one once f has reached cap bytes (f is closed, path renamed to
// <path>.1). NULL if the new one can't be opened. The caller holds its log lock: no other thread may use f.
static inline FILE *q1_log_cap(FILE *f, const char *path, long cap)
{
	struct stat st;
	if (!f || fstat(fileno(f), &st) != 0 || st.st_size < cap)
		return f;
	char old[256];
	snprintf(old, sizeof(old), "%s.1", path);
	fclose(f);
	rename(path, old);
	f = fopen(path, "a");
	if (f)
		setvbuf(f, NULL, _IOLBF, 0);
	return f;
}

#endif
