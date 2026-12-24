// test_page_hud.c: quest1_page_hud.h. Exits 0 when every check passes. Built and run by tests/test_native.py.
#include <stdio.h>

#include "quest1_page_hud.h"

int main(void)
{
	const float page[4] = {0.30f, 0.25f, 0.70f, 0.60f}, none[4] = {0, 0, 0, 0};
	const struct {
		const char *what;
		float hud[4];
		bool over;
	} c[] = {
	    {"none", {0, 0, 0, 0}, false},
	    {"an icon under it, as Remote Play's", {0.45f, 0.80f, 0.55f, 0.88f}, false},
	    {"an icon in a corner", {0.05f, 0.05f, 0.12f, 0.12f}, false},
	    {"the volume over it", {0.40f, 0.40f, 0.60f, 0.50f}, true},
	    {"over its edge", {0.65f, 0.30f, 0.80f, 0.40f}, true},
	    {"around it", {0.0f, 0.0f, 1.0f, 1.0f}, true},
	    {"beside it, nearer than a head's turn", {0.72f, 0.30f, 0.80f, 0.40f}, true},
	};
	int fails = 0;
	for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
		if (q1_hud_over_page(c[i].hud, page) != c[i].over) {
			fprintf(stderr, "%s: %d\n", c[i].what, !c[i].over);
			fails++;
		}
		fails += q1_hud_over_page(c[i].hud, none);
	}
	printf("page and head-locked overlays: %s\n", fails ? "FAILED" : "ok");
	return fails != 0;
}
