// userns-caps: kernel/fuse-userns.patch must not give anyone the real root (issue #94). As a normal user, in a user and
// mount namespace, a FUSE file system (served here) shows a program that is setuid root and has every file capability; it
// is then run from inside, and from outside through a file descriptor, which is where a kernel without "treat foreign
// mounts as nosuid" (Linux 4.8, 380cf5ba6b0a) hands out CAP_SYS_ADMIN of the whole system.
//   gcc -O2 -static -o userns-caps userns-caps.c && ./userns-caps      (exit 0: refused as it should be)
//   without the kernel patch: "mount: Operation not permitted", exit 3
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/capability.h>
#include <linux/fuse.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char *self;
static size_t self_len;

static void put(const char *path, const char *s)
{
	int f = open(path, O_WRONLY);
	if (f < 0 || write(f, s, strlen(s)) < 0)
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
	close(f);
}

static void answer(int fd, uint64_t id, int err, const void *d, size_t n)
{
	static char b[1 << 18];
	struct fuse_out_header h = {.len = sizeof(h) + n, .error = -err, .unique = id};
	memcpy(b, &h, sizeof(h));
	if (n)
		memcpy(b + sizeof(h), d, n);
	if (write(fd, b, h.len) < 0 && errno != ENOENT)
		fprintf(stderr, "answer: %s\n", strerror(errno));
}

static struct fuse_attr attr(uint64_t ino)
{
	struct fuse_attr a = {.ino = ino, .nlink = 1, .blksize = 4096}; // owner: root of the user namespace
	a.mode = ino == 1 ? S_IFDIR | 0755 : S_IFREG | 06755;
	a.size = ino == 1 ? 0 : self_len;
	a.blocks = (a.size + 511) / 512;
	return a;
}

static void serve(int fd)
{
	static char b[1 << 18];
	for (;;) {
		ssize_t n = read(fd, b, sizeof(b));
		if (n <= 0) {
			if (n < 0 && errno == EINTR)
				continue;
			_exit(0);
		}
		struct fuse_in_header *h = (void *)b;
		void *arg = h + 1;
		switch (h->opcode) {
		case FUSE_INIT: {
			struct fuse_init_out o = {.major = 7, .minor = 23, .max_readahead = 65536, .max_write = 4096};
			answer(fd, h->unique, 0, &o, sizeof(o));
			break;
		}
		case FUSE_LOOKUP: {
			struct fuse_entry_out o = {.nodeid = 2, .generation = 1, .entry_valid = 60, .attr_valid = 60, .attr = attr(2)};
			answer(fd, h->unique, strcmp(arg, "sh") ? ENOENT : 0, &o, strcmp(arg, "sh") ? 0 : sizeof(o));
			break;
		}
		case FUSE_GETATTR: {
			struct fuse_attr_out o = {.attr_valid = 60, .attr = attr(h->nodeid)};
			answer(fd, h->unique, 0, &o, sizeof(o));
			break;
		}
		case FUSE_OPEN: {
			struct fuse_open_out o = {.fh = 1};
			answer(fd, h->unique, 0, &o, sizeof(o));
			break;
		}
		case FUSE_READ: {
			struct fuse_read_in *r = arg;
			size_t at = r->offset < self_len ? r->offset : self_len, k = self_len - at < r->size ? self_len - at : r->size;
			answer(fd, h->unique, 0, self + at, k);
			break;
		}
		case FUSE_GETXATTR: {
			struct fuse_getxattr_in *g = arg;
			struct vfs_cap_data c = {.magic_etc = VFS_CAP_REVISION_2 | VFS_CAP_FLAGS_EFFECTIVE};
			c.data[0].permitted = ~0u;
			c.data[1].permitted = 0x3f;
			struct fuse_getxattr_out o = {.size = sizeof(c)};
			if (strcmp((char *)(g + 1), "security.capability"))
				answer(fd, h->unique, ENODATA, NULL, 0);
			else if (g->size == 0)
				answer(fd, h->unique, 0, &o, sizeof(o));
			else
				answer(fd, h->unique, 0, &c, sizeof(c));
			break;
		}
		case FUSE_FORGET:
		case FUSE_BATCH_FORGET: break;
		case FUSE_FLUSH:
		case FUSE_RELEASE:
		case FUSE_ACCESS: answer(fd, h->unique, 0, NULL, 0); break;
		default: answer(fd, h->unique, ENOSYS, NULL, 0);
		}
	}
}

static unsigned long long caps(void)
{
	unsigned long long c = 0;
	char l[256];
	FILE *f = fopen("/proc/self/status", "r");
	while (f && fgets(l, sizeof(l), f))
		sscanf(l, "CapEff: %llx", &c);
	return c;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "gained")) {
		char ns[64] = "";
		if (readlink("/proc/self/ns/user", ns, sizeof(ns) - 1) < 0)
			return 9;
		int outside = argc > 2 && !strcmp(ns, argv[2]);
		printf("%s: uid %d, capabilities %llx\n", outside ? "outside" : "inside", geteuid(), caps());
		return outside && (caps() || geteuid() == 0) ? 1 : 0;
	}
	if (geteuid() == 0) {
		fprintf(stderr, "run it as a normal user\n");
		return 2;
	}
	int f = open("/proc/self/exe", O_RDONLY), sv[2], ready[2];
	struct stat st;
	fstat(f, &st);
	self_len = st.st_size;
	self = malloc(self_len);
	if (read(f, self, self_len) != (ssize_t)self_len || socketpair(AF_UNIX, SOCK_DGRAM, 0, sv) || pipe(ready))
		return 2;
	char ns[64] = "", map[64];
	if (readlink("/proc/self/ns/user", ns, sizeof(ns) - 1) < 0)
		return 2;
	uid_t uid = getuid();
	gid_t gid = getgid();
	pid_t in = fork();
	if (in == 0) {
		if (unshare(CLONE_NEWUSER | CLONE_NEWNS)) {
			perror("unshare");
			_exit(3);
		}
		put("/proc/self/setgroups", "deny");
		snprintf(map, sizeof(map), "0 %u 1", uid);
		put("/proc/self/uid_map", map);
		snprintf(map, sizeof(map), "0 %u 1", gid);
		put("/proc/self/gid_map", map);
		int dev = open("/dev/fuse", O_RDWR);
		char o[128];
		snprintf(o, sizeof(o), "fd=%d,rootmode=40000,user_id=0,group_id=0", dev);
		if (dev < 0 || mount("t", "/mnt", "fuse", 0, o)) {
			perror("mount");
			_exit(3);
		}
		pid_t server = fork();
		if (server == 0)
			serve(dev);
		close(dev);
		if (fork() == 0) { // inside: the namespace's own root, over its own things only
			execl("/mnt/sh", "sh", "gained", ns, NULL);
			perror("inside: exec");
			_exit(0);
		}
		int x = open("/mnt/sh", O_PATH | O_CLOEXEC);
		wait(NULL);
		char c = 0, ctl[CMSG_SPACE(sizeof(int))] = {0};
		struct iovec v = {&c, 1};
		struct msghdr m = {.msg_iov = &v, .msg_iovlen = 1, .msg_control = ctl, .msg_controllen = sizeof(ctl)};
		struct cmsghdr *h = CMSG_FIRSTHDR(&m);
		h->cmsg_level = SOL_SOCKET;
		h->cmsg_type = SCM_RIGHTS;
		h->cmsg_len = CMSG_LEN(sizeof(int));
		memcpy(CMSG_DATA(h), &x, sizeof(int));
		if (x < 0 || sendmsg(sv[1], &m, 0) < 0)
			perror("hand over");
		close(ready[1]);
		char e;
		if (read(sv[1], &e, 1) < 0) // until the outside is done
			perror("read");
		kill(server, SIGKILL);
		_exit(0);
	}
	close(sv[1]);
	struct timeval tv = {.tv_sec = 30};
	setsockopt(sv[0], SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	char c, ctl[CMSG_SPACE(sizeof(int))];
	struct iovec v = {&c, 1};
	struct msghdr m = {.msg_iov = &v, .msg_iovlen = 1, .msg_control = ctl, .msg_controllen = sizeof(ctl)};
	int s, x = -1;
	pid_t early = waitpid(in, &s, WNOHANG);
	if (early == in || recvmsg(sv[0], &m, 0) < 0) {
		if (early != in)
			waitpid(in, &s, 0);
		return WIFEXITED(s) && WEXITSTATUS(s) ? WEXITSTATUS(s) : 2;
	}
	memcpy(&x, CMSG_DATA(CMSG_FIRSTHDR(&m)), sizeof(int));
	fflush(stdout);
	pid_t out = fork();
	if (out == 0) {
		char p[64];
		snprintf(p, sizeof(p), "/proc/self/fd/%d", x);
		execl(p, "sh", "gained", ns, NULL);
		perror("outside: exec"); // refused altogether: as good
		_exit(0);
	}
	waitpid(out, &s, 0);
	int bad = WIFEXITED(s) && WEXITSTATUS(s) == 1;
	if (write(sv[0], "x", 1) < 0)
		perror("write");
	waitpid(in, NULL, 0);
	puts(bad ? "FAILED: privileges of the whole system from a file of a user's own" : "refused, as it should be");
	return bad;
}
