// notify.c: a control group's file that is notified while its inode is being freed, over and over, as init of a virtual machine (notify.sh).
// Built and run by notify.sh. Without kernel/kernfs-notify-atomic.patch the kernel goes to sleep with interrupts off within seconds:
// "BUG: scheduling while atomic" ... kernfs_notify ... cgroup_file_notify, as on the headset under memory pressure on 2026-12-27.
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define GROUPS 64
#define SECONDS 40
static volatile int over;
static volatile unsigned long events, looks, drops;

static void put(const char *path, const char *text)
{
	const int f = open(path, O_WRONLY);
	if (f >= 0)
		write(f, text, strlen(text)), close(f);
}

// a process enters a group and leaves: "populated" changes twice, and cgroup.events is notified each time
static void *enter(void *arg)
{
	for (unsigned k = (unsigned)(long)arg; !over; k++) {
		char procs[64];
		snprintf(procs, sizeof(procs), "/cg/g%u/cgroup.procs", k % GROUPS);
		const pid_t p = fork();
		if (!p) {
			put(procs, "0");
			_exit(0);
		}
		if (p > 0)
			waitpid(p, NULL, 0), events += 2;
	}
	return NULL;
}

// the files' inodes are made ...
static void *look(void *arg)
{
	(void)arg;
	while (!over)
		for (int g = 0; g < GROUPS; g++) {
			char dir[64], path[400];
			snprintf(dir, sizeof(dir), "/cg/g%d", g);
			DIR *d = opendir(dir);
			struct stat st;
			for (struct dirent *e; d && (e = readdir(d));) {
				snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
				stat(path, &st), looks++;
			}
			if (d)
				closedir(d);
		}
	return NULL;
}

// ... and freed, as when memory is short
static void *drop(void *arg)
{
	(void)arg;
	while (!over)
		put("/proc/sys/vm/drop_caches", "6"), drops++; // (2, and 4: without a line in the log each time)
	return NULL;
}

int main(void)
{
	mkdir("/proc", 0755), mkdir("/cg", 0755), mkdir("/dev", 0755);
	mount("devtmpfs", "/dev", "devtmpfs", 0, "");
	const int c = open("/dev/console", O_RDWR);
	dup2(c, 0), dup2(c, 1), dup2(c, 2);
	mount("proc", "/proc", "proc", 0, "");
	if (mount("cgroup", "/cg", "cgroup2", 0, "") && mount("cgroup", "/cg", "cgroup", 0, "__DEVEL__sane_behavior"))
		perror("cgroup2");
	for (int g = 0; g < GROUPS; g++) {
		char dir[64];
		snprintf(dir, sizeof(dir), "/cg/g%d", g);
		if (mkdir(dir, 0755))
			perror(dir);
	}
	pthread_t t[4];
	pthread_create(&t[0], NULL, enter, (void *)0), pthread_create(&t[1], NULL, enter, (void *)(GROUPS / 2));
	pthread_create(&t[2], NULL, look, NULL), pthread_create(&t[3], NULL, drop, NULL);
	for (int s = 0; s < SECONDS; s += 10)
		sleep(10), printf("%lu events, %lu looks, %lu times the inodes dropped\n", events, looks, drops), fflush(stdout);
	over = 1;
	if (events > 1000 && looks > 1000 && drops > 100)
		printf("NOTIFIED ALL ALONG, STILL HERE\n");
	fflush(stdout), sleep(1);
	reboot(RB_POWER_OFF);
	return 0;
}
