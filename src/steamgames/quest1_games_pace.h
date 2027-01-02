// quest1_games_pace.h: a VR game that is too slow for each refresh of the panels shows its pictures for 1, 2 or 3 of them, as it comes. With
// QUEST1_VR_PACE=2 each picture is begun in the next pair of refreshes instead (3: in the next three, ...), so that all of them stay equally
// long. When in them is best depends on the game and on the panels: it is tried out, by how long SteamVR says that the last pictures stayed
// (QUEST1_VR_PACE=2:80 sets it: 8.0 ms). Works for any engine: a VR game asks WaitGetPoses for the head's place once a
// picture. The time comes from SteamVR's count of refreshes: a clock of our own drifts against the panels.
#ifndef QUEST1_GAMES_PACE_H
#define QUEST1_GAMES_PACE_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum { PACE_STEPS = 8, PACE_PICTURES = 30 };
struct pace {
	int every;       //!< refreshes a picture; 0: off
	double phase;    //!< seconds into them
	double at0, period; //!< a refresh's time and number, to measure how long one takes; period 0: not known yet
	uint64_t count0, last;
	bool begun;
	// the search for the best moment
	bool search, good; //!< good: the count before was fine, so that one turn of the head is no reason to leave it
	unsigned at, seen, odd, tries, rest, settled, bad[PACE_STEPS];
};

//! "2", "3:80". Anything else: off
static struct pace pace_of(const char *text)
{
	unsigned every = 0, tenths = 0;
	char rest;
	const int n = text ? sscanf(text, "%1u:%3u%c", &every, &tenths, &rest) : 0;
	char again;
	const bool one = text && sscanf(text, "%1u%c", &every, &again) == 1;
	if (!(one || n == 2) || every < 1 || every > 4)
		return (struct pace){0};
	return (struct pace){.every = (int)every, .phase = one ? 0 : tenths / 1e4, .search = one};
}

//! A picture of a moment ago stayed for so many refreshes (0: not known). True: from now on they begin at another moment
static bool pace_learn(struct pace *p, unsigned stayed)
{
	if (!p->search || !stayed || !(p->period > 0))
		return false;
	if (p->settled < 8) { // those begun before the last change
		p->settled++;
		return false;
	}
	p->odd += stayed != (unsigned)p->every;
	if (++p->seen < PACE_PICTURES)
		return false;
	const bool fine = p->odd * 10 <= p->seen, was = p->good;
	const unsigned at = p->at;
	p->bad[at] = p->odd;
	p->seen = p->odd = 0;
	if (p->rest) { // every moment was bad: some time with the best of them
		p->rest--;
		return false;
	}
	p->good = fine;
	if (fine)
		p->tries = 0;
	if (fine || was)
		return false;
	if (++p->tries >= PACE_STEPS) {
		for (unsigned i = 0; i < PACE_STEPS; i++)
			p->at = p->bad[i] < p->bad[p->at] ? i : p->at;
		p->tries = 0, p->rest = 20;
	} else {
		p->at = (p->at + 3) % PACE_STEPS;
	}
	p->phase = p->at * p->period / PACE_STEPS;
	p->settled = 0;
	return p->at != at;
}

//! How long to wait before the next picture is begun. now: seconds; count: the panels' last refresh; since: seconds since then
static double pace_wait(struct pace *p, double now, uint64_t count, double since)
{
	if (!p->every || !(since >= 0 && since < .1))
		return 0;
	const double refresh = now - since;
	const uint64_t passed = count - p->count0;
	if (!p->begun || count < p->count0 || passed > 600) { // the length of a refresh, over some seconds
		if (p->begun && count > p->count0 && passed < 100000)
			p->period = (refresh - p->at0) / (double)passed;
		p->count0 = count, p->at0 = refresh, p->begun = true;
	} else if (passed >= 60) {
		p->period = (refresh - p->at0) / (double)passed;
	}
	if (!(p->period > 1 / 130. && p->period < 1 / 50.))
		return 0;
	// the turns of `every` refreshes: the one after the last picture's, or the one that has begun if that is over
	const double length = p->period * p->every, into = (double)(count % (uint64_t)p->every) * p->period + since - p->phase;
	const uint64_t whole = count / (uint64_t)p->every;
	const uint64_t turn = into < 0 && whole ? whole - 1 : whole + (uint64_t)((into > 0 ? into : 0) / length);
	const uint64_t mine = turn > p->last || p->last > turn + 2 ? turn : p->last + 1;
	const double due = ((double)mine - (double)whole) * length - into;
	p->last = mine;
	return due > 0 && due < .1 ? due : 0;
}
#endif
