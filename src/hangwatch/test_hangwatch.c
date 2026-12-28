// Unit test of q1_hangwatch.h (tests/test_native.py): which threads are looked at, when they are reported, and which disks count.
// When a dead storage restarts the headset: tests/test_hangwatch.py.
#include <assert.h>

#include "q1_hangwatch.h"

//! A stat line: name, state, flags, user and system ticks, CPU, real-time priority, policy.
static const char *stat_line(const char *name, char state, unsigned long flags, int user, int sys, int cpu, int prio, int policy)
{
	static char line[512];
	snprintf(line, sizeof(line), "77 (%s) %c 1 1 1 0 -1 %lu 1 2 3 4 %d %d 0 0 20 0 1 0 5 6 7 18446744073709551615 1 1 0 0 0 0 0 0 0 0 0 0 17 %d %d %d 0 0 0\n",
		 name, state, flags, user, sys, cpu, prio, policy);
	return line;
}

int main(void)
{
	struct hang_thread a, b;
	assert(!hang_parse("", &a) && !hang_parse("77 (x", &a) && !hang_parse("77 (x) S 1 2", &a));
	assert(!hang_parse(stat_line("steam", 'S', 0, 5, 6, 3, 0, 0), &a)); // sleeps, not real time
	assert(!hang_parse(stat_line("kworker/1:0", 'S', 0x00200000, 5, 6, 3, 0, 0), &a));
	assert(hang_parse(stat_line("kworker/1:0", 'D', 0x00200000, 5, 6, 3, 0, 0), &a) && a.state == 'K'); // some idle in D: told apart
	assert(hang_parse(stat_line("a (b) c", 'D', 0x400000, 5, 6, 3, 0, 0), &a) && a.state == 'D' && !strcmp(a.comm, "a (b) c") && a.ticks == 11);
	assert(hang_parse(stat_line("irq/1-kgsl", 'D', 0x00200000, 5, 6, 4, 49, 1), &b) && b.state == 'K' && b.policy == 1 && b.cpu == 4 && b.rt_priority == 49);
	assert(hang_parse(stat_line("a name that is much longer than a name can be", 'D', 0, 1, 1, 0, 0, 0), &b) && strlen(b.comm) == sizeof(b.comm) - 1);

	// kernel threads that are not real time are left out for a minute; a program's never
	assert(hang_is_quiet(stat_line("kworker/1:0", 'D', 0x00200000, 5, 6, 3, 0, 0)) && !hang_is_quiet(stat_line("irq/1-kgsl", 'S', 0x00200000, 5, 6, 4, 49, 1)));
	assert(!hang_is_quiet(stat_line("steam", 'S', 0x400000, 5, 6, 3, 0, 0)) && !hang_is_quiet("77 (x) S 1 2") && !hang_is_quiet(""));

	// in D twice in a row: at once, then once a minute
	const struct hang_thread *one[1] = {&b};
	int out[8];
	b = a;
	assert(a.state == 'D' && hang_choose(&a, one, 1, 100, out) == 1 && out[0] == 0);
	b.reported = 100;
	assert(!hang_choose(&a, one, 1, 105, out) && !hang_choose(&a, one, 1, 160, out) && hang_choose(&a, one, 1, 161, out) == 1);
	b.state = 'S';
	b.reported = 0;
	assert(!hang_choose(&a, one, 1, 100, out));
	one[0] = NULL; // new
	assert(!hang_choose(&a, one, 1, 100, out));

	// the kernel's own threads: first, and only when three user threads stand still, also ones that were reported just now
	struct hang_thread now[5] = {{.state = 'D'}, {.state = 'K'}, {.state = 'D'}, {.state = 'S'}, {.state = 'D'}}, was[5];
	const struct hang_thread *before[5];
	for (int i = 0; i < 5; i++) {
		was[i] = now[i];
		before[i] = &was[i];
	}
	assert(hang_choose(now, before, 5, 100, out) == 4 && out[0] == 1 && out[1] == 0 && out[2] == 2 && out[3] == 4);
	assert(hang_wants_kernel(now, 5) && !hang_wants_kernel(now, 4));
	was[0].reported = was[2].reported = was[4].reported = 90;
	assert(hang_choose(now, before, 5, 100, out) == 1 && out[0] == 1);
	assert(HANG_STACKS == 24); // the start of a hang stays in what survives a restart
	was[4].state = 'S'; // two only
	assert(hang_choose(now, before, 5, 100, out) == 0);

	// a real-time thread that takes a CPU for itself
	assert(hang_parse(stat_line("rt", 'R', 0, 1000, 0, 5, 10, 2), &a) && hang_parse(stat_line("rt", 'R', 0, 590, 0, 5, 10, 2), &b));
	assert(hang_spins(&a, &b, 5, 100) > 0.81 && hang_spins(&a, &b, 5.2, 100) == 0);
	assert(hang_spins(&b, &a, 5, 100) == 0 && hang_spins(&a, &b, 0, 100) == 0);
	a.policy = 0;
	assert(hang_spins(&a, &b, 1, 100) == 0);

	// the storage's disks, and what their stat files say
	assert(hang_is_disk("sda") && hang_is_disk("sdab") && !hang_is_disk("sd") && !hang_is_disk("sda1") && !hang_is_disk("zram0") && !hang_is_disk("loop0"));
	long long done = 0, waiting = 0;
	hang_disk("   10  1 2 3   20 4 5 6   7 8 9\n", &done, &waiting);
	hang_disk("1 0 0 0 1 0 0 0 1 0 0\n", &done, &waiting);
	hang_disk("1 2 3", &done, &waiting);
	hang_disk("", &done, &waiting);
	assert(done == 32 && waiting == 8);
	puts("ok");
	return 0;
}
