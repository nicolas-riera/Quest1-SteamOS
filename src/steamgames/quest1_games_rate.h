// quest1_games_rate.h: which display rate a game is told.
//
// Games made with Unity's SteamVR plugin run their physics once for every refresh of the display that they are told of. A game that draws
// 10 pictures a second on 72 Hz panels then runs seven physics steps for every picture, which costs it more pictures: Sopwith VR ran at
// 10 a second as it is, 14 to 16 at 36 steps and 16 at 24, its time at the right speed (2026-12-26). So a slow game is told a half or a third
// of the panels' rate, chosen from its own speed.
#ifndef QUEST1_GAMES_RATE_H
#define QUEST1_GAMES_RATE_H

#define RATE_MOST 3        // the lowest is a third (24 Hz here): longer steps let quick things pass through walls
#define RATE_STEPS 1.5     // steps for each picture that are fine: with two, every other picture is late
#define RATE_WINDOW 2.0    // seconds over which the game's speed is taken
#define RATE_PAUSE 0.5     // without a picture for this long it is loading, which says nothing about its speed
#define RATE_HOLD 10.0     // before a higher rate is tried
#define RATE_HOLD_MAX 160.0
#define RATE_MARGIN 1.15   // and by how much the game has to be faster than that needs

struct rate {
	int divisor; //!< what the panels' rate is divided by
	double start, last, changed, hold;
	unsigned frames;
};
#define RATE_INIT {1, -1, -1, -1, RATE_HOLD, 0}

static int rate_wanted(double panel, double fps)
{
	int d = 1;
	while (d < RATE_MOST && panel / d > RATE_STEPS * fps)
		d++;
	return d;
}

//! A picture was finished at `now` (seconds). Returns the divisor from here on.
static int rate_frame(struct rate *r, double now, double panel)
{
	if (r->start < 0 || now - r->last > RATE_PAUSE) {
		r->start = r->last = now;
		r->frames = 0;
		return r->divisor;
	}
	r->last = now;
	r->frames++;
	if (now - r->start < RATE_WINDOW)
		return r->divisor;
	double fps = r->frames / (now - r->start);
	r->start = now;
	r->frames = 0;
	if (rate_wanted(panel, fps) > r->divisor) {
		// back so soon after a higher rate was tried: the next try waits longer
		if (r->changed >= 0 && now - r->changed < RATE_HOLD)
			r->hold = r->hold * 2 < RATE_HOLD_MAX ? r->hold * 2 : RATE_HOLD_MAX;
		r->divisor = rate_wanted(panel, fps);
		r->changed = now;
	} else if (r->divisor > 1 && now - r->changed >= r->hold && rate_wanted(panel, fps / RATE_MARGIN) < r->divisor) {
		r->divisor--;
		r->changed = now;
	}
	return r->divisor;
}
#endif
