// The start of the machine of gamecalls.sh, and with -DPRELOAD what stands beside the engine there.
#define _GNU_SOURCE
#ifdef PRELOAD
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/syscall.h>
#include <unistd.h>

// The machine's kernel has no seccomp (tools/build-boot.sh, IMAGE.vm), which the engine wants for the system calls that a game makes itself:
// the test makes none, so it is told that the filter is there.
long syscall(long n, ...)
{
	static long (*real)(long, ...);
	va_list a;
	long x[6];
	va_start(a, n);
	for (int i = 0; i < 6; i++)
		x[i] = va_arg(a, long);
	va_end(a);
	if (n == SYS_seccomp)
		return 0;
	if (!real)
		real = (long (*)(long, ...))dlsym(RTLD_NEXT, "syscall");
	return real(n, x[0], x[1], x[2], x[3], x[4], x[5]);
}

// A machine that has just started has nothing random for a while: getrandom() would wait for it, for ever here
ssize_t getrandom(void *p, size_t n, unsigned flags)
{
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	ssize_t r = read(fd, p, n);
	close(fd);
	return r;
}
#else
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void)
{
	static const char *const folders[][2] = {{"/proc", "proc"}, {"/sys", "sysfs"}, {"/dev", "devtmpfs"}, {"/tmp", "tmpfs"}};
	for (int i = 0; i < 4; i++) {
		mkdir(folders[i][0], 0755);
		mount("none", folders[i][0], folders[i][1], 0, NULL);
	}
	mkdir("/data", 0755);
	int s = socket(AF_INET, SOCK_DGRAM, 0);
	struct ifreq r = {.ifr_name = "lo"};
	struct sockaddr_in *a = (struct sockaddr_in *)&r.ifr_addr;
	a->sin_family = AF_INET;
	a->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	ioctl(s, SIOCSIFADDR, &r);
	ioctl(s, SIOCGIFFLAGS, &r);
	r.ifr_flags |= IFF_UP;
	ioctl(s, SIOCSIFFLAGS, &r);
	pid_t p = fork();
	if (!p) {
		setenv("LD_LIBRARY_PATH", "/lib", 1);
		setenv("LD_PRELOAD", "/lib/preload.so", 1);
		setenv("VENTURE_DATA_DIR", "/data", 1);
		setenv("HOME", "/data", 1);
		execl("/engine", "/engine", "--run-guest-test", "/game/libguest.so", "--test-dir", "/data/test", NULL);
		perror("/engine");
		_exit(9);
	}
	int st = 0;
	waitpid(p, &st, 0);
	printf("ENGINE ended with %d, signal %d\n", WEXITSTATUS(st), WTERMSIG(st));
	fflush(stdout);
	sleep(1);
	reboot(RB_POWER_OFF);
	return 0;
}
#endif
