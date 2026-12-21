// q1splash_rate.h: the panels' refresh rate while the boot movie plays (q1splash.c).
//
// The movie is 60 frames a second and the panels run at 72 Hz, so every fifth frame stayed on them for two refreshes
// (13.9 ms, then 27.8 ms): the movie judders though q1splash commits every frame on time (2026-12-21: 298 frames in
// 4.98 s, 1 late, and the user still saw it lag). Converting the movie to 72 frames a second was tried with ffmpeg's
// minterpolate: motion interpolation broke the cube's thin lines and the square leaving the ball, blending doubled
// them. The panels do 60 Hz themselves: MDSS's dynamic refresh (msm_fb_panel_info: dyn_fps_en=1, min_fps=60,
// max_fps=72, porch mode), 16.709 ms between vsyncs at 60 and 13.923 ms back at 72, measured on fb0's vsync_event.
// So the movie plays at 60 Hz and the panels go back to their rate before Monado may commit (the hold lock).
//
// No I/O in here: test_q1splash_rate.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdlib.h>
#include <string.h>

struct panel_rates
{
	int dyn;      //!< dyn_fps_en: the panel's rate can change
	int min, max; //!< min_fps, max_fps
};

//! The rates in msm_fb_panel_info's text ("key=value" lines); zeros for what is missing.
static inline struct panel_rates
panel_rates_parse(const char *info)
{
	struct panel_rates r = {0, 0, 0};
	for (const char *l = info; l && *l;) {
		const char *eq = strchr(l, '=');
		const char *nl = strchr(l, '\n');
		if (eq && (!nl || eq < nl)) {
			size_t k = (size_t)(eq - l);
			int v = atoi(eq + 1);
			if (k == 10 && strncmp(l, "dyn_fps_en", k) == 0)
				r.dyn = v;
			else if (k == 7 && strncmp(l, "min_fps", k) == 0)
				r.min = v;
			else if (k == 7 && strncmp(l, "max_fps", k) == 0)
				r.max = v;
		}
		l = nl ? nl + 1 : NULL;
	}
	return r;
}

//! The rate to run the panels at for a movie of @p movie_hz frames a second: the movie's own when the panel can do it,
//! else 0 (leave the panels as they are).
static inline int
panel_rate_for_movie(struct panel_rates r, int movie_hz)
{
	if (!r.dyn || movie_hz <= 0 || r.min <= 0 || r.max <= 0)
		return 0;
	return movie_hz >= r.min && movie_hz <= r.max ? movie_hz : 0;
}
