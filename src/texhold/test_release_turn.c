/* release_turn.h: a renderer whose release takes no lock, clients that give their textures back while it works. */
#include "release_turn.h"

#include <sched.h>
#include <stdio.h>
#include <stdlib.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		int ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

struct renderer {
	uintptr_t *vtable;
	int inside, together, released, gone;
	void *last;
};
struct texture {
	char rest[TEXTURE_REFS];
	int32_t refs, kept;
	char end[TEXTURE_SIZE - TEXTURE_REFS - 8];
};
_Static_assert(sizeof(struct texture) == TEXTURE_SIZE, "a texture");

static void own(void *renderer, void **texture) // as the renderer's: counts, clears the caller's pointer with the last reference
{
	struct renderer *r = renderer;
	struct texture *t = *texture;
	r->together += __atomic_fetch_add(&r->inside, 1, __ATOMIC_SEQ_CST) != 0;
	if (t && t->kept != 1) {
		r->released++;
		r->last = t;
		if (--t->refs == 0) {
			r->gone++;
			free(t);
			*texture = NULL;
		}
	}
	__atomic_fetch_sub(&r->inside, 1, __ATOMIC_SEQ_CST);
}

static struct release_turn turn = {.lock = PTHREAD_MUTEX_INITIALIZER};
static pthread_t render;
static void ours(void *renderer, void **texture)
{
	if (!pthread_equal(pthread_self(), render) && turn_wait(&turn, texture))
		return;
	turn_come(&turn);
	turn.release(renderer, texture);
}

static struct texture *made(int refs)
{
	struct texture *t = calloc(1, sizeof(*t));
	t->refs = refs;
	return t;
}
static void release(struct renderer *r, void **texture)
{
	((release_fn)__atomic_load_n(&r->vtable, __ATOMIC_ACQUIRE)[RELEASE_SLOT])(r, texture);
}
static int ended;
static void *client(void *arg)
{
	for (int i = 0; i < 20000; i++) {
		void *t = made(1);
		while (__atomic_load_n(&turn.n, __ATOMIC_RELAXED) > TURN_WAITING / 2) // (full, each does its own: not what is looked at here)
			sched_yield();
		release(arg, &t);
		if (t)
			__atomic_fetch_add(&failed, 1, __ATOMIC_RELAXED);
	}
	__atomic_fetch_add(&ended, 1, __ATOMIC_RELEASE);
	return NULL;
}

int main(void)
{
	static uintptr_t data[VTABLE_BEFORE + VTABLE_SLOTS + 40];
	const uintptr_t lo = (uintptr_t)data, hi = (uintptr_t)(data + sizeof(data) / sizeof(*data));
	for (unsigned i = 0; i < sizeof(data) / sizeof(*data); i++)
		data[i] = i * 8 + 1;
	struct renderer r = {.vtable = data + 40};
	uint32_t code[(RELEASE_AT / 4) + 8] = {0};
	const uint32_t *ra = code + RELEASE_AT / 4;
	code[RELEASE_AT / 4 + 4] = INSN_LDR_X6_LIST;
	data[40 + RELEASE_SLOT] = (uintptr_t)code;
	CHECK("the release that was read", release_start(ra, &r, lo, hi) == (const char *)code);
	CHECK("no renderer", !release_start(ra, NULL, lo, hi));
	CHECK("a table that is not the program's", !release_start(ra, &r, hi, hi + 4096));
	data[40 + RELEASE_SLOT] += 4;
	CHECK("another function in that slot", !release_start(ra, &r, lo, hi));
	code[RELEASE_AT / 4 + 4] = 0;
	data[40 + RELEASE_SLOT] = (uintptr_t)code;
	CHECK("another code after it", !release_start(ra, &r, lo, hi));

	data[40 + RELEASE_SLOT] = (uintptr_t)own;
	render = pthread_self();
	turn_take(&turn, &r, own, ours, lo, hi);
	CHECK("the program's table is as it was", data[40 + RELEASE_SLOT] == (uintptr_t)own);
	CHECK("the copy's others are the same", r.vtable != data + 40 && r.vtable[0] == data[40] && r.vtable[-2] == data[38] && r.vtable[-20] == data[20] &&
	                                            r.vtable[RELEASE_SLOT + 1] == data[41 + RELEASE_SLOT]);
	CHECK("nothing past the program's data", r.vtable[VTABLE_SLOTS - 1] == 0 || lo + (40 + VTABLE_SLOTS) * 8 <= hi);

	/* what a caller sees: its pointer cleared with the last reference alone */
	struct texture *two = made(2), *kept = made(1);
	void *a = two, *b = two, *c = kept, *none = NULL;
	kept->kept = 1;
	CHECK("waits", turn_wait(&turn, &a) && a == two && r.released == 0);
	CHECK("the last one's pointer", turn_wait(&turn, &b) && !b);
	CHECK("one that is kept", turn_wait(&turn, &c) && c == kept);
	CHECK("none", turn_wait(&turn, &none) && turn.n == 3);
	CHECK("their turn", turn_come(&turn) == 3 && r.released == 2 && r.gone == 1 && turn_come(&turn) == 0);
	free(kept);

	/* full: the caller does it itself, as before */
	struct texture *many = made(TURN_WAITING + 1);
	for (int i = 0; i < TURN_WAITING; i++) {
		void *p = many;
		turn_wait(&turn, &p);
	}
	void *p = many;
	CHECK("no room", !turn_wait(&turn, &p) && p == many);
	turn_come(&turn);
	free(many);

	/* four clients at once, and the render thread with its own */
	r.released = r.gone = r.together = 0;
	pthread_t clients[4];
	for (int i = 0; i < 4; i++)
		pthread_create(&clients[i], NULL, client, &r);
	for (int i = 0; i < 20000; i++) {
		void *t = made(1);
		release(&r, &t);
	}
	while (__atomic_load_n(&ended, __ATOMIC_ACQUIRE) < 4)
		turn_come(&turn);
	for (int i = 0; i < 4; i++)
		pthread_join(clients[i], NULL);
	turn_come(&turn);
	CHECK("never two at once", r.together == 0);
	CHECK("every texture given back once", r.released == 100000 && r.gone == 100000);
	return failed != 0;
}
