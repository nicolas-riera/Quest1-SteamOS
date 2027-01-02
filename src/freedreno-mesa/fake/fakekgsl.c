/*
 * A stand-in for /dev/kgsl-3d0, preloaded into an OpenGL program: what our Mesa asks of the kernel, looked at without a headset.
 *
 * No GPU here. It walks the command streams of each submit, writes the values that fences wait for, and "draws" by filling every
 * cached buffer that the submit names (the window's back buffer) with the submit's number. A cached buffer has two copies, the
 * GPU's and the one the CPU sees, and only IOCTL_KGSL_GPUMEM_SYNC_CACHE carries one to the other: the Adreno 540 does not snoop
 * the CPU's caches. FAKE_COHERENT=1 does away with that.
 *
 * With M the patched Mesa source, on arm64 or through qemu-aarch64, and an Xvfb in DISPLAY:
 *   gcc -O1 -fPIC -shared -I M/src/freedreno/vulkan -o fake.so fakekgsl.c -ldl -lpthread
 *   gcc -O1 -o swaps swaps.c -lEGL -lGLESv2 -lX11 -ldl
 *   LD_LIBRARY_PATH=/opt/quest1-freedreno/lib LD_PRELOAD=$PWD/fake.so ./swaps      (0 when each swap showed its own frame)
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#define __user
#include "msm_kgsl.h"

#define NODE "/dev/kgsl-3d0"
#define MAX_BO 65536
#define PKT7(w, op) (((w) >> 28) == 7 && (((w) >> 16) & 0x7f) == (op))
#define CP_INDIRECT_BUFFER 0x3f
#define CP_EVENT_WRITE 0x46
#define CACHE_FLUSH_TS 4

static struct {
	int used, cached, fd;
	uint64_t iova, size;
	uint32_t *gpu, *cpu;
} bo[MAX_BO];
static int nbo = 1;
static uint64_t next_iova = 0x500000000ull;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
/* for the program, through dlsym */
int fake_syncs, fake_live, fake_missing;
uint32_t fake_submits;

static int is_fake(int fd)
{
	struct stat s; /* /dev/null */
	return !fstat(fd, &s) && S_ISCHR(s.st_mode) && s.st_rdev == makedev(1, 3);
}

static int find(uint64_t a)
{
	for (int i = 1; i < nbo; i++)
		if (bo[i].used && a >= bo[i].iova && a < bo[i].iova + bo[i].size)
			return i;
	return 0;
}

static uint64_t addr(const uint32_t *p) { return p[0] | (uint64_t)p[1] << 32; }

static void walk(uint64_t a, uint64_t bytes, int depth, char *hit)
{
	int b = find(a);
	if (!b) {
		fake_missing++; /* a stream in a buffer that was freed */
		return;
	}
	const uint32_t *p = bo[b].gpu + (a - bo[b].iova) / 4;
	uint32_t n = bytes / 4;
	for (uint32_t i = 0; i < n; i++) {
		if (PKT7(p[i], CP_EVENT_WRITE) && (p[i] & 0x3fff) == 4 && i + 4 < n && (p[i + 1] & 0xff) == CACHE_FLUSH_TS) {
			uint64_t t = addr(p + i + 2);
			int c = find(t);
			if (c)
				*(volatile uint32_t *)((char *)bo[c].gpu + (t - bo[c].iova)) = p[i + 4];
		}
		if (PKT7(p[i], CP_INDIRECT_BUFFER) && i + 3 < n && depth < 6)
			walk(addr(p + i + 1), (uint64_t)(p[i + 3] & 0xfffff) * 4, depth + 1, hit);
		int c = i + 1 < n ? find(addr(p + i)) : 0;
		if (c && bo[c].cached)
			hit[c] = 1;
	}
}

static int get_property(struct kgsl_device_getproperty *g)
{
	struct kgsl_devinfo d = {.chip_id = 0x05040001, .gpu_id = 540, .gmem_sizebytes = 1 << 20};
	uint64_t gmem = 0x100000;
	if (g->type == KGSL_PROP_DEVICE_INFO)
		memcpy(g->value, &d, sizeof(d));
	else if (g->type == KGSL_PROP_UCHE_GMEM_VADDR)
		memcpy(g->value, &gmem, sizeof(gmem));
	else
		return errno = EINVAL, -1;
	return 0;
}

static int alloc_id(struct kgsl_gpumem_alloc_id *r)
{
	int i = nbo++;
	if (i >= MAX_BO)
		abort();
	bo[i].size = (r->size + 4095) & ~4095ull;
	bo[i].iova = next_iova;
	next_iova += bo[i].size + 4096;
	bo[i].cached = ((r->flags & KGSL_CACHEMODE_MASK) >> KGSL_CACHEMODE_SHIFT) == KGSL_CACHEMODE_WRITEBACK;
	bo[i].fd = memfd_create("bo", MFD_CLOEXEC);
	if (bo[i].fd < 0 || ftruncate(bo[i].fd, bo[i].size))
		abort();
	bo[i].gpu = bo[i].cpu = mmap(0, bo[i].size, PROT_READ | PROT_WRITE, MAP_SHARED, bo[i].fd, 0);
	if (bo[i].cached && !getenv("FAKE_COHERENT"))
		bo[i].gpu = mmap(0, bo[i].size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	bo[i].used = 1;
	fake_live++;
	r->id = i;
	r->gpuaddr = bo[i].iova;
	r->mmapsize = bo[i].size;
	return 0;
}

static int free_id(int i)
{
	if (!bo[i].used)
		return errno = EINVAL, -1;
	if (bo[i].gpu != bo[i].cpu)
		munmap(bo[i].gpu, bo[i].size);
	munmap(bo[i].cpu, bo[i].size);
	close(bo[i].fd);
	bo[i].used = 0;
	fake_live--;
	return 0;
}

static int command(struct kgsl_gpu_command *r)
{
	const struct kgsl_command_object *c = (void *)(uintptr_t)r->cmdlist;
	char *hit = calloc(1, MAX_BO);
	fake_submits++;
	for (unsigned i = 0; i < r->numcmds; i++)
		walk(c[i].gpuaddr, c[i].size, 0, hit);
	for (int i = 1; i < nbo; i++)
		for (uint64_t w = 0; hit[i] && w < bo[i].size / 4; w++)
			bo[i].gpu[w] = 0xff000000u | fake_submits;
	free(hit);
	r->timestamp = fake_submits;
	return 0;
}

static int kgsl(unsigned long request, void *arg)
{
	switch (request) {
	case IOCTL_KGSL_DEVICE_GETPROPERTY:
		return get_property(arg);
	case IOCTL_KGSL_DRAWCTXT_CREATE:
		((struct kgsl_drawctxt_create *)arg)->drawctxt_id = 1;
		return 0;
	case IOCTL_KGSL_DRAWCTXT_DESTROY:
	case IOCTL_KGSL_DEVICE_WAITTIMESTAMP_CTXTID:
		return 0;
	case IOCTL_KGSL_GPUMEM_ALLOC_ID:
		return alloc_id(arg);
	case IOCTL_KGSL_GPUOBJ_INFO: {
		struct kgsl_gpuobj_info *r = arg;
		r->size = bo[r->id].size;
		r->gpuaddr = bo[r->id].iova;
		return 0;
	}
	case IOCTL_KGSL_GPUMEM_FREE_ID:
		return free_id(((struct kgsl_gpumem_free_id *)arg)->id);
	case IOCTL_KGSL_GPUMEM_SYNC_CACHE: {
		int i = ((struct kgsl_gpumem_sync_cache *)arg)->id;
		fake_syncs++;
		if (bo[i].gpu != bo[i].cpu)
			memcpy(bo[i].cpu, bo[i].gpu, bo[i].size);
		return 0;
	}
	case IOCTL_KGSL_GPU_COMMAND:
		return command(arg);
	}
	fprintf(stderr, "fakekgsl: ioctl %lx is not known here\n", request);
	return errno = EINVAL, -1;
}

int ioctl(int fd, unsigned long request, ...)
{
	static int (*real)(int, unsigned long, ...);
	va_list ap;
	va_start(ap, request);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (!real)
		real = dlsym(RTLD_NEXT, "ioctl");
	if (((request >> 8) & 0xff) != KGSL_IOC_TYPE || !is_fake(fd))
		return real(fd, request, arg);
	pthread_mutex_lock(&lock);
	int r = kgsl(request, arg), e = errno;
	pthread_mutex_unlock(&lock);
	errno = e;
	return r;
}

static const char *node(const char *path) { return strcmp(path, NODE) ? path : "/dev/null"; }

#define OPEN(name) \
	int name(const char *path, int flags, ...) \
	{ \
		static int (*real)(const char *, int, ...); \
		va_list ap; \
		va_start(ap, flags); \
		int mode = va_arg(ap, int); \
		va_end(ap); \
		if (!real) \
			real = dlsym(RTLD_NEXT, #name); \
		return real(node(path), flags, mode); \
	}
OPEN(open)
OPEN(open64)

int stat(const char *path, struct stat *s) { return fstatat(AT_FDCWD, node(path), s, 0); }
int stat64(const char *path, struct stat64 *s) { return fstatat64(AT_FDCWD, node(path), s, 0); }

/* a buffer is mapped through the node, at its number in pages */
#define MMAP(name) \
	void *name(void *at, size_t size, int prot, int flags, int fd, off_t offset) \
	{ \
		static void *(*real)(void *, size_t, int, int, int, off_t); \
		if (!real) \
			real = dlsym(RTLD_NEXT, #name); \
		if (fd >= 0 && offset && is_fake(fd)) { \
			fd = bo[offset >> 12].fd; \
			offset = 0; \
		} \
		return real(at, size, prot, flags, fd, offset); \
	}
MMAP(mmap)
MMAP(mmap64)
