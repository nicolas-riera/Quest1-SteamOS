// quest1_fextls: let a FEX guest call the Adreno Vulkan driver.
//
// FEX 2612 runs host code beside a bionic thread pointer. The Adreno driver,
// loaded through libhybris, then checks a stack guard that does not belong to
// the pointer that is current, and guest vulkaninfo aborted in __stack_chk_fail
// (2026-12-27). Restoring one saved pointer around calloc was not enough:
// bionic code has to run on a TLS block copied from the glibc thread, and the
// allocator has to run on the glibc thread pointer (2026-12-28: that pair, with
// the allocator binds redirected, printed Adreno 540 and exit 0).
//
// Steam's fex-compat-tool deletes LD_PRELOAD and keeps LD_AUDIT. This library is
// the audit interface. It does not dlopen: on this glibc, dlopen from an audit
// library segfaults in ld.so. It stays inert unless the executable is FEX, and
// it does not patch FEX text. The session does not export LD_AUDIT: steam-q1
// sets it only when that helper starts, so Steam, its web helpers and Encore
// do not map the auditor.
//
// Inside Steam's container the host Vulkan thunk opens libvulkan.so.1, and
// pressure-vessel's aarch64 override points that name at the system loader.
// LD_LIBRARY_PATH does not win over that override (2026-12-28). la_objsearch
// sends the open to the Quest shim, which is visible as /usr/local outside the
// container and as /run/host/usr/local inside it.
//
// hybris then opens libwayland-server.so.0 and libwayland-egl.so.1 by soname.
// Soldier's container replaces LD_LIBRARY_PATH with its override directories,
// and those directories carry the host libwayland-client but not the host
// server or EGL library (2026-12-28: vulkanplatform_wayland.so loaded the
// container's i386 libwayland-server and Terraria aborted in ws.c). The same
// search redirect sends those two names to the host libraries.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#define MAX_IMPL 8
#define MAX_PENDING 256
#define SIDE_SIZE (512 * 1024)
#define SIDE_NEST 65536

struct tls_state {
	uint64_t owner; // a claim's number << 32 | the thread's id; 0: nobody's
	pid_t pid;      // the process that mapped the record, never changed
	uintptr_t glibc_tp;
	uintptr_t bionic_tp;
	uintptr_t copy_base;
	uintptr_t copy_span;
	int mode;
	int enters;
	int refreshing;
	unsigned char *side_base;
	size_t side_used;
	struct tls_state *next;
};

struct pending {
	uintptr_t base;
	const Elf64_Dyn *dyn;
	char name[96];
};

static struct pending pending[MAX_PENDING];
static int pending_n;
static int fex_exe = -1;
static int active;
static int scanning;
static uintptr_t start_tp;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct tls_state *state_list;
static uint32_t claims;

// This thread's record. glibc clears a new thread's static TLS, also on a stack that it uses again, so a record
// is never taken for that of an earlier thread with the same id. enter_bionic copies this word with the rest of
// the block, so it reads the same on either thread pointer. initial-exec: ld.so itself calls the allocator
// wrappers, and a dynamic TLS access there calls back into ld.so (2026-12-30: endless recursion on x86).
#define STATIC_TLS __attribute__((tls_model("initial-exec")))
static __thread STATIC_TLS struct tls_state *mine;

static void *malloc_impl[MAX_IMPL];
static void *free_impl[MAX_IMPL];
static void *calloc_impl[MAX_IMPL];
static void *realloc_impl[MAX_IMPL];
static void *memalign_impl[MAX_IMPL];
static int malloc_n, free_n, calloc_n, realloc_n, memalign_n;

static void *(*real_android_dlopen)(const char *, int);
static void *(*real_android_dlsym)(void *, const char *);
static void *(*android_dlopen_tramp)(const char *, int);
static void *(*android_dlsym_tramp)(void *, const char *);
static int android_hooked;
static void (*real_pre_init)(void *);
static void (*real_constructors)(void *);
static int linker_hooked;

#if defined(__aarch64__)
static uintptr_t read_tp(void)
{
	uintptr_t value;
	__asm__ volatile("mrs %0, tpidr_el0" : "=r"(value));
	return value;
}

static void write_tp(uintptr_t value)
{
	__asm__ volatile("msr tpidr_el0, %0" :: "r"(value) : "memory");
}
#else
// The host thread test compiles this file on x86. The thread pointer switch is
// the headset's; the test only checks that each thread gets its own state.
static __thread STATIC_TLS uintptr_t host_tp;

static uintptr_t read_tp(void)
{
	return host_tp ? host_tp : (uintptr_t)&host_tp;
}

static void write_tp(uintptr_t value)
{
	host_tp = value;
}
#endif

static pid_t raw_tid(void)
{
	return (pid_t)syscall(SYS_gettid);
}

static int exe_is_fex(void)
{
	char exe[128];
	ssize_t n;
	if (fex_exe >= 0)
		return fex_exe;
	n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n < 4) {
		fex_exe = 0;
		return 0;
	}
	exe[n] = 0;
	fex_exe = strcmp(exe + n - 4, "/FEX") == 0;
	return fex_exe;
}

static size_t state_bytes(void)
{
	return (sizeof(struct tls_state) + 4095u) & ~(size_t)4095u;
}

static void release_memory(struct tls_state *st)
{
	if (st->copy_base && st->copy_span)
		munmap((void *)st->copy_base, st->copy_span);
	if (st->side_base)
		munmap(st->side_base, SIDE_SIZE);
	st->copy_base = 0;
	st->copy_span = 0;
	st->side_base = NULL;
}

static int thread_ended(pid_t pid, pid_t tid)
{
	int saved = errno, ended = syscall(SYS_tgkill, pid, tid, 0) != 0 && errno == ESRCH;
	errno = saved;
	return ended;
}

// A record for a thread that has none, and the memory of every thread that ended. There is no destructor: an
// audit library has a libc of its own, whose pthread_key_create gives numbers that the program's libc gives too,
// while both keep the values in the same place of the thread. The first key here was the program's first key:
// its value became our record, its destructor got it, and ours never ran, so 400 ended threads kept 55 MB
// (2026-12-30, glibc 2.42 under qemu). FEX also ends some threads with a bare exit(), which runs no destructor.
//
// The system calls, one for each living thread's record, are made once in a thread's life. What ended threads
// hold stays until the next thread comes. A thread that is seen as ended cannot come back, and the claim's
// number in `owner` lets one thread only take its record, even when another got the same id meanwhile.
static struct tls_state *claim_state(void)
{
	const pid_t pid = getpid(), tid = raw_tid();
	const uint64_t me = (uint64_t)__atomic_add_fetch(&claims, 1, __ATOMIC_RELAXED) << 32 | (uint32_t)tid;
	struct tls_state *st, *got = NULL, *head;
	uint64_t owner;

	for (st = __atomic_load_n(&state_list, __ATOMIC_ACQUIRE); st; st = st->next) {
		// a forked child has the records of its parent's threads, one of which may be its own: they stay
		if (st->pid != pid)
			continue;
		owner = __atomic_load_n(&st->owner, __ATOMIC_ACQUIRE);
		if (owner ? !thread_ended(st->pid, (pid_t)(uint32_t)owner) : got != NULL)
			continue;
		if (!__atomic_compare_exchange_n(&st->owner, &owner, me, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
			continue;
		release_memory(st);
		if (got)
			__atomic_store_n(&st->owner, 0, __ATOMIC_RELEASE);
		else
			got = st;
	}
	if (!got) {
		// mapped, not allocated: this may run below the allocator wrappers
		got = mmap(NULL, state_bytes(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (got == MAP_FAILED)
			return NULL;
		got->owner = me;
		got->pid = pid;
		head = __atomic_load_n(&state_list, __ATOMIC_ACQUIRE);
		do
			got->next = head;
		while (!__atomic_compare_exchange_n(&state_list, &head, got, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
	}
	got->glibc_tp = read_tp();
	got->bionic_tp = 0;
	got->mode = 0;
	got->enters = 0;
	got->refreshing = 0;
	got->side_used = 0;
	return got;
}

static struct tls_state *state_for_me(void)
{
	if (!mine)
		mine = claim_state();
	return mine;
}

uintptr_t q1_thread_token(void)
{
	struct tls_state *st = state_for_me();
	return st ? (uintptr_t)st : 0;
}

static int thread_in_bionic(void)
{
	struct tls_state *st = mine;
	return st && st->mode && !st->refreshing;
}

static void scan_android(void);

// stdio can allocate. A refresh runs while allocator binds are redirected, so
// the maps walk uses raw reads and a stack buffer (2026-12-28: fopen here
// re-entered the allocator wrappers and guest vulkaninfo stopped returning).
static int read_maps(int (*visit)(const char *line, void *arg), void *arg)
{
	char buf[512];
	char line[320];
	int fd, n, len = 0;
	fd = (int)syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", 0, 0);
	if (fd < 0)
		return -1;
	while ((n = (int)syscall(SYS_read, fd, buf, sizeof buf)) > 0) {
		int i;
		for (i = 0; i < n; i++) {
			if (len + 1 < (int)sizeof line)
				line[len++] = buf[i];
			if (buf[i] != '\n')
				continue;
			line[len] = 0;
			if (visit(line, arg)) {
				syscall(SYS_close, fd);
				return 1;
			}
			len = 0;
		}
	}
	syscall(SYS_close, fd);
	return 0;
}

struct map_query {
	uintptr_t addr;
	uintptr_t start;
	uintptr_t end;
};

static int map_visit(const char *line, void *arg)
{
	struct map_query *q = arg;
	unsigned long a, b;
	if (sscanf(line, "%lx-%lx", &a, &b) != 2)
		return 0;
	if (q->addr >= a && q->addr < b) {
		q->start = a;
		q->end = b;
		return 1;
	}
	return 0;
}

static int mapping_of(uintptr_t addr, uintptr_t *start, uintptr_t *end)
{
	struct map_query q;
	q.addr = addr;
	q.start = 0;
	q.end = 0;
	if (read_maps(map_visit, &q) != 1)
		return -1;
	*start = q.start;
	*end = q.end;
	return 0;
}

static int in_object(uintptr_t base, uintptr_t addr)
{
	const Elf64_Ehdr *eh = (const Elf64_Ehdr *)base;
	const Elf64_Phdr *ph;
	int i;
	if (!base || eh->e_ident[EI_MAG0] != ELFMAG0 || eh->e_phoff == 0 || eh->e_phoff > 4096 ||
	    eh->e_phnum == 0 || eh->e_phnum > 64)
		return 0;
	ph = (const Elf64_Phdr *)(base + eh->e_phoff);
	for (i = 0; i < eh->e_phnum; i++) {
		uintptr_t start, end;
		if (ph[i].p_type != PT_LOAD)
			continue;
		start = base + ph[i].p_vaddr;
		end = start + ph[i].p_memsz;
		if (addr >= start && addr < end)
			return 1;
	}
	return 0;
}

// Copy the thread pointer's own block, not the stack that shares its mapping.
// Bionic reads its guard at tp+40 and the slot at tp-8. glibc's pthread sits
// just below the thread pointer: on this headset pthread_self() is tp-1824,
// and a worker's mapping ends 3680 bytes after that (2026-12-30). The static
// TLS block sits below the pthread; 1888 bytes in a small process. A default
// 8 MB stack is one mapping with that block, and refusing every mapping over
// 1 MB left those threads, the shim's present thread among them, on the glibc
// pointer (review of 2026-12-30).
//
// The copy is made once. Copying glibc's block again on the next call wiped a
// value the driver had written for the thread. It is not recopied around an
// allocator call either: a bionic frame has already saved the guard at +40
// (2026-12-28). The mapping is read only for that first copy, so a neighbour
// that is unmapped later is not read. claim_state unmaps the copy of a thread
// that ended.
#define TLS_HEAD 8192
#define TLS_TAIL_MAX 65536

static unsigned tls_skipped;

static int copy_tls_mapping(struct tls_state *st, uintptr_t tp)
{
	uintptr_t start, end, self, span, copy, offset;

	// The thread pointer stays put for the life of the thread. The copy
	// keeps what bionic and the driver wrote.
	if (st->copy_base && st->bionic_tp && st->glibc_tp == tp)
		return 0;
	if (mapping_of(tp, &start, &end) != 0)
		return -1;
	self = (uintptr_t)pthread_self();
	// pthread and its static TLS are at the high end of a stack mapping, and
	// in a mapping of their own on the main thread. A pthread that is not
	// near the end of the mapping is not that layout.
	if (self < start || self >= end || end - self > TLS_TAIL_MAX) {
		if (!tls_skipped++)
			fprintf(stderr, "quest1_fextls: no TLS copy for this thread\n");
		return -1;
	}
	if (self > start + TLS_HEAD)
		start = self - TLS_HEAD;
	if (tp < start + 64 || tp + 64 > end) {
		if (!tls_skipped++)
			fprintf(stderr, "quest1_fextls: no TLS copy for this thread\n");
		return -1;
	}
	span = end - start;
	offset = tp - start;
	copy = (uintptr_t)mmap(NULL, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (copy == (uintptr_t)MAP_FAILED)
		return -1;
	memcpy((void *)copy, (void *)start, span);
	// Leave the previous copy mapped. A bionic frame may still name it.
	st->copy_base = copy;
	st->copy_span = span;
	st->glibc_tp = tp;
	st->bionic_tp = copy + offset;
	return 0;
}

static int prepare_bionic_tls(struct tls_state *st)
{
	return copy_tls_mapping(st, read_tp());
}

static void enter_bionic(void)
{
	struct tls_state *st;
	if (!active)
		return;
	st = state_for_me();
	if (!st)
		return;
	if (st->mode) {
		st->enters++;
		return;
	}
	if (prepare_bionic_tls(st) != 0)
		return;
	write_tp(st->bionic_tp);
	st->mode = 1;
	st->enters = 1;
}

static void leave_bionic(void)
{
	struct tls_state *st = mine;
	if (!st || !st->mode)
		return;
	if (st->enters > 1) {
		st->enters--;
		return;
	}
	write_tp(st->glibc_tp);
	st->mode = 0;
	st->enters = 0;
}

static uintptr_t enter_glibc(void)
{
	uintptr_t saved = read_tp();
	struct tls_state *st = mine;
	if (st && st->mode && st->glibc_tp && saved != st->glibc_tp)
		write_tp(st->glibc_tp);
	return saved;
}

static void resume_tp(uintptr_t saved)
{
	struct tls_state *st = mine;
	if (st && st->mode) {
		// Put the bionic pointer back without recopying the TLS block. The
		// allocator call ran on the glibc pointer; the bionic frame that called
		// it still expects the guard it saved from this copy.
		write_tp(st->bionic_tp);
		return;
	}
	write_tp(saved);
}

static pthread_mutex_t impl_lock = PTHREAD_MUTEX_INITIALIZER;

static int impl_index(void **tab, int *n, void *fn)
{
	int i;
	// Two threads can bind the allocator at once. Without the lock both can
	// take the same slot, and each then calls the other's function.
	pthread_mutex_lock(&impl_lock);
	for (i = 0; i < *n; i++)
		if (tab[i] == fn) {
			pthread_mutex_unlock(&impl_lock);
			return i;
		}
	if (*n >= MAX_IMPL || !fn) {
		pthread_mutex_unlock(&impl_lock);
		return -1;
	}
	tab[*n] = fn;
	i = (*n)++;
	pthread_mutex_unlock(&impl_lock);
	return i;
}

// libbionictls allocates its fake TLS from its constructor. A bind redirect
// that switches the thread pointer that early crashed ld.so (2026-12-28:
// FEX true exited 139 in q1_calloc1). Switch only while this thread is on
// the bionic copy.
static void *call_malloc(int i, size_t n)
{
	void *(*real)(size_t) = malloc_impl[i];
	uintptr_t saved;
	void *p;
	if (!real)
		return NULL;
	if (!thread_in_bionic())
		return real(n);
	saved = enter_glibc();
	p = real(n);
	resume_tp(saved);
	return p;
}

static void call_free(int i, void *p)
{
	void (*real)(void *) = free_impl[i];
	uintptr_t saved;
	if (!real)
		return;
	if (!thread_in_bionic()) {
		real(p);
		return;
	}
	saved = enter_glibc();
	real(p);
	resume_tp(saved);
}

static void *call_calloc(int i, size_t n, size_t m)
{
	void *(*real)(size_t, size_t) = calloc_impl[i];
	uintptr_t saved;
	void *p;
	if (!real)
		return NULL;
	if (!thread_in_bionic())
		return real(n, m);
	saved = enter_glibc();
	p = real(n, m);
	resume_tp(saved);
	return p;
}

static void *call_realloc(int i, void *p, size_t n)
{
	void *(*real)(void *, size_t) = realloc_impl[i];
	uintptr_t saved;
	void *out;
	if (!real)
		return NULL;
	if (!thread_in_bionic())
		return real(p, n);
	saved = enter_glibc();
	out = real(p, n);
	resume_tp(saved);
	return out;
}

static int call_memalign(int i, void **mem, size_t align, size_t size)
{
	int (*real)(void **, size_t, size_t) = memalign_impl[i];
	uintptr_t saved;
	int rc;
	if (!real)
		return 12;
	if (!thread_in_bionic())
		return real(mem, align, size);
	saved = enter_glibc();
	rc = real(mem, align, size);
	resume_tp(saved);
	return rc;
}

#define WRAP_MALLOC(i) static void *q1_malloc##i(size_t n) { return call_malloc(i, n); }
#define WRAP_FREE(i) static void q1_free##i(void *p) { call_free(i, p); }
#define WRAP_CALLOC(i) static void *q1_calloc##i(size_t n, size_t m) { return call_calloc(i, n, m); }
#define WRAP_REALLOC(i) static void *q1_realloc##i(void *p, size_t n) { return call_realloc(i, p, n); }
#define WRAP_MEMALIGN(i) static int q1_memalign##i(void **m, size_t a, size_t s) { return call_memalign(i, m, a, s); }
#define WRAP_ALL(i) WRAP_MALLOC(i) WRAP_FREE(i) WRAP_CALLOC(i) WRAP_REALLOC(i) WRAP_MEMALIGN(i)
WRAP_ALL(0) WRAP_ALL(1) WRAP_ALL(2) WRAP_ALL(3) WRAP_ALL(4) WRAP_ALL(5) WRAP_ALL(6) WRAP_ALL(7)

static void *const malloc_wrap[MAX_IMPL] = {
	(void *)q1_malloc0, (void *)q1_malloc1, (void *)q1_malloc2, (void *)q1_malloc3,
	(void *)q1_malloc4, (void *)q1_malloc5, (void *)q1_malloc6, (void *)q1_malloc7,
};
static void *const free_wrap[MAX_IMPL] = {
	(void *)q1_free0, (void *)q1_free1, (void *)q1_free2, (void *)q1_free3,
	(void *)q1_free4, (void *)q1_free5, (void *)q1_free6, (void *)q1_free7,
};
static void *const calloc_wrap[MAX_IMPL] = {
	(void *)q1_calloc0, (void *)q1_calloc1, (void *)q1_calloc2, (void *)q1_calloc3,
	(void *)q1_calloc4, (void *)q1_calloc5, (void *)q1_calloc6, (void *)q1_calloc7,
};
static void *const realloc_wrap[MAX_IMPL] = {
	(void *)q1_realloc0, (void *)q1_realloc1, (void *)q1_realloc2, (void *)q1_realloc3,
	(void *)q1_realloc4, (void *)q1_realloc5, (void *)q1_realloc6, (void *)q1_realloc7,
};
static void *const memalign_wrap[MAX_IMPL] = {
	(void *)q1_memalign0, (void *)q1_memalign1, (void *)q1_memalign2, (void *)q1_memalign3,
	(void *)q1_memalign4, (void *)q1_memalign5, (void *)q1_memalign6, (void *)q1_memalign7,
};

static int wrapped_in(void *fn, void *const *tab)
{
	int i;
	for (i = 0; i < MAX_IMPL; i++)
		if (fn == tab[i])
			return 1;
	return 0;
}

static int is_wrapper(void *fn)
{
	return wrapped_in(fn, malloc_wrap) || wrapped_in(fn, free_wrap) || wrapped_in(fn, calloc_wrap) ||
	       wrapped_in(fn, realloc_wrap) || wrapped_in(fn, memalign_wrap);
}

static void *wrapper_for(const char *name, void *current)
{
	int i;
	if (!name || !current || is_wrapper(current))
		return NULL;
	if (strcmp(name, "malloc") == 0) {
		i = impl_index(malloc_impl, &malloc_n, current);
		return i < 0 ? NULL : malloc_wrap[i];
	}
	if (strcmp(name, "free") == 0) {
		i = impl_index(free_impl, &free_n, current);
		return i < 0 ? NULL : free_wrap[i];
	}
	if (strcmp(name, "calloc") == 0) {
		i = impl_index(calloc_impl, &calloc_n, current);
		return i < 0 ? NULL : calloc_wrap[i];
	}
	if (strcmp(name, "realloc") == 0) {
		i = impl_index(realloc_impl, &realloc_n, current);
		return i < 0 ? NULL : realloc_wrap[i];
	}
	if (strcmp(name, "posix_memalign") == 0) {
		i = impl_index(memalign_impl, &memalign_n, current);
		return i < 0 ? NULL : memalign_wrap[i];
	}
	return NULL;
}

struct prot_query {
	uintptr_t addr;
	int prot;
	int found;
};

static int prot_visit(const char *line, void *arg)
{
	struct prot_query *q = arg;
	unsigned long a, b;
	char perm[8];
	if (sscanf(line, "%lx-%lx %7s", &a, &b, perm) != 3)
		return 0;
	if (q->addr < a || q->addr >= b)
		return 0;
	q->prot = 0;
	if (perm[0] == 'r')
		q->prot |= PROT_READ;
	if (perm[1] == 'w')
		q->prot |= PROT_WRITE;
	if (perm[2] == 'x')
		q->prot |= PROT_EXEC;
	q->found = 1;
	return 1;
}

static int page_prot(uintptr_t page)
{
	struct prot_query q;
	q.addr = page;
	q.prot = 0;
	q.found = 0;
	if (read_maps(prot_visit, &q) != 1 || !q.found)
		return -1;
	return q.prot;
}

static void restore_prot(uintptr_t page, int prot)
{
	// A GOT page is often read-only and not executable. Putting execute back
	// on it, or leaving it writable, is not the protection it had.
	if (prot < 0)
		prot = PROT_READ;
	mprotect((void *)page, 4096, prot);
}

static int patch_slot(uintptr_t slot, void *value)
{
	uintptr_t page = slot & ~(uintptr_t)0xfff;
	int two = (slot & 0xfff) > 0xff8;
	int prot0 = page_prot(page);
	int prot1 = two ? page_prot(page + 4096) : 0;
	if (mprotect((void *)page, two ? 8192 : 4096, PROT_READ | PROT_WRITE) != 0)
		return -1;
	*(void **)slot = value;
	restore_prot(page, prot0);
	if (two)
		restore_prot(page + 4096, prot1);
	return 0;
}

static uintptr_t dyn_ptr(uintptr_t base, uintptr_t ptr)
{
	if (ptr && ptr < base)
		return base + ptr;
	return ptr;
}

static int table_is_rela(const Elf64_Rela *rela, size_t bytes, int jump_slot)
{
	size_t n, i, seen = 0;
	if (!rela || bytes < sizeof(Elf64_Rela) || ((uintptr_t)rela & 7))
		return 0;
	n = bytes / sizeof(Elf64_Rela);
	if (n > 100000)
		return 0;
	for (i = 0; i < n && seen < 8; i++) {
		unsigned type = ELF64_R_TYPE(rela[i].r_info);
		if (!type)
			continue;
		seen++;
		if (jump_slot && type != R_AARCH64_JUMP_SLOT)
			return 0;
		if (!jump_slot && type != R_AARCH64_GLOB_DAT && type != R_AARCH64_RELATIVE &&
		    type != R_AARCH64_ABS64 && type != R_AARCH64_JUMP_SLOT)
			return 0;
	}
	return seen > 0;
}

static int patch_rela(uintptr_t base, const Elf64_Rela *rela, size_t bytes, const Elf64_Sym *syms, const char *str,
		      int jump_slot)
{
	int patched = 0;
	if (!syms || !str || !table_is_rela(rela, bytes, jump_slot))
		return 0;
	for (size_t i = 0; i < bytes / sizeof(Elf64_Rela); i++) {
		unsigned type = ELF64_R_TYPE(rela[i].r_info);
		unsigned symi = ELF64_R_SYM(rela[i].r_info);
		const char *name;
		void *wrap, *current;
		uintptr_t slot;
		if (jump_slot && type != R_AARCH64_JUMP_SLOT)
			continue;
		if (!jump_slot && type != R_AARCH64_GLOB_DAT)
			continue;
		if (!syms[symi].st_name)
			continue;
		name = str + syms[symi].st_name;
		if (strcmp(name, "malloc") && strcmp(name, "free") && strcmp(name, "calloc") &&
		    strcmp(name, "realloc") && strcmp(name, "posix_memalign"))
			continue;
		slot = rela[i].r_offset;
		if (slot < base)
			slot += base;
		if (slot & 7)
			continue;
		{
			uintptr_t map_start, map_end;
			if (mapping_of(slot, &map_start, &map_end) != 0 || slot + sizeof(void *) > map_end)
				continue;
		}
		current = *(void **)slot;
		if (!current)
			continue;
		// A lazy JUMP_SLOT still points at this object's PLT stub. Saving that
		// stub as the allocator and calling it later entered the resolver with
		// the wrong index (2026-12-28: libgralloc malloc died in ld.so).
		// Leave the slot alone; la_symbind redirects the bind when it resolves.
		if (in_object(base, (uintptr_t)current))
			continue;
		wrap = wrapper_for(name, current);
		if (!wrap || current == wrap)
			continue;
		// 2026-12-28: an unchecked relocation table made this write land on the
		// saved calloc pointer, and FEX true then died in ld.so.
		if (patch_slot(slot, wrap) == 0)
			patched++;
	}
	return patched;
}

static int patch_dyn(uintptr_t base, const Elf64_Dyn *dyn)
{
	const Elf64_Rela *jmprel = NULL, *rela = NULL;
	const Elf64_Sym *syms = NULL;
	const char *str = NULL;
	size_t pltrelsz = 0, relasz = 0;
	int hops = 0;
	if (!dyn)
		return 0;
	for (; dyn->d_tag != DT_NULL && hops < 128; dyn++, hops++) {
		uintptr_t ptr = dyn_ptr(base, dyn->d_un.d_ptr);
		if (dyn->d_tag == DT_JMPREL)
			jmprel = (const Elf64_Rela *)ptr;
		else if (dyn->d_tag == DT_PLTRELSZ)
			pltrelsz = dyn->d_un.d_val;
		else if (dyn->d_tag == DT_RELA)
			rela = (const Elf64_Rela *)ptr;
		else if (dyn->d_tag == DT_RELASZ)
			relasz = dyn->d_un.d_val;
		else if (dyn->d_tag == DT_SYMTAB)
			syms = (const Elf64_Sym *)ptr;
		else if (dyn->d_tag == DT_STRTAB)
			str = (const char *)ptr;
	}
	return patch_rela(base, jmprel, pltrelsz, syms, str, 1) + patch_rela(base, rela, relasz, syms, str, 0);
}

static int skip_object(const char *name)
{
	if (!name || !name[0])
		return 0;
	return strstr(name, "libquest1_fextls") || strstr(name, "ld-linux") || strstr(name, "linux-vdso");
}

static uint32_t gnu_symbol_count(const uint32_t *gnu)
{
	uint32_t nbuckets = gnu[0], symoffset = gnu[1], bloom_size = gnu[2];
	const uint32_t *buckets = (const uint32_t *)(gnu + 4 + bloom_size * 2);
	const uint32_t *chains;
	uint32_t last = 0, i, sym;
	if (!nbuckets || !bloom_size)
		return 0;
	for (i = 0; i < nbuckets; i++)
		if (buckets[i] > last)
			last = buckets[i];
	if (last < symoffset)
		return symoffset;
	chains = buckets + nbuckets;
	sym = last;
	while ((chains[sym - symoffset] & 1) == 0)
		sym++;
	return sym + 1;
}

static uintptr_t symbol_addr(uintptr_t base, const char *want)
{
	const Elf64_Ehdr *eh = (const Elf64_Ehdr *)base;
	const Elf64_Phdr *ph;
	const Elf64_Dyn *dyn = NULL;
	const Elf64_Sym *syms = NULL;
	const char *str = NULL;
	const uint32_t *hash = NULL, *gnu = NULL;
	uint32_t count = 0, i;
	int hops = 0;
	if (!base || eh->e_ident[EI_MAG0] != ELFMAG0)
		return 0;
	ph = (const Elf64_Phdr *)(base + eh->e_phoff);
	for (i = 0; i < eh->e_phnum; i++)
		if (ph[i].p_type == PT_DYNAMIC)
			dyn = (const Elf64_Dyn *)(base + ph[i].p_vaddr);
	if (!dyn)
		return 0;
	for (; dyn->d_tag != DT_NULL && hops < 128; dyn++, hops++) {
		uintptr_t ptr = dyn_ptr(base, dyn->d_un.d_ptr);
		if (dyn->d_tag == DT_SYMTAB)
			syms = (const Elf64_Sym *)ptr;
		else if (dyn->d_tag == DT_STRTAB)
			str = (const char *)ptr;
		else if (dyn->d_tag == DT_HASH)
			hash = (const uint32_t *)ptr;
		else if (dyn->d_tag == DT_GNU_HASH)
			gnu = (const uint32_t *)ptr;
	}
	if (!syms || !str)
		return 0;
	if (hash)
		count = hash[1];
	else if (gnu)
		count = gnu_symbol_count(gnu);
	for (i = 0; i < count; i++)
		if (syms[i].st_name && strcmp(str + syms[i].st_name, want) == 0)
			return base + syms[i].st_value;
	return 0;
}

static uintptr_t bias_from_header(uintptr_t map0)
{
	const Elf64_Ehdr *eh = (const Elf64_Ehdr *)map0;
	const Elf64_Phdr *ph;
	if (eh->e_ident[EI_MAG0] != ELFMAG0 || eh->e_ident[EI_MAG1] != ELFMAG1 ||
	    eh->e_ident[EI_MAG2] != ELFMAG2 || eh->e_ident[EI_MAG3] != ELFMAG3 ||
	    eh->e_ident[EI_CLASS] != ELFCLASS64 || eh->e_machine != EM_AARCH64 ||
	    eh->e_phoff == 0 || eh->e_phoff > 4096 || eh->e_phnum == 0 || eh->e_phnum > 64)
		return 0;
	ph = (const Elf64_Phdr *)(map0 + eh->e_phoff);
	for (int i = 0; i < eh->e_phnum; i++)
		if (ph[i].p_type == PT_LOAD && ph[i].p_offset == 0)
			return map0 - ph[i].p_vaddr;
	return 0;
}

static int pc_relative(uint32_t insn)
{
	if ((insn & 0x7c000000) == 0x14000000)
		return 1;
	if ((insn & 0x9f000000) == 0x90000000 || (insn & 0x9f000000) == 0x10000000)
		return 1;
	if ((insn & 0x3b000000) == 0x18000000)
		return 1;
	if ((insn & 0x7e000000) == 0x34000000 || (insn & 0x7e000000) == 0x36000000)
		return 1;
	return 0;
}

static void *map_near(uintptr_t target)
{
	uintptr_t delta;
	for (delta = 0x100000; delta < 64u * 1024u * 1024u; delta += 0x100000) {
		uintptr_t hints[2];
		int n;
		hints[0] = (target + delta) & ~(uintptr_t)0xfff;
		hints[1] = target > delta ? (target - delta) & ~(uintptr_t)0xfff : 0;
		for (n = 0; n < 2; n++) {
			void *got;
			if (!hints[n])
				continue;
			got = mmap((void *)hints[n], 4096, PROT_READ | PROT_WRITE,
				   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
			if (got != MAP_FAILED && (uintptr_t)got == hints[n])
				return got;
			if (got != MAP_FAILED)
				munmap(got, 4096);
		}
	}
	return MAP_FAILED;
}

static int branch_imm(uintptr_t from, uintptr_t to, uint32_t *out)
{
	long delta = ((long)to - (long)from) / 4;
	if ((from & 3) || (to & 3) || delta < -(1L << 25) || delta >= (1L << 25))
		return -1;
	*out = 0x14000000u | ((uint32_t)delta & 0x03ffffffu);
	return 0;
}

static uint32_t relocate_adrp(uint32_t insn, uintptr_t from, uintptr_t to)
{
	uint32_t rd = insn & 0x1f;
	int64_t immlo = (insn >> 29) & 3;
	int64_t immhi = (insn >> 5) & 0x7ffff;
	int64_t imm = (immhi << 2) | immlo;
	uintptr_t dest;
	int64_t next;
	if (imm & (1 << 20))
		imm -= 1 << 21;
	dest = (from & ~(uintptr_t)0xfff) + (uintptr_t)(imm << 12);
	next = ((int64_t)(dest & ~(uintptr_t)0xfff) - (int64_t)(to & ~(uintptr_t)0xfff)) >> 12;
	return 0x90000000u | (((uint32_t)next & 3u) << 29) | ((((uint32_t)next >> 2) & 0x7ffffu) << 5) | rd;
}

// android_dlopen starts with ADRP, so a 16-byte absolute jump cannot replace its
// first instructions. A nearby stub is reached by one branch, and the trampoline
// runs the relocated ADRP before the rest of the function.
static int install_branch(uintptr_t target, void *hook, void **real)
{
	uint32_t first, branch;
	uint32_t *stub, *tramp;
	uintptr_t page = target & ~(uintptr_t)0xfff;
	if (!target || (target & 3))
		return -1;
	first = *(uint32_t *)target;
	if ((first & 0x9f000000) != 0x90000000 && pc_relative(first))
		return -1;
	stub = map_near(target);
	if (stub == MAP_FAILED)
		return -1;
	stub[0] = 0x58000050;
	stub[1] = 0xd61f0200;
	*(uint64_t *)(stub + 2) = (uintptr_t)hook;
	if (mprotect(stub, 4096, PROT_READ | PROT_EXEC) != 0) {
		munmap(stub, 4096);
		return -1;
	}
	tramp = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (tramp == MAP_FAILED) {
		munmap(stub, 4096);
		return -1;
	}
	tramp[0] = ((first & 0x9f000000) == 0x90000000) ? relocate_adrp(first, target, (uintptr_t)tramp) : first;
	tramp[1] = 0x58000050;
	tramp[2] = 0xd61f0200;
	*(uint64_t *)(tramp + 3) = target + 4;
	if (mprotect(tramp, 4096, PROT_READ | PROT_EXEC) != 0 || branch_imm(target, (uintptr_t)stub, &branch) != 0) {
		munmap(stub, 4096);
		munmap(tramp, 4096);
		return -1;
	}
	if (mprotect((void *)page, 4096, PROT_READ | PROT_WRITE) != 0) {
		munmap(stub, 4096);
		munmap(tramp, 4096);
		return -1;
	}
	*(uint32_t *)target = branch;
	mprotect((void *)page, 4096, PROT_READ | PROT_EXEC);
	__builtin___clear_cache((char *)target, (char *)target + 4);
	__builtin___clear_cache((char *)stub, (char *)stub + 16);
	__builtin___clear_cache((char *)tramp, (char *)tramp + 20);
	*real = tramp;
	return 0;
}

static int install_one(uintptr_t target, void *hook, void **real)
{
	uint32_t saved[4];
	uint32_t *tramp;
	uint32_t *code = (uint32_t *)target;
	uintptr_t page = target & ~(uintptr_t)0xfff;
	size_t len = ((target & 0xfff) > 0xff0) ? 8192 : 4096;
	int i;
	if (!target || (target & 3))
		return -1;
	memcpy(saved, code, sizeof saved);
	for (i = 0; i < 4; i++)
		if (pc_relative(saved[i]))
			return -1;
	tramp = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (tramp == MAP_FAILED)
		return -1;
	memcpy(tramp, saved, sizeof saved);
	tramp[4] = 0x58000050;
	tramp[5] = 0xd61f0200;
	*(uint64_t *)(tramp + 6) = target + 16;
	if (mprotect(tramp, 4096, PROT_READ | PROT_EXEC) != 0) {
		munmap(tramp, 4096);
		return -1;
	}
	if (mprotect((void *)page, len, PROT_READ | PROT_WRITE) != 0) {
		munmap(tramp, 4096);
		return -1;
	}
	code[0] = 0x58000050;
	code[1] = 0xd61f0200;
	*(uint64_t *)(code + 2) = (uintptr_t)hook;
	mprotect((void *)page, len, PROT_READ | PROT_EXEC);
	__builtin___clear_cache((char *)target, (char *)target + 16);
	__builtin___clear_cache((char *)tramp, (char *)tramp + 32);
	*real = tramp;
	return 0;
}

static void scan_android(void);
static void hook_hybris(uintptr_t base);
static void hook_linker(uintptr_t map0);

static void *android_dlopen(const char *filename, int flag)
{
	void *handle;
	void *(*real)(const char *, int) = android_dlopen_tramp ? android_dlopen_tramp : real_android_dlopen;
	if (!real)
		return NULL;
	scan_android();
	enter_bionic();
	handle = real(filename, flag);
	leave_bionic();
	scan_android();
	return handle;
}

static void *wrap_vk(void *real);
static void *raw_gipa;
static void *raw_gdpa;

static void *android_dlsym(void *handle, const char *symbol)
{
	void *sym;
	void *(*real)(void *, const char *) = android_dlsym_tramp ? android_dlsym_tramp : real_android_dlsym;
	if (!real)
		return NULL;
	enter_bionic();
	sym = real(handle, symbol);
	leave_bionic();
	if (sym && symbol && strcmp(symbol, "vkGetInstanceProcAddr") == 0)
		raw_gipa = sym;
	if (sym && symbol && strcmp(symbol, "vkGetDeviceProcAddr") == 0)
		raw_gdpa = sym;
	// 2026-12-28: the TLS copy alone still aborted guest vulkaninfo. Each
	// resolved driver entry has to run on that copy, on a side stack, or the
	// bionic stack check fails.
	if (sym)
		return wrap_vk(sym);
	return sym;
}

static void hook_pre_init(void *self)
{
	scan_android();
	real_pre_init(self);
}

static void hook_constructors(void *self)
{
	scan_android();
	real_constructors(self);
}

// libhybris can hand each bionic import to hybris_set_hook_callback. That
// callback keeps one function, and libbionictls already registers it for the
// Android properties when the shim loads. Replacing it would drop that hook.
// The callback also does not return the implementation it replaced, so a
// wrapper could not call the real allocator (2026-12-28). The GOT patches and
// the inline hooks of android_dlopen and android_dlsym stay: those two are
// host calls, not bionic imports.
static void hook_hybris(uintptr_t base)
{
	uintptr_t dlopen_fn, dlsym_fn;
	if (android_hooked || !base)
		return;
	dlopen_fn = symbol_addr(base, "android_dlopen");
	dlsym_fn = symbol_addr(base, "android_dlsym");
	if (!dlopen_fn || !dlsym_fn)
		return;
	real_android_dlopen = (void *(*)(const char *, int))dlopen_fn;
	real_android_dlsym = (void *(*)(void *, const char *))dlsym_fn;
	android_hooked = 1;
	if (install_one(dlopen_fn, (void *)android_dlopen, (void **)&android_dlopen_tramp) != 0 &&
	    install_branch(dlopen_fn, (void *)android_dlopen, (void **)&android_dlopen_tramp) != 0)
		android_dlopen_tramp = NULL;
	if (install_one(dlsym_fn, (void *)android_dlsym, (void **)&android_dlsym_tramp) != 0 &&
	    install_branch(dlsym_fn, (void *)android_dlsym, (void **)&android_dlsym_tramp) != 0)
		android_dlsym_tramp = NULL;
}

static void hook_linker(uintptr_t map0)
{
	uintptr_t base, pre, ctors;
	if (linker_hooked)
		return;
	base = bias_from_header(map0);
	if (!base)
		return;
	pre = symbol_addr(base, "_ZN6soinfo26call_pre_init_constructorsEv");
	ctors = symbol_addr(base, "_ZN6soinfo17call_constructorsEv");
	if (!pre || !ctors)
		return;
	linker_hooked = 1;
	if (install_one(pre, (void *)hook_pre_init, (void **)&real_pre_init) != 0)
		return;
	install_one(ctors, (void *)hook_constructors, (void **)&real_constructors);
}

// libhybris maps Android libraries with its own loader, so the glibc auditor
// never sees them. The Adreno driver is one of those libraries.
struct scan_state {
	char seen[256];
};

static int scan_visit(const char *line, void *arg)
{
	struct scan_state *scan = arg;
	unsigned long start, end, off;
	char path[256];
	uintptr_t base;
	const Elf64_Ehdr *eh;
	if (sscanf(line, "%lx-%lx %*s %lx %*s %*s %255s", &start, &end, &off, path) != 4)
		return 0;
	if (off != 0 || strcmp(path, scan->seen) == 0 || skip_object(path))
		return 0;
	if (strstr(path, "libhybris-common")) {
		snprintf(scan->seen, sizeof scan->seen, "%s", path);
		base = bias_from_header(start);
		hook_hybris(base);
		return 0;
	}
	if (strstr(path, "/libhybris/linker/")) {
		snprintf(scan->seen, sizeof scan->seen, "%s", path);
		hook_linker(start);
		return 0;
	}
	if (!strstr(path, "/system/") && !strstr(path, "/vendor/") && !strstr(path, "/apex/") &&
	    !strstr(path, "vulkan.msm8998.so"))
		return 0;
	snprintf(scan->seen, sizeof scan->seen, "%s", path);
	base = bias_from_header(start);
	if (!base)
		return 0;
	eh = (const Elf64_Ehdr *)start;
	{
		const Elf64_Phdr *ph = (const Elf64_Phdr *)(base + eh->e_phoff);
		const Elf64_Dyn *dyn = NULL;
		int i;
		for (i = 0; i < eh->e_phnum; i++)
			if (ph[i].p_type == PT_DYNAMIC)
				dyn = (const Elf64_Dyn *)(base + ph[i].p_vaddr);
		patch_dyn(base, dyn);
	}
	return 0;
}

static void scan_android(void)
{
	struct scan_state scan;
	uintptr_t saved;
	if (!active || scanning)
		return;
	scanning = 1;
	saved = enter_glibc();
	scan.seen[0] = 0;
	read_maps(scan_visit, &scan);
	resume_tp(saved);
	scanning = 0;
}

static void patch_pending(void)
{
	int i;
	uintptr_t saved;
	if (!active)
		return;
	saved = enter_glibc();
	pthread_mutex_lock(&lock);
	for (i = 0; i < pending_n; i++) {
		if (skip_object(pending[i].name))
			continue;
		patch_dyn(pending[i].base, pending[i].dyn);
		if (pending[i].name[0] && strstr(pending[i].name, "libhybris-common"))
			hook_hybris(pending[i].base);
	}
	pending_n = 0;
	pthread_mutex_unlock(&lock);
	scan_android();
	resume_tp(saved);
}

__attribute__((constructor)) static void init(void)
{
	if (!exe_is_fex())
		return;
	start_tp = read_tp();
	active = 1;
}

unsigned int la_version(unsigned int version)
{
	(void)version;
	if (exe_is_fex() && !start_tp) {
		start_tp = read_tp();
		active = 1;
	}
	return 2;
}

static int soname_is(const char *name, const char *soname)
{
	const char *base;

	if (!name || !*name)
		return 0;
	base = strrchr(name, '/');
	base = base ? base + 1 : name;
	return strcmp(base, soname) == 0;
}

static const char *first_readable(const char *const *paths, unsigned n)
{
	unsigned i;

	for (i = 0; i < n; i++)
		if (access(paths[i], R_OK) == 0)
			return paths[i];
	return NULL;
}

static const char *shim_vulkan_path(void)
{
	static const char *const paths[] = {
		"/usr/local/lib/quest1-vk-steam/libvulkan.so.1",
		"/run/host/usr/local/lib/quest1-vk-steam/libvulkan.so.1",
	};

	return first_readable(paths, sizeof paths / sizeof paths[0]);
}

static const char *host_wayland_path(const char *name)
{
	static const char *const server[] = {
		"/run/host/usr/lib/libwayland-server.so.0",
		"/usr/lib/libwayland-server.so.0",
	};
	static const char *const egl[] = {
		"/run/host/usr/lib/libwayland-egl.so.1",
		"/usr/lib/libwayland-egl.so.1",
	};

	// An open that already names the host library stays on that path.
	if (strstr(name, "/run/host/usr/lib/") || strstr(name, "/usr/lib/libwayland-"))
		return NULL;
	if (soname_is(name, "libwayland-server.so.0"))
		return first_readable(server, sizeof server / sizeof server[0]);
	if (soname_is(name, "libwayland-egl.so.1"))
		return first_readable(egl, sizeof egl / sizeof egl[0]);
	return NULL;
}

char *la_objsearch(const char *name, uintptr_t *cookie, unsigned int flag)
{
	const char *redirect;

	(void)cookie;
	(void)flag;
	if (!exe_is_fex() || !name)
		return (char *)name;
	if (soname_is(name, "libvulkan.so.1")) {
		// The shim opens hybris by absolute path. Leave that open, and an open
		// that already names the shim, on the path the caller asked for.
		if (strstr(name, "quest1-vk-steam") || strstr(name, "/opt/hybris/"))
			return (char *)name;
		redirect = shim_vulkan_path();
		return redirect ? (char *)redirect : (char *)name;
	}
	redirect = host_wayland_path(name);
	return redirect ? (char *)redirect : (char *)name;
}

unsigned int la_objopen(struct link_map *map, long lmid, uintptr_t *cookie)
{
	(void)lmid;
	if (cookie)
		*cookie = 0;
	if (!active || !map)
		return 0;
	if (cookie && map->l_name && strstr(map->l_name, "libquest1_fextls"))
		*cookie = 1;
	if (pending_n < MAX_PENDING) {
		pending[pending_n].base = map->l_addr;
		pending[pending_n].dyn = map->l_ld;
		pending[pending_n].name[0] = 0;
		if (map->l_name)
			snprintf(pending[pending_n].name, sizeof pending[pending_n].name, "%s", map->l_name);
		pending_n++;
	}
	if (skip_object(map->l_name))
		return 0;
	return LA_FLG_BINDTO | LA_FLG_BINDFROM;
}

uintptr_t la_symbind64(Elf64_Sym *sym, unsigned int ndx, uintptr_t *refcook, uintptr_t *defcook,
		       unsigned int *flags, const char *symname)
{
	uintptr_t real = sym ? sym->st_value : 0;
	void *wrap;
	(void)ndx;
	(void)refcook;
	(void)flags;
	if (!active || !symname || !real)
		return real;
	if (defcook && *defcook == 1)
		return real;
	// Do not redirect android_dlopen here. The entry hook already sends those
	// calls to the wrapper, and a redirected bind made the wrapper call itself
	// (2026-12-28: guest vulkaninfo logged 16001 nested opens and never returned).
	wrap = wrapper_for(symname, (void *)real);
	return wrap ? (uintptr_t)wrap : real;
}

void la_activity(uintptr_t *cookie, unsigned int flag)
{
	(void)cookie;
	if (flag == LA_ACT_CONSISTENT)
		patch_pending();
}

#define MAX_WRAP 1024

// The stubs are all written before the first is given out, and are never writable again: each reads its function
// from the data page behind them. Written one by one, with the block writable and not executable meanwhile, a
// function that one thread looked up ended another thread that was calling one (2026-12-30, 3 runs of 3 in qemu).
struct wrap_block {
	uint32_t code[MAX_WRAP][4];
	void *real[MAX_WRAP];
	void *generic;
};

static struct wrap_block *wraps;
static int wrap_n;
static pthread_mutex_t wrap_lock = PTHREAD_MUTEX_INITIALIZER;

void q1_enter_bionic(void)
{
	enter_bionic();
}

void q1_leave_bionic(void)
{
	leave_bionic();
}

void *q1_side_push(void)
{
	struct tls_state *st = state_for_me();
	void *top;

	if (!st)
		return NULL;
	if (!st->side_base) {
		void *mem = mmap(NULL, SIDE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (mem == MAP_FAILED)
			return NULL;
		st->side_base = mem;
		st->side_used = 0;
	}
	if (st->side_used + SIDE_NEST > SIDE_SIZE)
		return NULL;
	st->side_used += SIDE_NEST;
	top = st->side_base + SIDE_SIZE - st->side_used + SIDE_NEST;
	return (void *)((uintptr_t)top & ~(uintptr_t)15);
}

void q1_side_pop(void)
{
	struct tls_state *st = mine;
	if (st && st->side_used >= SIDE_NEST)
		st->side_used -= SIDE_NEST;
}

void *q1_vk_wrap_result(void *real, void *ret)
{
	if (ret && (real == raw_gipa || real == raw_gdpa))
		return wrap_vk(ret);
	return ret;
}

extern void q1_vk_generic(void);

static uint32_t load_literal(int reg, const void *insn, const void *data)
{
	return 0x58000000u | (uint32_t)(((const char *)data - (const char *)insn) / 4) << 5 | (uint32_t)reg;
}

static struct wrap_block *make_wraps(void)
{
	struct wrap_block *b = mmap(NULL, sizeof *b, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	int i;

	if (b == MAP_FAILED)
		return NULL;
	for (i = 0; i < MAX_WRAP; i++) {
		b->code[i][0] = load_literal(16, &b->code[i][0], &b->real[i]);
		b->code[i][1] = load_literal(17, &b->code[i][1], &b->generic);
		b->code[i][2] = 0xd61f0220; // br x17
		b->code[i][3] = 0xd503201f; // nop
	}
	b->generic = (void *)q1_vk_generic;
	__builtin___clear_cache((char *)b->code, (char *)b->code + sizeof b->code);
	if (mprotect(b->code, sizeof b->code, PROT_READ | PROT_EXEC) != 0) {
		munmap(b, sizeof *b);
		return NULL;
	}
	return b;
}

static void *wrap_vk(void *real)
{
	void *stub = real;
	int i;

	if (!real)
		return NULL;
	pthread_mutex_lock(&wrap_lock);
	if (!wraps)
		wraps = make_wraps();
	if (wraps) {
		for (i = 0; i < wrap_n && wraps->real[i] != real; i++)
			;
		if (i < MAX_WRAP) {
			if (i == wrap_n) {
				wraps->real[i] = real;
				wrap_n++;
			}
			stub = wraps->code[i];
		}
	}
	pthread_mutex_unlock(&wrap_lock);
	return stub;
}

_Static_assert(sizeof(((struct wrap_block *)0)->code) % 4096 == 0, "the stubs share no page with their data");

#if defined(__aarch64__)
__asm__(
".text\n"
".global q1_vk_generic\n"
".type q1_vk_generic, %function\n"
"q1_vk_generic:\n"
"  mov x9, sp\n"
"  stp x29, x30, [sp, #-288]!\n"
"  stp x19, x20, [sp, #224]\n"
"  str x21, [sp, #248]\n"
"  str x9, [sp, #240]\n"
"  stp x0, x1, [sp, #16]\n"
"  stp x2, x3, [sp, #32]\n"
"  stp x4, x5, [sp, #48]\n"
"  stp x6, x7, [sp, #64]\n"
"  stp x8, x16, [sp, #80]\n"
"  stp q0, q1, [sp, #96]\n"
"  stp q2, q3, [sp, #128]\n"
"  stp q4, q5, [sp, #160]\n"
"  stp q6, q7, [sp, #192]\n"
"  bl q1_side_push\n"
"  cbz x0, 6f\n"
"  mov x21, x0\n"
"  mov x10, sp\n"
"  sub x11, x21, #288\n"
"  mov x12, #288\n"
"5:\n"
"  ldp x13, x14, [x10], #16\n"
"  stp x13, x14, [x11], #16\n"
"  subs x12, x12, #16\n"
"  b.ne 5b\n"
"  sub x19, x21, #288\n"
"  mov sp, x19\n"
"  bl q1_enter_bionic\n"
"  ldp x0, x1, [x19, #16]\n"
"  ldp x2, x3, [x19, #32]\n"
"  ldp x4, x5, [x19, #48]\n"
"  ldp x6, x7, [x19, #64]\n"
"  ldr x8, [x19, #80]\n"
"  ldr x16, [x19, #88]\n"
"  ldp q0, q1, [x19, #96]\n"
"  ldp q2, q3, [x19, #128]\n"
"  ldp q4, q5, [x19, #160]\n"
"  ldp q6, q7, [x19, #192]\n"
"  ldr x9, [x19, #240]\n"
"  mov sp, x9\n"
"  blr x16\n"
"  stp x0, x1, [x19, #16]\n"
"  stp q0, q1, [x19, #96]\n"
"  mov sp, x19\n"
"  ldr x0, [x19, #88]\n"
"  ldr x1, [x19, #16]\n"
"  bl q1_vk_wrap_result\n"
"  str x0, [x19, #16]\n"
"  bl q1_leave_bionic\n"
"  bl q1_side_pop\n"
"  ldp x0, x1, [x19, #16]\n"
"  ldp q0, q1, [x19, #96]\n"
"  ldr x9, [x19, #240]\n"
"  ldr x21, [x19, #248]\n"
"  ldr x20, [x19, #232]\n"
"  ldr x10, [x19, #224]\n"
"  ldp x29, x30, [x19]\n"
"  mov x19, x10\n"
"  mov sp, x9\n"
"  ret\n"
"6:\n"
"  brk #0\n"
);
#else
void q1_vk_generic(void)
{
}
#endif
