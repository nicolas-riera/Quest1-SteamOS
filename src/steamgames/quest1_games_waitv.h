// quest1_games_waitv.h: futex_waitv for Wine's "fsync", which this kernel lacks.
//
// With fsync a Windows event or semaphore is a number in shared memory, and threads wait for it with a futex. Without it each wait and
// each signal is a question to wineserver, one at a time: 12.6 % of the main thread's time in Sopwith VR, 0.8 % with it (2026-12-26).
// Wine's fsync wants futex_waitv (Linux 5.16: wait for any of several futexes); this kernel is 4.4. Wine makes that call and its
// wake-ups through libc's syscall(), which is answered here:
//
// - A thread that waits for several futexes has a futex of its own (a slot in a shared file). It notes in a table that it waits for each
//   of them, looks at them once more, and sleeps on its own.
// - Whoever wakes a futex looks in the table and wakes those slots as well. The table goes by the place in the page, which is the same in
//   every process. Two futexes at the same place cost a needless wake-up: Wine looks again and goes on waiting.
// - Within a process the address tells them apart, for Wine maps each page once: a second table, the process's own, goes by it. Without
//   that a big game wakes itself for nothing: 79,000 times a second in Budget Cuts, 17 % of its main thread's time (2026-12-30).
// - A slot that was woken and has not gone back to sleep is not woken again, nor is one whose thread ended in its sleep.
//
// Everything else goes to the kernel as it is, and so does futex_waitv where the kernel has it. PROTON_NO_FSYNC=1, Proton's own switch,
// goes back to wineserver.
#ifndef QUEST1_GAMES_WAITV_H
#define QUEST1_GAMES_WAITV_H
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define WAITV_CALL 449 // __NR_futex_waitv
#define WAITV_SLOTS 1024
#define WAITV_PLACES 256
#define WAITV_MOST 128 // futexes in one call, as in the kernel
#define WAITV_HERE 2048 // places in the process's own table
#define WAITV_FILE "/dev/shm/quest1-waitv2" // another number whenever the lines below change

enum { WAITV_WAKE = 1, WAITV_WAIT_BITSET = 9, WAITV_REALTIME = 256 };

struct waitv_shared {
	_Atomic uint64_t waiting[WAITV_PLACES][WAITV_SLOTS / 64];
	struct {
		_Atomic int woken; //!< 0: asleep or about to be
		_Atomic int owner; //!< a thread's id; 0: free
		_Atomic int process; //!< the owner's
	} slot[WAITV_SLOTS];
};

static _Atomic uint64_t waitv_here[WAITV_HERE][WAITV_SLOTS / 64]; //!< who of this process waits, by address
static _Atomic int waitv_process; //!< its id; 0: not asked yet

struct waitv_one { //!< struct futex_waitv
	uint64_t value, address;
	uint32_t flags, reserved;
};

static long waitv_raw(long n, long a, long b, long c, long d, long e, long f)
{
#ifdef __aarch64__
	register long x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c;
	register long x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
	__asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
	return x0;
#else // a test on a PC
	register long r10 __asm__("r10") = d, r8 __asm__("r8") = e, r9 __asm__("r9") = f;
	long r;
	__asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
	return r;
#endif
}

//! The kernel's answer as libc gives it.
static long waitv_answer(long r)
{
	if (r < 0 && r >= -4095) {
		errno = (int)-r;
		return -1;
	}
	return r;
}

static void waitv_forked(void) { atomic_store(&waitv_process, 0); }

static int waitv_me(void)
{
	static _Atomic bool told;
	int me = atomic_load(&waitv_process);
	if (!me) {
		if (!atomic_exchange(&told, true))
			pthread_atfork(NULL, NULL, waitv_forked);
		me = (int)waitv_raw(SYS_getpid, 0, 0, 0, 0, 0, 0);
		atomic_store(&waitv_process, me);
	}
	return me;
}

static struct waitv_shared *waitv_file(void)
{
	static struct waitv_shared *_Atomic at;
	struct waitv_shared *s = atomic_load(&at);
	if (s)
		return s;
	int fd = open(WAITV_FILE, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return NULL;
	void *p = ftruncate(fd, sizeof(*s)) ? MAP_FAILED : mmap(NULL, sizeof(*s), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return NULL;
	if (atomic_compare_exchange_strong(&at, &s, (struct waitv_shared *)p))
		return p;
	munmap(p, sizeof(*s)); // another thread was first
	return s;
}

static bool waitv_take(struct waitv_shared *s, unsigned i, int from, int me)
{
	return atomic_compare_exchange_strong(&s->slot[i].owner, &from, me);
}

//! This thread's slot, for as long as it lives (-1: none left); those of threads that are gone are taken over. A process forked by a
//! thread that has one must not wait here before it calls exec: it would share the slot. Wine's do not.
static int waitv_slot(struct waitv_shared *s)
{
	static __thread int mine; // + 1
	if (mine)
		return mine - 1;
	int me = (int)waitv_raw(SYS_gettid, 0, 0, 0, 0, 0, 0);
	// a thread before us may have had our id: its slot first, so that no two slots carry one id
	for (unsigned i = 0; i < WAITV_SLOTS && !mine; i++)
		if (atomic_load(&s->slot[i].owner) == me)
			mine = (int)i + 1;
	for (unsigned k = 0; k < WAITV_SLOTS && !mine; k++)
		if (waitv_take(s, (me + k) % WAITV_SLOTS, 0, me))
			mine = (int)((me + k) % WAITV_SLOTS) + 1;
	for (unsigned i = 0; i < WAITV_SLOTS && !mine; i++) {
		int owner = atomic_load(&s->slot[i].owner);
		if (waitv_raw(SYS_kill, owner, 0, 0, 0, 0, 0) == -ESRCH && waitv_take(s, i, owner, me))
			mine = (int)i + 1;
	}
	if (mine) {
		atomic_store(&s->slot[mine - 1].process, waitv_me());
		for (unsigned p = 0; p < WAITV_PLACES; p++) // what a thread that ended in its sleep left
			atomic_fetch_and(&s->waiting[p][(mine - 1) / 64], ~(1ull << ((mine - 1) & 63)));
	}
	return mine - 1;
}

static unsigned waitv_place(uint64_t address) { return (unsigned)(address & 4095) >> 4; }
static unsigned waitv_place_here(uint64_t address) { return (unsigned)((address >> 2) * 0x9E3779B97F4A7C15ull >> 53); }

static long waitv_sleep(const void *on, int value, const struct timespec *end, int clock)
{
	long op = WAITV_WAIT_BITSET | (end && clock == CLOCK_REALTIME ? WAITV_REALTIME : 0); // both take a point in time
	return waitv_raw(SYS_futex, (long)on, op, value, (long)end, 0, 0xffffffffL);
}

static long waitv_any(const struct waitv_one *w, unsigned n, const struct timespec *end, int clock)
{
	if (n == 1)
		return waitv_sleep((const void *)(uintptr_t)w->address, (int)w->value, end, clock);
	struct waitv_shared *s = waitv_file();
	int mine = s ? waitv_slot(s) : -1;
	if (mine < 0) { // Wine looks again: not at once
		const struct timespec ms = {0, 1000000};
		waitv_raw(SYS_nanosleep, (long)&ms, 0, 0, 0, 0, 0);
		return -EAGAIN;
	}
	_Atomic int *own = &s->slot[mine].woken;
	const uint64_t bit = 1ull << (mine & 63);
	atomic_store(own, 0); // before the values are looked at: who finds it 1 from here on has changed one that is looked at below
	for (unsigned i = 0; i < n; i++) {
		atomic_fetch_or(&waitv_here[waitv_place_here(w[i].address)][mine / 64], bit); // first: who sees the other looks here
		atomic_fetch_or(&s->waiting[waitv_place(w[i].address)][mine / 64], bit);
	}
	atomic_thread_fence(memory_order_seq_cst);
	bool same = true;
	for (unsigned i = 0; i < n && same; i++)
		same = atomic_load((_Atomic int *)(uintptr_t)w[i].address) == (int)w[i].value;
	long r = same ? waitv_sleep(own, 0, end, clock) : -EAGAIN;
	for (unsigned i = 0; i < n; i++) {
		atomic_fetch_and(&s->waiting[waitv_place(w[i].address)][mine / 64], ~bit);
		atomic_fetch_and(&waitv_here[waitv_place_here(w[i].address)][mine / 64], ~bit);
	}
	return r;
}

//! Wine has changed the value and is about to wake its waiters: first those that wait for several.
static void waitv_wake(uint64_t address)
{
	struct waitv_shared *s = waitv_file();
	if (!s)
		return;
	atomic_thread_fence(memory_order_seq_cst);
	const int me = waitv_me();
	const unsigned place = waitv_place(address), here = waitv_place_here(address);
	for (unsigned i = 0; i < WAITV_SLOTS / 64; i++)
		for (uint64_t m = atomic_load(&s->waiting[place][i]); m; m &= m - 1) {
			const unsigned k = i * 64 + (unsigned)__builtin_ctzll(m);
			if (atomic_load(&s->slot[k].process) == me && !(atomic_load(&waitv_here[here][i]) & (m & -m)))
				continue; // one of ours, and it waits for another
			if (!atomic_exchange(&s->slot[k].woken, 1))
				waitv_raw(SYS_futex, (long)&s->slot[k].woken, WAITV_WAKE, 1, 0, 0, 0);
		}
}

static bool waitv_in_kernel(void)
{
#ifdef WAITV_TEST
	return false;
#endif
	static _Atomic int known; // 1 yes, 2 no
	int k = atomic_load_explicit(&known, memory_order_relaxed);
	if (!k) {
		k = waitv_raw(WAITV_CALL, 0, 0, 0, 0, 0, 0) == -ENOSYS ? 2 : 1;
		atomic_store_explicit(&known, k, memory_order_relaxed);
	}
	return k == 1;
}

static long waitv_syscall(long n, long a, long b, long c, long d, long e, long f)
{
	if (n == WAITV_CALL && !waitv_in_kernel()) {
		if (!a || b < 1 || b > WAITV_MOST || c)
			return waitv_answer(-EINVAL); // how Wine asks whether the call is there: any answer but ENOSYS
		return waitv_answer(waitv_any((const struct waitv_one *)a, (unsigned)b, (const struct timespec *)d, (int)e));
	}
	if (n == SYS_futex && b == WAITV_WAKE && !waitv_in_kernel())
		waitv_wake((uint64_t)a);
	return waitv_answer(waitv_raw(n, a, b, c, d, e, f));
}
#endif
