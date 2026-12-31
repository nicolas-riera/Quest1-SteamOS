// test_games_focus.c: "captured" and "released" stay in order for a game (quest1_games_focus.h)
#undef NDEBUG
#include "quest1_games_focus.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
	struct focus f = {0};
	// as it should be: everything goes through and nothing is made up
	assert(focus_event(&f, FOCUS_CAPTURED, 7, 0) && !focus_missed(&f, false, 1) && focus_event(&f, FOCUS_RELEASED, 0, 7));
	assert(!focus_missed(&f, true, 2) && !focus_missed(&f, true, 9));
	// two in a row: the second is left out, other events are not
	assert(focus_event(&f, FOCUS_CAPTURED, 7, 0) && !focus_event(&f, FOCUS_CAPTURED, 7, 0) && focus_event(&f, 100, 0, 0));
	// "released" never came: made up once, and only after the controllers were the game's for a second without a break
	assert(!focus_missed(&f, true, 10) && !focus_missed(&f, true, 10.9) && !focus_missed(&f, false, 10.95));
	assert(!focus_missed(&f, true, 11) && !focus_missed(&f, true, 11.9) && focus_missed(&f, true, 12.1) && !focus_missed(&f, true, 20));
	// one that comes late does no harm, and the next time works as the first
	assert(focus_event(&f, FOCUS_RELEASED, 0, 7) && focus_event(&f, FOCUS_CAPTURED, 7, 0) && f.away);
	// from one program to another: not about this one alone, handed over as it is
	assert(focus_event(&f, FOCUS_CAPTURED, 7, 8) && f.away);
	puts("focus: fine");
	return 0;
}
