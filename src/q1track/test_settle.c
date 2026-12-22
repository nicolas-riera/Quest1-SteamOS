/* q1settle.h: the head's first poses wait for the room, but not for ever. */
#include "q1settle.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
	const int64_t s = 1000000000LL;
	struct settle a = {0};
	assert(!settle_ready(&a, 0, 0, 1, 1 * s));      /* no pose yet: the wait has not begun */
	assert(!settle_ready(&a, 1, 0, 1, 10 * s));     /* a pose in a frame of its own */
	assert(!settle_ready(&a, 1, 0, 1, 12 * s));
	assert(settle_ready(&a, 1, 1, 1, 12 * s + 1));  /* the room found */
	assert(settle_ready(&a, 1, 0, 1, 13 * s));      /* lost again later: that is no start, the view stays */
	assert(settle_ready(&a, 0, 0, 1, 14 * s));

	struct settle b = {0}; /* a room that is not recognised */
	assert(!settle_ready(&b, 1, 0, 1, 5 * s));
	assert(!settle_ready(&b, 1, 0, 1, 5 * s + SETTLE_MAX_NS - 1));
	assert(settle_ready(&b, 1, 0, 1, 5 * s + SETTLE_MAX_NS));

	struct settle c = {0}; /* no saved room (first use): nothing to wait for */
	assert(settle_ready(&c, 1, 0, 0, 5 * s));
	puts("ok");
	return 0;
}
