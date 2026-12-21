// q1_stick.h: two controllers never share a place, also after one was paired again.
#include "q1_stick.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		int ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

int main(void)
{
	struct q1_stick s[2] = {{0}};
	struct q1_stick *a = q1_stick_of(s, 11), *b = q1_stick_of(s, 22);
	CHECK("two controllers, two places", a != b && a->id == 11 && b->id == 22);
	a->x = 1.0f, a->t = 1000;
	b->x = -1.0f, b->t = 5000;
	CHECK("each keeps its own", q1_stick_of(s, 11) == a && a->x == 1.0f && q1_stick_of(s, 22) == b && b->x == -1.0f);
	// 11 is gone, 33 is paired in its stead: it takes the place left, not the one in use
	struct q1_stick *c = q1_stick_of(s, 33);
	CHECK("a new controller takes the place of the one gone", c == a && c->id == 33);
	CHECK("... without its last position", c->x == 0.0f && c->t == 0);
	CHECK("... and the other's stays", q1_stick_of(s, 22) == b && b->x == -1.0f && b->t == 5000);
	return failed != 0;
}
