// quest1_app_pick.h: when vrcompositor takes a game's picture, told to the game, so that none is handed over just as one is taken (2026-12-25,
// docs/quest-games.md, "Handed over beside the pick").
//
// SPDX-License-Identifier: GPL-3.0-or-later
// The same file twice, but for the licence of the folder it is in: src/vklayer-steamvr/quest1_app_pick.h (our Vulkan layer in vrcompositor, which writes the page) and
// src/questgames/files/src/encore/app_pick.h (the engine of Encore's games, which reads it). tests/test_encore.py compares them.
//
// vrcompositor takes the newest picture that the GPU is done with, once a period. SteamVR lets a game's frame begin, and with it the one before be
// handed over, at a moment of its own, which moves: 2 ms before the pick all along at 72 Hz, from 8 to 12.6 to 4 ms after it at 90 Hz. A picture that is
// done about when one is taken is in time or is not, by a few tenths of a millisecond: the one before is shown again, then one is never shown. A
// song of a game that made 67 pictures a second had 58 of them shown, with the GPU 61 % busy (measured, 2026-12-25).
//
// So a picture is handed over in a window only: from Q1_PICK_AFTER_NS after a pick, past its jitter, to half a period after it, which leaves the GPU the
// other half. In a model on the traced times (72 Hz) 131 of 150 picks have a new picture without this, as measured (129), and 150 with it. Handing over
// just before the next pick instead would save 5 ms of the pictures' age, but a game that draws for 11 to 14 of 13.9 ms is late for it too often: 124
// to 146 of 150. What is seen as trembling is the age's spread, 13 to 15 ms from one picture to the next, and 0.5 to 1.5 with the window.
//
// Nothing here is a constant of SteamVR's: the pick's moment and period are measured at each frame, and when the page is missing, old or odd nobody waits.
#pragma once
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define Q1_PICK_FILE "/dev/shm/quest1-app-pick"
#define Q1_PICK_MAGIC 0x314b5051u
//! A page that vrcompositor has not written for so long says nothing: no app's picture is shown, or none by our layer
#define Q1_PICK_STALE_NS 100000000ll
#define Q1_PICK_AFTER_NS 1500000ll

struct q1_app_pick
{
	uint32_t magic, seq; //!< seq: odd while it is written
	int64_t pick_ns;     //!< the last pick (CLOCK_MONOTONIC)
	int64_t period_ns;   //!< from one to the next, 0: not known yet
	int64_t shown_ns;    //!< from a pick to the panels showing its frame, averaged, 0: not known
};

static inline struct q1_app_pick *q1_pick_map(const char *path, bool write)
{
	const int fd = open(path, (write ? O_RDWR | O_CREAT : O_RDONLY) | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (fd < 0)
		return (struct q1_app_pick *)0;
	struct stat st;
	void *m = MAP_FAILED;
	if (fstat(fd, &st) == 0 && (st.st_size >= (off_t)sizeof(struct q1_app_pick) || (write && ftruncate(fd, sizeof(struct q1_app_pick)) == 0)))
		m = mmap((void *)0, sizeof(struct q1_app_pick), write ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	return m == MAP_FAILED ? (struct q1_app_pick *)0 : (struct q1_app_pick *)m;
}

//! The layer's: the picks' period, from the picks
struct q1_pick_clock
{
	int64_t last_ns, period_ns;
	unsigned odd; //!< intervals in a row that were not a period
};

//! A pick at `now`: the period as known then, 0 while it is not. One that is a frame late or missing does not count; a new rate is taken after
//! eight that agree with it.
static inline int64_t q1_pick_period(struct q1_pick_clock *c, int64_t now)
{
	const int64_t d = now - c->last_ns, off = d - c->period_ns;
	const bool first = !c->last_ns || d <= 0 || d > Q1_PICK_STALE_NS;
	c->last_ns = now;
	if (first) {
		c->period_ns = 0;
		c->odd = 0;
	} else if (!c->period_ns) {
		c->period_ns = d > 8000000 && d < 18000000 ? d : 0;
	} else if (off * 8 < c->period_ns && -off * 8 < c->period_ns) {
		c->period_ns += off / 16;
		c->odd = 0;
	} else if (++c->odd >= 8) {
		c->period_ns = 0;
		c->odd = 0;
	}
	return c->period_ns;
}

static inline void q1_pick_say(struct q1_app_pick *p, int64_t pick, int64_t period, int64_t shown)
{
	const uint32_t s = p->seq | 1; // odd already: a vrcompositor died in the middle of this, and the page outlives it
	__atomic_store_n(&p->seq, s, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	__atomic_store_n(&p->magic, Q1_PICK_MAGIC, __ATOMIC_RELAXED);
	__atomic_store_n(&p->pick_ns, pick, __ATOMIC_RELAXED);
	__atomic_store_n(&p->period_ns, period, __ATOMIC_RELAXED);
	__atomic_store_n(&p->shown_ns, shown, __ATOMIC_RELAXED);
	__atomic_store_n(&p->seq, s + 1, __ATOMIC_RELEASE);
}

//! The game's: what the page says, false when it says nothing that can be used at `now`
static inline bool q1_pick_read(const struct q1_app_pick *p, int64_t now, struct q1_app_pick *out)
{
	for (int i = 0; p && i < 100; i++) {
		const uint32_t s = __atomic_load_n(&p->seq, __ATOMIC_ACQUIRE);
		if (s & 1)
			continue;
		out->magic = __atomic_load_n(&p->magic, __ATOMIC_RELAXED);
		out->seq = s;
		out->pick_ns = __atomic_load_n(&p->pick_ns, __ATOMIC_RELAXED);
		out->period_ns = __atomic_load_n(&p->period_ns, __ATOMIC_RELAXED);
		out->shown_ns = __atomic_load_n(&p->shown_ns, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&p->seq, __ATOMIC_RELAXED) == s)
			return out->magic == Q1_PICK_MAGIC && out->period_ns > 8000000 && out->period_ns < 18000000 && now - out->pick_ns < Q1_PICK_STALE_NS &&
			       out->pick_ns - now < out->period_ns;
	}
	return false;
}

//! How long a picture that could be handed over at `now` waits for the window: never as long as a period
static inline int64_t q1_pick_hold(const struct q1_app_pick *p, int64_t now)
{
	int64_t at = (now - p->pick_ns) % p->period_ns; // since the last pick
	if (at < 0)
		at += p->period_ns;
	if (at < Q1_PICK_AFTER_NS)
		return Q1_PICK_AFTER_NS - at;
	return at <= p->period_ns / 2 ? 0 : p->period_ns - at + Q1_PICK_AFTER_NS;
}

//! When the panels show a picture that is handed over at `now`, in the window: at the next pick, 0 when that is not known
static inline int64_t q1_pick_display(const struct q1_app_pick *p, int64_t now)
{
	int64_t at = (now - p->pick_ns) % p->period_ns;
	if (at < 0)
		at += p->period_ns;
	return p->shown_ns > 0 ? now - at + p->period_ns + p->shown_ns : 0;
}
