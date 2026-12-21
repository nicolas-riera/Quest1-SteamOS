// Unit test of quest1_sameupdate.h: an update is only skipped when the buffer is sure to hold its bytes.
// Build: gcc -std=gnu11 -O2 test_sameupdate.c -o test_sameupdate
#include "quest1_sameupdate.h"

#include <stdio.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			fails++; \
		} \
	} while (0)

enum { CB1 = 0x1000, CB2 = 0x2000, CB3 = 0x3000, B = 0x40, C = 0x80 };

int main(void)
{
	static struct su s;
	const char x[8] = "vertexA", y[8] = "vertexB";

	CHECK(!su_update(&s, CB1, B, 0, 8, x)); // a buffer never seen made
	CHECK(!su_update(&s, CB1, B, 0, 8, x));
	su_track(&s, B);
	su_track(&s, C);

	// vrcompositor's frames: two command buffers in turn, the same geometry every time
	su_begun(&s, CB1);
	CHECK(!su_update(&s, CB1, B, 0, 8, x));
	CHECK(su_update(&s, CB1, B, 0, 8, x)); // later in the same recording
	su_submitted(&s, CB1);
	su_begun(&s, CB2);
	CHECK(su_update(&s, CB2, B, 0, 8, x));
	su_submitted(&s, CB2);
	su_begun(&s, CB1);
	CHECK(su_update(&s, CB1, B, 0, 8, x));
	// it changes, and changes back
	CHECK(!su_update(&s, CB1, B, 0, 8, y));
	CHECK(!su_update(&s, CB1, B, 0, 8, x));
	su_submitted(&s, CB1);
	CHECK(su_update(&s, CB2, B, 0, 8, x));
	// the same bytes elsewhere in the buffer, or fewer of them, are not there
	CHECK(!su_update(&s, CB2, B, 8, 8, x));
	CHECK(!su_update(&s, CB2, B, 0, 4, x));
	su_submitted(&s, CB2);

	// recorded, never submitted, begun again: the buffer still holds something else
	su_begun(&s, CB1);
	CHECK(!su_update(&s, CB1, B, 0, 8, y));
	su_begun(&s, CB1);
	CHECK(!su_update(&s, CB1, B, 0, 8, y));
	su_submitted(&s, CB1);
	su_begun(&s, CB2);
	CHECK(su_update(&s, CB2, B, 0, 8, y));

	// a copy into it: unknown until the next update
	su_unknown(&s, CB2, B);
	CHECK(!su_update(&s, CB2, B, 0, 8, y));
	su_submitted(&s, CB2);
	su_begun(&s, CB1);
	CHECK(su_update(&s, CB1, B, 0, 8, y));

	// two recordings in flight write it: whichever is submitted last wins, never skipped again
	su_begun(&s, CB3);
	CHECK(!su_update(&s, CB3, C, 0, 8, x));
	su_begun(&s, CB2);
	CHECK(!su_update(&s, CB2, C, 0, 8, x));
	su_submitted(&s, CB2);
	su_submitted(&s, CB3);
	su_begun(&s, CB1);
	CHECK(!su_update(&s, CB1, C, 0, 8, x));
	su_submitted(&s, CB1);
	CHECK(!su_update(&s, CB2, C, 0, 8, x));
	// and a copy recorded over an update not submitted yet
	su_track(&s, C);
	CHECK(!su_update(&s, CB3, C, 0, 8, x));
	su_unknown(&s, CB2, C);
	su_submitted(&s, CB3);
	CHECK(!su_update(&s, CB3, C, 0, 8, x));
	su_submitted(&s, CB3);
	CHECK(!su_update(&s, CB3, C, 0, 8, x));
	// a copy not submitted yet, an update submitted before it
	su_track(&s, C);
	su_unknown(&s, CB3, C);
	CHECK(!su_update(&s, CB2, C, 0, 8, x));
	su_submitted(&s, CB2);
	su_submitted(&s, CB3);
	CHECK(!su_update(&s, CB2, C, 0, 8, x));

	// destroyed, the handle used again for another buffer
	su_track(&s, B);
	CHECK(!su_update(&s, CB1, B, 0, 8, y));
	su_submitted(&s, CB1);
	CHECK(su_update(&s, CB1, B, 0, 8, y));
	su_forget(&s, B);
	CHECK(!su_update(&s, CB1, B, 0, 8, y));
	su_forget(&s, C);
	CHECK(s.total == 0);

	if (!fails)
		printf("ok\n");
	return fails != 0;
}
