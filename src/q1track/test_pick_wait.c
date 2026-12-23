/* The sensors HAL's controllers with libq1wmrhal and libq1jedi preloaded as on the headset, over a made-up libsyncboss (this file with
 * -DFAKE_LIB): two controllers of one hand are on, and each press on the one put aside must reach the HAL's wait as a change.
 * 2026-12-23, worn: three of four did not (tests/test_pick_wait.py builds and runs it). */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define INFO 0x148
int syncboss_input_enumerate(void *h, uint8_t *info, int *count, uint32_t *generation);
int syncboss_input_wait_for_device_change_and_enumerate(void *h, uint32_t *generation, uint32_t timeout_ms, uint8_t *info, int *count);
int syncboss_wait_on_stream_data_exclusive(void *h, uint32_t timeout_ms, uint8_t *record);

#ifdef FAKE_LIB

uint32_t fake_gen = 48;
int fake_q2_on = 1, fake_lists, fake_side = 1;
uint64_t fake_id;
int fake_button;

static void entry(uint8_t *e, uint64_t id, uint32_t side, uint32_t type, int on)
{
	memset(e, 0, INFO);
	memcpy(e, &id, 8), memcpy(e + 12, &type, 4), memcpy(e + 16, &side, 4);
	e[8] = (uint8_t)on, e[10] = 1;
}

int syncboss_input_enumerate(void *h, uint8_t *info, int *count, uint32_t *generation)
{
	__atomic_add_fetch(&fake_lists, 1, __ATOMIC_RELAXED);
	entry(info, 0x59, 3 - fake_side, 2, 1), entry(info + INFO, 0xd4, fake_side, 2, 1), entry(info + 2 * INFO, 0xa2, fake_side, 4, fake_q2_on);
	*count = 3;
	if (generation)
		*generation = fake_gen;
	return 0;
}

/* Meta's: 0 when its time is up too, the list made through the exported name */
int syncboss_input_wait_for_device_change_and_enumerate(void *h, uint32_t *generation, uint32_t timeout_ms, uint8_t *info, int *count)
{
	for (uint32_t t = 0; t < timeout_ms && *generation == __atomic_load_n(&fake_gen, __ATOMIC_ACQUIRE); t += 5)
		usleep(5000);
	return syncboss_input_enumerate(h, info, count, generation);
}

int syncboss_wait_on_stream_data_exclusive(void *h, uint32_t timeout_ms, uint8_t *record)
{
	const uint32_t input = 8;
	const float released = 1;
	static int calls;
	if (++calls % 2 == 0)
		return -110;
	memset(record, 0, 256);
	memcpy(record + 8, &input, 4), memcpy(record + 16, &fake_id, 8);
	record[16 + 16] = (uint8_t)fake_button;
	memcpy(record + 16 + 48, &released, 4), memcpy(record + 16 + 52, &released, 4);
	return 0;
}

#else

extern uint32_t fake_gen;
extern int fake_q2_on, fake_button, fake_lists, fake_side;
extern uint64_t fake_id;

/* the libraries' clock, moved on by the test between two presses (1.5 s must pass) */
static int64_t ahead_s;
int clock_gettime(clockid_t c, struct timespec *t)
{
	const int r = (int)syscall(SYS_clock_gettime, c, t);
	t->tv_sec += __atomic_load_n(&ahead_s, __ATOMIC_ACQUIRE);
	return r;
}

static uint64_t left;    /* the HAL's controller of the hand (the left one, or the right one with an argument) */
static int changes, two; /* lists that came as a change; lists with two of that hand, ever */

static void take(const uint8_t *info, int n)
{
	uint64_t l = 0, id;
	uint32_t side;
	for (int i = 0; i < n; i++) {
		memcpy(&id, info + i * INFO, 8), memcpy(&side, info + i * INFO + 16, 4);
		if (side == (uint32_t)fake_side && info[i * INFO + 8])
			two += l != 0, l = id;
	}
	__atomic_store_n(&left, l, __ATOMIC_RELEASE);
}

static void *hal(void *a)
{
	static uint8_t info[6 * INFO];
	uint32_t gen = 0;
	for (;;) {
		int n = 6;
		const uint32_t had = gen;
		const int r = syncboss_input_wait_for_device_change_and_enumerate(0, &gen, 1000, info, &n);
		if (!r && gen != had)
			take(info, n), __atomic_add_fetch(&changes, 1, __ATOMIC_RELEASE);
	}
	return a;
}

static void record(uint64_t id, int button)
{
	uint8_t rec[256];
	fake_id = id, fake_button = button;
	while (!syncboss_wait_on_stream_data_exclusive(0, 10, rec))
		;
}

static int is_left(uint64_t id, int ms)
{
	for (; ms > 0 && __atomic_load_n(&left, __ATOMIC_ACQUIRE) != id; ms -= 5)
		usleep(5000);
	return left == id;
}

int main(int argc, char **argv)
{
	pthread_t t;
	int fails = 0;
	fake_side = argc > 1 ? 2 : 1;
	(void)argv;
	pthread_create(&t, 0, hal, 0);
	if (!is_left(0xd4, 1000))
		fails++, printf("FAILED: the first one on is in use\n");
	for (int i = 0; i < 20; i++) {
		const uint64_t to = i & 1 ? 0xd4 : 0xa2;
		__atomic_add_fetch(&ahead_s, 2, __ATOMIC_ACQ_REL);
		usleep(37000 * (i % 7)); /* anywhere in the wait's slices */
		record(to, 1), record(to, 0);
		if (!is_left(to, 300))
			fails++, printf("FAILED: press %d did not reach the HAL\n", i);
	}
	/* then quiet: no change, and the library is not asked for its list all the time */
	const int c = changes, l = __atomic_load_n(&fake_lists, __ATOMIC_RELAXED);
	usleep(1000000);
	if (changes != c || fake_lists - l > 30)
		fails++, printf("FAILED: %d changes and %d lists in a quiet second\n", changes - c, fake_lists - l);
	/* the one in use (0xd4 after an even number of presses) stays when the other goes away, for real; back, it does not take over */
	fake_q2_on = 0, __atomic_add_fetch(&fake_gen, 1, __ATOMIC_RELEASE), usleep(300000);
	fake_q2_on = 1, __atomic_add_fetch(&fake_gen, 1, __ATOMIC_RELEASE), usleep(300000);
	if (left != 0xd4 || changes != c + 2)
		fails++, printf("FAILED: the other one off and on: %d changes, left %llx\n", changes - c, (unsigned long long)left);
	if (two)
		fails++, printf("FAILED: two controllers of the hand at once\n");
	printf("%s\n", fails ? "FAILED" : "ok");
	fflush(stdout);
	_exit(fails != 0);
}

#endif
