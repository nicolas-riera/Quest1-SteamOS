/* 100 threads, one after the other and then together, each through the
 * thread record and the side stack. A table of 16 side stacks ended the
 * 17th thread, and an unlocked table of 64 records let two threads share one
 * (2026-12-28 review).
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
	return distinct(rec) ? 0 : 1;
}
