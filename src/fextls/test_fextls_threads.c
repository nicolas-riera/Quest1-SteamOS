/* 100 threads, one after the other and then together, each through the
 * thread record and the side stack. A table of 16 side stacks ended the
 * 17th thread, and an unlocked table of 64 records let two threads share one
 * (2026-12-28 review). Then the records and the memory of ended threads: they
 * are taken back, each by one thread only (2026-12-30).
 */
#define _GNU_SOURCE
#include "quest1_fextls.c"

#include <pthread.h>
#include <stdint.h>
#include <string.h>

#define THREADS 100

struct rec {
	uintptr_t token;
	void *side;
	int fail;
};

static pthread_barrier_t together;

static void *one_thread(void *arg)
{
	struct rec *r = arg;
	void *first, *second;

	r->token = q1_thread_token();
	if (!r->token || q1_thread_token() != r->token)
		r->fail = 1;
	first = q1_side_push();
	second = q1_side_push();
	if (!first || !second || first == second)
		r->fail = 1;
	q1_side_pop();
	q1_side_pop();
	r->side = first;
	return NULL;
}

static void *held_thread(void *arg)
{
	struct rec *r = arg;

	r->token = q1_thread_token();
	r->side = q1_side_push();
	if (!r->token || !r->side)
		r->fail = 1;
	pthread_barrier_wait(&together);
	if (q1_thread_token() != r->token)
		r->fail = 1;
	q1_side_pop();
	return NULL;
}

#define CROWD 4

static int at_the_line, go;

static void *crowd_thread(void *arg)
{
	struct rec *r = arg;

	__atomic_add_fetch(&at_the_line, 1, __ATOMIC_ACQ_REL);
	while (!__atomic_load_n(&go, __ATOMIC_ACQUIRE))
		;
	r->token = q1_thread_token();
	pthread_barrier_wait(&together);
	return NULL;
}

/* Threads that ask for a record in the same instant, with those of the round before to take back. */
static int crowds(void)
{
	pthread_t th[CROWD];
	struct rec rec[CROWD];
	int round, i, j;

	pthread_barrier_init(&together, NULL, CROWD);
	for (round = 0; round < 200; round++) {
		at_the_line = go = 0;
		for (i = 0; i < CROWD; i++)
			if (pthread_create(&th[i], NULL, crowd_thread, &rec[i]) != 0)
				return 0;
		while (__atomic_load_n(&at_the_line, __ATOMIC_ACQUIRE) < CROWD)
			;
		__atomic_store_n(&go, 1, __ATOMIC_RELEASE);
		for (i = 0; i < CROWD; i++)
			pthread_join(th[i], NULL);
		for (i = 0; i < CROWD; i++)
			for (j = 0; j < i; j++)
				if (!rec[i].token || rec[i].token == rec[j].token) {
					fprintf(stderr, "round %d: two threads have one record\n", round);
					return 0;
				}
	}
	pthread_barrier_destroy(&together);
	return 1;
}

static int records(int with_memory)
{
	struct tls_state *st;
	int n = 0;

	for (st = state_list; st; st = st->next)
		n += !with_memory || st->side_base;
	return n;
}

static int distinct(struct rec *rec)
{
	int i, j;

	for (i = 0; i < THREADS; i++) {
		if (rec[i].fail || !rec[i].token || !rec[i].side)
			return 0;
		for (j = 0; j < i; j++)
			if (rec[i].token == rec[j].token)
				return 0;
	}
	return 1;
}

int main(void)
{
	struct rec rec[THREADS];
	pthread_t th[THREADS];
	int i;

	memset(rec, 0, sizeof rec);
	for (i = 0; i < THREADS; i++) {
		if (pthread_create(&th[i], NULL, one_thread, &rec[i]) != 0)
			return 1;
		if (pthread_join(th[i], NULL) != 0)
			return 1;
		if (rec[i].fail || !rec[i].token || !rec[i].side)
			return 1;
	}
	/* a thread that was joined may be there for an instant more */
	if (records(0) > THREADS / 4) {
		fprintf(stderr, "%d records for %d threads, one at a time\n", records(0), THREADS);
		return 1;
	}

	memset(rec, 0, sizeof rec);
	if (pthread_barrier_init(&together, NULL, THREADS) != 0)
		return 1;
	for (i = 0; i < THREADS; i++)
		if (pthread_create(&th[i], NULL, held_thread, &rec[i]) != 0)
			return 1;
	for (i = 0; i < THREADS; i++)
		if (pthread_join(th[i], NULL) != 0)
			return 1;
	pthread_barrier_destroy(&together);
	if (!distinct(rec))
		return 1;

	/* the next thread takes back what all of them held */
	for (i = 0; i < 100; i++) {
		pthread_create(&th[0], NULL, one_thread, &rec[0]);
		pthread_join(th[0], NULL);
		if (records(1) <= 1)
			break;
		usleep(10000);
	}
	if (i == 100) {
		fprintf(stderr, "%d side stacks of ended threads\n", records(1));
		return 1;
	}
	return crowds() ? 0 : 1;
}
