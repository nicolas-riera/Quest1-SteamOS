// test_single: what the layer makes of a clear without a value and of a resolve of 1 sample (quest1_single.h).
#include <stdio.h>

#include "quest1_single.h"

static int fails;
static void expect(const char *what, int got, int want)
{
	printf("%s %s: %d (want %d)\n", got == want ? "ok  " : "FAIL", what, got, want);
	fails += got != want;
}

int main(void)
{
	const bool none[] = {false, false}, both[] = {true, true}, depth[] = {false, true}, color[] = {true, false};
	expect("the eye's first pass, both values given", qs_clear_without_value(both, 2, 2), false);
	expect("the passes after it, nothing cleared", qs_clear_without_value(none, 2, 0), false);
	expect("the depth cleared, no value: loaded", qs_clear_without_value(depth, 2, 0), true);
	expect("nor with a value for the colour only", qs_clear_without_value(depth, 2, 1), true);
	expect("the depth cleared to a value: as asked", qs_clear_without_value(depth, 2, 2), false);
	expect("a colour cleared to its value: as asked", qs_clear_without_value(color, 2, 1), false);

	expect("an image of several samples is resolved", qs_single_resolve(false, false), QS_RESOLVE);
	expect("an eye in Monado's buffer: nothing to resolve", qs_single_resolve(true, true), QS_RESOLVE_DROP);
	expect("an eye in SteamVR's own image: copied", qs_single_resolve(true, false), QS_RESOLVE_COPY);
	return fails ? 1 : 0;
}
