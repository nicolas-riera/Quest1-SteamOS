// quest1_app_order.h: which of a game's three pictures the GPU is done with, from the order in which the game writes its three textures (issue #224).
//
// vrcompositor knows a picture by its number, the game by the count of its submission, and nothing says which number is which count. quest1_app_done.h
// counts both and takes what most frames say for the distance. That was wrong by one in a slow game, whose pictures were then shown half drawn.
//
// Here nothing is counted. The game's layer keeps, for each texture, the count of the submission that wrote it last; vrcompositor's knows which texture is
// at which place. A new number at a place is the picture that its texture was given last. That pair, number and count, is remembered: once the count alone
// changes, the game has written over the picture.
//
// On the headset (Phantom: Covert Ops, 2026-12-26 and 27) the numbers come one or two frames after the submission, never before it, so up to two of the
// three textures hold a picture already whose number is not known. A number that comes when its texture has been written over already looks like the
// picture of three later. But a number less its count never goes down, as a frame that the game missed uses up a number and no count: there it would.
// And of two that contradict each other the later number is right.
//
// Until 2026-12-27 a number that did not fit was looked at again at the next frame, as one whose picture was not submitted yet. By then its texture had the
// picture of three later, which made the next number the one that did not fit: Phantom showed 2.5 of its 71 pictures a second for good, in most of its starts.
#ifndef QUEST1_APP_ORDER_H
#define QUEST1_APP_ORDER_H

#include "quest1_app_done.h"

#define Q1_ORDER_LOST 18 // looks in a row with nothing finished: what is remembered is wrong
// Such as for a game that is three pictures ahead of its numbers: each would pass for the picture of three later. (Not seen yet.) The count of the
// submissions decides for a while then, longer each time.
#define Q1_ORDER_REST 900 // looks, 10 s; twice as many after each time
#define Q1_ORDER_RESTS 6

//! What is known of the pictures at the three places
struct q1_order
{
	uint32_t number[3];
	uint64_t wrote[3]; //!< the count of the picture of that number
	bool there[3];     //!< that is known
	unsigned lost;
	unsigned rest, rests; //!< looks left to the count; how often that was needed
};

//! number: SteamVR's of the pictures at the three places; wrote: the count of the submission that last wrote each place's texture, 0: not known;
//! done: the count of the last one finished. False, and nothing said, when the textures do not tell.
static inline bool q1_order_look(struct q1_order *r, const uint32_t number[3], const uint64_t wrote[3], uint64_t done, enum q1_done out[3])
{
	if (!wrote[0] || !wrote[1] || !wrote[2] || wrote[0] == wrote[1] || wrote[1] == wrote[2] || wrote[0] == wrote[2]) {
		*r = (struct q1_order){.rest = r->rest, .rests = r->rests};
		return false;
	}
	if (r->rest) {
		r->rest--;
		return false;
	}
	int o[3] = {0, 1, 2}; // v-2, v-1, v
	for (int i = 0; i < 2; i++)
		for (int k = 0; k < 2 - i; k++)
			if ((int32_t)(number[o[k + 1]] - number[o[k]]) < 0) {
				const int t = o[k];
				o[k] = o[k + 1];
				o[k + 1] = t;
			}
	uint64_t last = 0; // the count of the number before, 0: not known
	uint32_t last_number = 0;
	bool any = false;
	for (int i = 0; i < 3; i++) {
		const int p = o[i];
		if (r->number[p] != number[p]) { // looked at once, as the number comes: later the texture has the picture of three later
			r->number[p] = number[p];
			r->wrote[p] = wrote[p];
			r->there[p] = true;
			if (last && wrote[p] <= last) // those before it had been written over as they came: this one has not
				for (int k = 0; k < i; k++)
					r->there[o[k]] = false;
			else if (last && (int32_t)((number[p] - (uint32_t)wrote[p]) - (last_number - (uint32_t)last)) < 0) // (as numbers go round, so does the difference)
				r->there[p] = false;
		}
		if (r->there[p])
			last = r->wrote[p], last_number = number[p];
	}
	for (int p = 0; p < 3; p++) {
		out[p] = r->there[p] && r->wrote[p] == wrote[p] && wrote[p] <= done ? Q1_DONE_YES : Q1_DONE_NOT;
		any |= out[p] == Q1_DONE_YES;
	}
	r->lost = any ? 0 : r->lost + 1;
	if (r->lost >= Q1_ORDER_LOST) {
		const unsigned n = r->rests < Q1_ORDER_RESTS ? r->rests + 1 : Q1_ORDER_RESTS;
		*r = (struct q1_order){.rest = Q1_ORDER_REST << (n - 1), .rests = n};
		return false;
	}
	return true;
}

// All of this is about one ring: three textures, one at each place for good. A game may have several, taken in turn: Synth Riders has nine textures, three
// at each place, and each frame looks at three others of them (recorded on the headset, 2026-12-27). A place's number is then the one of a picture in
// another ring than the texture that the frame has there, nothing fits, and 16 to 24 pictures of the 72 it makes were shown. Such a game goes by the
// count (quest1_app_done.h), as all did before.
#define Q1_RINGS_MOVES 3   // a place whose texture changed so often ...
#define Q1_RINGS_STILL 300 // ... without so many looks in a row in which none did: not one ring. (One change alone: another scene's ring)

struct q1_rings
{
	int at[3]; //!< the texture at each place, at the last look
	unsigned moves, still;
};

//! Whether the game has one ring, as far as is known. at: the texture at each place, in the game's page
static inline bool q1_rings_one(struct q1_rings *r, const int at[3])
{
	const bool moved = r->at[0] != at[0] || r->at[1] != at[1] || r->at[2] != at[2];
	for (int i = 0; i < 3; i++)
		r->at[i] = at[i];
	if (moved) {
		r->moves += r->moves < Q1_RINGS_MOVES;
		r->still = 0;
	} else if (++r->still >= Q1_RINGS_STILL) {
		r->moves = 0;
	}
	return r->moves < Q1_RINGS_MOVES;
}

//! Which of the game's textures a view of vrcompositor's shows: the kernel is asked once, then it is remembered. `made` goes up with each view, image or
//! memory that comes or goes there: a handle is used again for another texture (Phantom, as its level began: the loading screen's three
//! textures were looked at for the rest of the game, and hardly a picture counted as finished).
struct q1_seen
{
	unsigned made;
	struct q1_seen_one
	{
		uint64_t view, tried;
		uint32_t pid, id;
		int at; //!< in the game's page, -1: not found
	} one[24]; //!< (a game has several rings: another one while it loads, or for a layer of its own)
	unsigned next;
};

//! What is known of `view`, or an empty place for it (view 0)
static inline struct q1_seen_one *q1_seen_get(struct q1_seen *s, unsigned made, uint64_t view, uint32_t pid)
{
	if (s->made != made) {
		*s = (struct q1_seen){0};
		s->made = made;
	}
	for (int k = 0; k < 24; k++)
		if (s->one[k].view && s->one[k].view == view && s->one[k].pid == pid)
			return &s->one[k];
	struct q1_seen_one *p = &s->one[s->next++ % 24];
	*p = (struct q1_seen_one){0};
	return p;
}

#endif
