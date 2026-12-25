// Unit test of quest1_vblank_phase.h: a model of vrcompositor's frames (a start a fixed time after its vblank, a render time
// with jitter) settles with its frames ready just before Monado's ticks, for any load, and follows a change of load.
// Build: gcc -std=gnu11 -O2 test_vblank_phase.c -o test_vblank_phase
#include "quest1_vblank_phase.h"
#include <stdio.h>
#include <stdlib.h>

static int64_t PER = 13923500ll;
#define MS(x) ((int64_t)((x) * 1e6))

static int failed;
#define CHECK(c, ...) \
	do { \
		if (!(c)) { \
			failed++; \
			printf("FAILED line %d: ", __LINE__); \
			printf(__VA_ARGS__); \
			printf("\n"); \
		} \
	} while (0)

//! -1..1, the same numbers on every system: with rand(), other ones failed on macOS and Windows (2026-12-22)
static uint32_t seed = 1;
static double noise(void)
{
	seed = seed * 1664525u + 1013904223u;
	return ((seed >> 16) % 2001 - 1000.0) / 1000.0;
}

struct result
{
	int late;          // frames that a tick had to do without
	double wait, step; // mean wait before the tick (ms), largest move of the vblank between two frames (ms)
};

static int64_t shown;
static double quick; //!< every third frame takes this much less: the GPU renders it between two of Monado's warps

//! n frames of `render` ms +- `jitter`, started `start` ms after their vblank; ticks 1.42 ms after each vsync
static struct result run(int64_t *off, int n, double start, double render, double jitter)
{
	static int64_t vblank; // the last one
	struct result r = {0};
	int64_t last = *off;
	int64_t slot = 0;
	for (int i = 0; i < n; i++) {
		// as the layer's vblank thread: the first one at least half a period after the last
		int64_t from = vblank + PER / 2 - *off;
		vblank = (from + PER - 1) / PER * PER + *off;
		int64_t ready = vblank + MS(start + render + jitter * noise() - (i % 3 ? 0 : quick));
		int64_t tick = MS(1.42);
		int64_t taken = (ready - tick + PER - 1) / PER; // the tick that shows it
		if (i && taken != slot + 1)
			r.late++; // two in a period, or none
		slot = taken;
		r.wait += (tick + taken * PER - ready) / 1e6 / n;
		*off = q1_phase_frame(*off, ready, tick, PER, &shown);
		int64_t d = llabs(*off - last);
		if (d > PER / 2)
			d = PER - d; // round the period
		if (d / 1e6 > r.step)
			r.step = d / 1e6;
		last = *off;
	}
	return r;
}

//! vrcompositor over a stream at 104 Hz: a frame needs `work` ms of the GPU, which has `share` of its time for it. For `sec` seconds; how often the
//! rate changed, and the frames a second of the last half
static struct q1_load load;
static uint64_t load_now = 1000000000ull;
static int64_t gpu_free;
static double loaded(double sec, double work, double share, int *changes)
{
	const int64_t per = 9640000;
	const uint64_t end = load_now + (uint64_t)(sec * 1e9), half = load_now + (uint64_t)(sec * 5e8);
	int n = 0, every = load.every ? load.every : 1;
	*changes = 0;
	while (load_now < end) {
		const int64_t begin = (int64_t)load_now > gpu_free ? (int64_t)load_now : gpu_free;
		if (begin - (int64_t)load_now > 3 * MS(work / share)) { // (no image is free)
			load_now += (uint64_t)per;
			continue;
		}
		gpu_free = begin + MS(work * (1 + 0.2 * noise()) / share);
		const int e = q1_load_frame(&load, gpu_free - (int64_t)load_now, per, load_now);
		*changes += e != every;
		every = e;
		n += load_now >= half;
		load_now += (uint64_t)(per * e);
	}
	return n / (sec / 2);
}

static void test_load(void)
{
	int c;
	// time enough: every vblank
	double f = loaded(20, 3.5, 0.6, &c);
	CHECK(c == 0 && f > 103, "%d changes, %.1f fps", c, f);
	// not for 104 a second, but for 52: evenly, and tried again seldom
	f = loaded(60, 4.5, 0.35, &c);
	CHECK(load.every == 2 && f > 50 && f < 56 && c <= 9, "%d changes, %.1f fps, every %d", c, f, load.every);
	// not for 52 either
	f = loaded(60, 4.5, 0.2, &c);
	CHECK(load.every == 3 && f > 33 && f < 38, "%d changes, %.1f fps, every %d", c, f, load.every);
	// the spectator leaves, the dashboard closes: all of them again, half a minute later at most
	f = loaded(80, 3.5, 0.6, &c);
	CHECK(load.every == 1 && f > 103, "%.1f fps, every %d", f, load.every);
	// or at once, when hardly anything is left to draw
	f = loaded(60, 4.5, 0.2, &c);
	f = loaded(4, 0.7, 0.6, &c);
	CHECK(load.every == 1 && f > 100, "%.1f fps, every %d", f, load.every);
	// one slow frame is no reason
	load.every = 0;
	for (int i = 0; i < 200; i++, load_now += 9640000)
		CHECK(q1_load_frame(&load, i % 50 == 20 ? 60000000 : 3000000, 9640000, load_now) == 1, "frame %d", i);
}

int main(void)
{
	test_load();
	// from anywhere, at any load: settled within 3 s, then no frame late and all of them ready 2 to 5 ms before the tick
	for (double from = 0; from > -13.9; from -= 0.7)
		for (double render = 1; render < 13; render += 1.3) {
			int64_t off = MS(from);
			run(&off, 216, 9.5, render, 0.8);
			struct result r = run(&off, 720, 9.5, render, 0.8);
			CHECK(r.late == 0, "from %.1f, %.1f ms: %d late", from, render, r.late);
			CHECK(r.wait > 2 && r.wait < 5, "from %.1f, %.1f ms: ready %.2f ms before", from, render, r.wait);
			CHECK(off <= 0 && off > -PER, "offset %lld", (long long)off);
		}
	// the dashboard opens over a game and closes: the frames cross the tick while the vblanks follow, the ones around it come late
	// or not with their jitter (0 to 11 of them in 720, over 60 sequences), never a vblank more than 3 % of a period sooner
	int64_t off = 0;
	for (uint32_t s = 1; s <= 60; s++) {
		seed = s * 7919;
		off = 0;
		run(&off, 720, 9.5, 1, 0.3);
		struct result up = run(&off, 720, 9.5, 8.5, 1), down = run(&off, 720, 9.5, 1, 0.3);
		CHECK(up.late <= 12 && down.late <= 3, "sequence %u: %d late as it opens, %d as it closes", s, up.late, down.late);
		CHECK(up.step < 0.42 * 0.5 && down.step < 0.42 * 0.5, "moved by %.2f, %.2f ms", up.step, down.step);
	}
	// a single slow frame moves nothing much
	int64_t before = off;
	run(&off, 1, 9.5, 6, 0);
	CHECK(llabs(off - before) <= Q1_PHASE_EARLIER_NS, "one slow frame: %lld", (long long)(off - before));
	// at 104 Hz one frame in three is done 5.8 ms sooner than the others: the vblanks stay where they are, and no tick goes without a frame
	PER = 9639600;
	quick = 5.8;
	off = 0;
	run(&off, 1000, 6.9, 8, 0.3);
	const int64_t there = off;
	const struct result r = run(&off, 4000, 6.9, 8, 0.3);
	CHECK(r.late == 0, "one in three sooner: %d late", r.late);
	CHECK(llabs(off - there) < MS(1), "one in three sooner: the vblanks moved from %.2f to %.2f ms", there / 1e6, off / 1e6);
	// at 60 Hz, light frames and heavy ones: ready before their tick
	PER = 16708800;
	quick = 0;
	for (int work = 2; work <= 14; work += 4) {
		off = 0;
		run(&off, 3000, 12.5, work, 0.3);
		const struct result slow = run(&off, 3000, 12.5, work, 0.3);
		CHECK(slow.late == 0, "60 Hz, %d ms: %d late", work, slow.late);
	}
	PER = 9639600;
	quick = 5.8;
	// vrcompositor's vblank thread: from one answer it sleeps 97 % of a period, then waits for the next tick. Its CPU wakes it up to 0.1 ms
	// late, 1 ms one time in 50, and the ticks move by 0.15 ms now and then: at 104 Hz it comes after the tick at times. It has every tick all
	// the same
	seed = 11;
	double tick = 0, told = 0;
	int lost = 0;
	const double per = PER / 1e6;
	for (int i = 0; i < 20000; i++) {
		seed = seed * 1103515245 + 12345;
		const double wake = told + 0.97 * per + (seed >> 16) % ((seed >> 4) % 50 ? 100 : 1000) / 1000.0;
		tick += per - ((seed >> 8) % 5 == 0 ? 0.15 : 0);
		if (wake > tick && !q1_tick_at_once(MS(wake - tick), PER)) {
			tick += per; // the next one
			lost++;
		}
		told = wake > tick ? wake : tick;
	}
	CHECK(lost == 0, "%d ticks lost", lost);
	CHECK(!q1_tick_at_once(MS(6), PER) && q1_tick_at_once(MS(4), PER), "half a period");
	// every vblank, or every other one while its frames are empty: on the panels' grid, wherever it last was, and all of them again at once
	for (int k = 0; k < 2000; k++) {
		seed = seed * 1103515245 + 12345;
		const int64_t base = MS(5000) + (seed >> 8) % PER, last = base + (int64_t)((seed >> 12) % 40) * PER + (int64_t)((seed >> 5) % 200001) - 100000;
		for (int every = 1; every <= 2; every++) {
			const int64_t next = q1_vblank_next(base, PER, last, every);
			CHECK((next - base) % PER == 0 && llabs(next - last - every * PER) <= 100000, "%d: %lld after the last", every, (long long)(next - last));
		}
	}
	CHECK(q1_vblank_every(0) == 1 && q1_vblank_every(Q1_REST_AFTER - 1) == 1 && q1_vblank_every(Q1_REST_AFTER) == 2, "after a second of them");
	printf(failed ? "%d failed\n" : "ok\n", failed);
	return failed != 0;
}
