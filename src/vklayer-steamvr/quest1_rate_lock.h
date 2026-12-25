// quest1_rate_lock.h: a Quest game at 72 frames a second whatever rate the panels run at (2026-12-25, docs/quest-games.md, "72, whatever the panels run at").
//
// These games are made for 72 Hz and for this very CPU: at 104 Hz one that needs 11 ms misses every other vsync and has 52 to 58 frames a second. The owner's
// idea: SteamVR at 72 while such a game runs, and the panels, with Monado, at the rate chosen. SteamVR has a rate for each application
// (preferredRefreshRate under its key): driver_quest1 gives the game's 72, so vrcompositor presents for that, and the game is told 13.9 ms a frame. What is
// left is here: Monado is still asked for the panels' own rate, and vrcompositor's vblanks come from a clock of 72 Hz. The clock is a share of the panels'
// measured period (9 of 13 at 104 Hz, 4 of 5 at 90, 9 of 10 at 80), so that the two never drift against each other. driver_quest1 answers
// GetTimeSinceLastVsync from the same clock: the times that poses are predicted for come from there, and off the panels' vsyncs they would jump by
// up to 9.6 ms from one frame to the next. Monado turns each frame to where the head is at each of the panels' vsyncs, as ever.
//
// The page has two writers, each with fields of its own. The driver's word counts for a moment only: a vrserver that ends, or a game that crashed, leaves
// nothing behind. At 60 Hz nothing is locked: the game gets the panels' vblanks.
//
// Used by the layer (C) and by driver_quest1 (C++). test_rate_lock.c checks it on the PC.
#pragma once
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define Q1_LOCK_FILE "/dev/shm/quest1-ratelock"
#define Q1_LOCK_HZ 72u
//! The driver says it twice a second
#define Q1_LOCK_STALE_NS 2000000000ll
//! And for so long after the game's end: SteamVR takes some 15 s to go back to its own rate, and is at 72 until then. Without a word the panels
//! were asked for that 72: at the end of a game they went from 90 to 72 and back (2026-12-25), at 104 Hz with a power cycle each way
#define Q1_LOCK_AFTER_NS 40000000000ll
//! A clock whose last vblank is older has stopped (the headset is not worn)
#define Q1_LOCK_CLOCK_STALE_NS 500000000ll

struct q1_rate_lock
{
	//! driver_quest1, while a Quest game runs: the rate chosen for the panels, by its name (0: none runs), and when it said so
	uint32_t panel_hz;
	uint32_t seq; //!< the layer's: odd while it writes the clock
	int64_t said_ns;
	//! vrcompositor's layer: its last vblank (CLOCK_MONOTONIC) and their period, 0: they are the panels'
	int64_t vblank_ns, period_ns;
	uint64_t count;
};

static inline struct q1_rate_lock *q1_lock_map(const char *path)
{
	const int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return NULL;
	struct stat st;
	void *m = MAP_FAILED;
	if (fstat(fd, &st) == 0 && (st.st_size >= (off_t)sizeof(struct q1_rate_lock) || ftruncate(fd, sizeof(struct q1_rate_lock)) == 0))
		m = mmap(NULL, sizeof(struct q1_rate_lock), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	return m == MAP_FAILED ? NULL : (struct q1_rate_lock *)m;
}

//! The driver: a Quest game runs and the panels are to have `hz`; 0: none runs
static inline void q1_lock_say(struct q1_rate_lock *l, uint32_t hz, int64_t now)
{
	__atomic_store_n(&l->said_ns, now, __ATOMIC_RELAXED);
	__atomic_store_n(&l->panel_hz, hz, __ATOMIC_RELEASE);
}

//! The driver: whether it speaks for the panels' rate, a game running or just over. `ran`: when one last did, kept by the caller
static inline bool q1_lock_holds(bool runs, int64_t now, int64_t *ran)
{
	if (runs)
		*ran = now;
	return runs || (*ran && now - *ran < Q1_LOCK_AFTER_NS);
}

//! The rate the panels are to have while a Quest game runs, 0: none runs, vrcompositor's own word goes
static inline uint32_t q1_lock_panel(const struct q1_rate_lock *l, int64_t now)
{
	const uint32_t hz = l ? __atomic_load_n(&l->panel_hz, __ATOMIC_ACQUIRE) : 0;
	const int64_t said = hz ? __atomic_load_n(&l->said_ns, __ATOMIC_RELAXED) : 0; // (signed: said after `now` was read is fresh too)
	return hz && now - said < Q1_LOCK_STALE_NS ? hz : 0;
}

//! The period of vrcompositor's vblanks when they are not the panels', 0: they are. `want`: the rate vrcompositor presents for, `hz` and `per`: the
//! panels' now. Only the driver's word starts it: SteamVR at a lower rate than the panels is otherwise a change of rate under way
static inline int64_t q1_lock_period(uint32_t panel, uint32_t want, uint32_t hz, int64_t per)
{
	return panel && want && want < hz ? per * hz / want : 0;
}

//! The layer: a vblank at `at`, the next one `period` later; 0: the vblanks are the panels' again
static inline void q1_lock_tick(struct q1_rate_lock *l, int64_t at, int64_t period)
{
	if (!period && !__atomic_load_n(&l->period_ns, __ATOMIC_RELAXED))
		return;
	const uint32_t s = l->seq | 1; // odd already: a vrcompositor died in the middle of this, and the page outlives it
	__atomic_store_n(&l->seq, s, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	__atomic_store_n(&l->vblank_ns, at, __ATOMIC_RELAXED);
	__atomic_store_n(&l->period_ns, period, __ATOMIC_RELAXED);
	__atomic_store_n(&l->count, l->count + 1, __ATOMIC_RELAXED);
	__atomic_store_n(&l->seq, s + 1, __ATOMIC_RELEASE);
}

//! The driver: vrcompositor's last vblank and how many there were; false: ask the panels
static inline bool q1_lock_clock(const struct q1_rate_lock *l, int64_t now, int64_t *vblank, int64_t *period, uint64_t *count)
{
	for (int i = 0; l && i < 1000; i++) {
		const uint32_t s = __atomic_load_n(&l->seq, __ATOMIC_ACQUIRE);
		if (s & 1)
			continue;
		const int64_t v = __atomic_load_n(&l->vblank_ns, __ATOMIC_RELAXED), p = __atomic_load_n(&l->period_ns, __ATOMIC_RELAXED);
		const uint64_t c = __atomic_load_n(&l->count, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&l->seq, __ATOMIC_RELAXED) != s)
			continue;
		if (!p || now - v > Q1_LOCK_CLOCK_STALE_NS)
			return false;
		*vblank = v;
		*period = p;
		*count = c;
		return true;
	}
	return false;
}

//! The rate a game gets in SteamVR when the panels are to have `panel`: 72, or 60 with them. `has`: what stands under its key (0: nothing). One
//! that somebody chose for this game, neither of the two, is kept: 0
static inline uint32_t q1_lock_game_hz(uint32_t panel, float has)
{
	const uint32_t hz = panel && panel < Q1_LOCK_HZ ? panel : Q1_LOCK_HZ;
	const bool ours = has <= 0 || (has > 59 && has < 61) || (has > 71 && has < 73);
	return ours ? hz : 0;
}
