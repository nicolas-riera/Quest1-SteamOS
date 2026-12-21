// test_q1splash_rate.c: the panels' rate for the boot movie (q1splash_rate.h). Exits non-zero on a failure.
#include "q1splash_rate.h"

#include <stdio.h>

static int fails;

static void check(int got, int want, const char *what)
{
	if (got != want) {
		fprintf(stderr, "FAIL %s: %d, expected %d\n", what, got, want);
		fails++;
	}
}

int main(void)
{
	// the Quest 1's own text (2026-12-21), shortened
	const char *quest = "pu_en=0\nxstart=0\ndyn_fps_en=1\nmin_fps=60\nmax_fps=72\npanel_name=Dual Samsung video mode dsi "
	                    "panel\ndfps_porch_mode=1\n";
	struct panel_rates r = panel_rates_parse(quest);
	check(r.dyn, 1, "dyn_fps_en");
	check(r.min, 60, "min_fps");
	check(r.max, 72, "max_fps");
	check(panel_rate_for_movie(r, 60), 60, "a 60 fps movie on the Quest 1");
	check(panel_rate_for_movie(r, 72), 72, "a 72 fps movie");
	check(panel_rate_for_movie(r, 30), 0, "below the panel's range");
	check(panel_rate_for_movie(r, 90), 0, "above the panel's range");

	// a panel without dynamic refresh, or no text at all: the panels are left alone
	check(panel_rate_for_movie(panel_rates_parse("dyn_fps_en=0\nmin_fps=60\nmax_fps=72\n"), 60), 0, "no dynamic refresh");
	check(panel_rate_for_movie(panel_rates_parse(""), 60), 0, "empty text");
	check(panel_rate_for_movie(panel_rates_parse(NULL), 60), 0, "no text");
	// keys that only start like ours, and a last line without its newline
	r = panel_rates_parse("min_fps_x=1\nmax_fps_old=9\ndyn_fps_en=1\nmin_fps=50\nmax_fps=72");
	check(r.min, 50, "min_fps after a longer key");
	check(r.max, 72, "max_fps on the last line");

	if (fails)
		return 1;
	printf("ok\n");
	return 0;
}
