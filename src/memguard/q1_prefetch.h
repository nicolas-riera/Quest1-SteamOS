// SPDX-License-Identifier: MIT
// q1_prefetch.h: what the menus had in memory as they were stopped (q1_menuhold.h) is read back from zram as they go on, by several readers side by
// side. Left to themselves they take each page as they stumble over it, one after another: the first popup came after 1.6 s instead of 0.8.
#ifndef Q1_PREFETCH_H
#define Q1_PREFETCH_H

#include <fcntl.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#define PREFETCH_READERS 4
#define PREFETCH_FILES 24
#define PREFETCH_RUNS 24000 // 16 bytes each. 200 MB of a browser's heap are about 9000 runs

struct prefetch_run {
	uint64_t at;   //!< address in the process, or place in the file
	int32_t pid;   //!< the process, or -1 - (the file's number in prefetch.file)
	uint32_t pages;
};
struct prefetch {
	struct prefetch_run *run;
	int n;
	long pages;
	char file[PREFETCH_FILES][160];
	int files;
};

//! What a page of /proc/PID/pagemap is: 0 not in memory, 1 the process's own, 2 a file's (a browser's code goes too as its cgroup is squeezed).
//! The two are fetched in different ways: read through its process, this kernel makes a private copy of a file's page for it (94 MB of them in Steam's
//! and SteamVR's web processes after two pauses, 2026-12-27).
static inline int prefetch_kind(uint64_t entry)
{
	return !(entry >> 63 & 1) ? 0 : entry >> 61 & 1 ? 2 : 1;
}

//! The number of a file in the list, or -1: none of a disk's, or the list is full.
static inline int prefetch_file(struct prefetch *p, const char *path)
{
	if (path[0] != '/' || !strncmp(path, "/dev/", 5) || !strncmp(path, "/memfd:", 7) || strstr(path, " (deleted)") || strlen(path) >= sizeof(p->file[0]))
		return -1;
	for (int i = 0; i < p->files; i++)
		if (!strcmp(p->file[i], path))
			return i;
	if (p->files >= PREFETCH_FILES)
		return -1;
	strcpy(p->file[p->files], path);
	return p->files++;
}

static inline void prefetch_add(struct prefetch *p, int pid, uint64_t at)
{
	struct prefetch_run *last = p->n ? &p->run[p->n - 1] : NULL;
	if (last && last->pid == pid && last->at + last->pages * 4096ull == at && last->pages < 256)
		last->pages++;
	else if (p->n < PREFETCH_RUNS)
		p->run[p->n++] = (struct prefetch_run){at, pid, 1};
	else
		return;
	p->pages++;
}

//! Notes the pages that a stopped process has in memory.
static inline void prefetch_note(struct prefetch *p, int pid)
{
	char path[48], line[512];
	snprintf(path, sizeof(path), "/proc/%d/maps", pid);
	FILE *maps = fopen(path, "re");
	snprintf(path, sizeof(path), "/proc/%d/pagemap", pid);
	const int fd = open(path, O_RDONLY | O_CLOEXEC);
	while (maps && fd >= 0 && fgets(line, sizeof(line), maps)) {
		unsigned long long a, b, off;
		char mode[8];
		int skip = 0;
		if (sscanf(line, "%llx-%llx %7s %llx %*s %*s %n", &a, &b, mode, &off, &skip) != 4 || mode[0] != 'r' || strstr(line, " /dev/") || strstr(line, "[v"))
			continue; // (the GPU's and other devices', and the kernel's own [vvar] and [vdso])
		line[strcspn(line, "\n")] = 0;
		int file = -2; // not looked up yet
		uint64_t e[512];
		for (uint64_t at = a; at < b;) {
			size_t want = (b - at) / 4096;
			want = want < 512 ? want : 512;
			const ssize_t got = pread(fd, e, want * 8, (off_t)(at / 4096 * 8));
			if (got <= 0)
				break;
			for (ssize_t i = 0; i < got / 8; i++)
				if (prefetch_kind(e[i]) == 1) {
					prefetch_add(p, pid, at + (uint64_t)i * 4096);
				} else if (prefetch_kind(e[i]) == 2) {
					file = file == -2 ? prefetch_file(p, skip ? line + skip : "") : file;
					if (file >= 0)
						prefetch_add(p, -1 - file, off + at - a + (uint64_t)i * 4096);
				}
			at += (uint64_t)(got / 8) * 4096;
		}
	}
	if (maps)
		fclose(maps);
	if (fd >= 0)
		close(fd);
}

//! Reads the noted pages back, in children (the caller is real time and does not wait). One byte a page is enough to bring it in.
static inline void prefetch_start(const struct prefetch *p)
{
	if (!p->n || fork() != 0)
		return;
	const struct sched_param none = {0};
	sched_setscheduler(0, SCHED_OTHER, &none);
	for (int r = 0; r < PREFETCH_READERS; r++) {
		if (fork() != 0)
			continue;
		char bytes[256];
		struct iovec to[256], from[256];
		for (int i = r; i < p->n; i += PREFETCH_READERS) {
			const struct prefetch_run *q = &p->run[i];
			if (q->pid < 0) {
				const int fd = open(p->file[-1 - q->pid], O_RDONLY | O_CLOEXEC);
				if (fd >= 0) {
					posix_fadvise(fd, (off_t)q->at, (off_t)q->pages * 4096, POSIX_FADV_WILLNEED);
					close(fd);
				}
				continue;
			}
			for (uint32_t k = 0; k < q->pages; k++) {
				to[k] = (struct iovec){&bytes[k], 1};
				from[k] = (struct iovec){(void *)(uintptr_t)(q->at + k * 4096ull), 1};
			}
			if (process_vm_readv(q->pid, to, q->pages, from, q->pages, 0) < 0) {
				// (gone meanwhile, or the process ended)
			}
		}
		_exit(0);
	}
	while (wait(NULL) > 0) {
	}
	_exit(0);
}

#endif
