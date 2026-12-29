// quest1_app_done.h: a frame of vrcompositor's takes the newest picture of a game that the GPU is done with (issue #206).
//
// A frame has a picture of its own (`own`), settled long before it is submitted, and beside it the newest there is, which vrcompositor's shader takes
// only when that one was made for this very frame. A picture that was not settled on in time is never shown, the one before is shown twice. Beat Saber
// on 2026-12-26: 72 pictures a second made and 57 shown, on a bench as in the owner's hands, though each of the others had been handed over 11.6 ms
// before the frame that passed it over.
//
// But a picture is announced before the GPU is done with it, by up to 17 ms, and even up to 3 ms before it is submitted: being there proves nothing.
// What proves it is the fence of vrclient's submission that fills it. The game's layer knows that fence and counts those submissions (vrclient's own
// timeline signal goes up by one with each); vrcompositor's sees the pictures come into the ring. Which is which:
//
// SteamVR's numbers do not say it. A picture's number, the frame it is for and the value of vrcompositor's semaphore keep their distance to the count in
// a game that makes one picture a frame (1033 of 1033), and each of them goes astray in one that misses frames: a missed frame uses up a number.
// Counting does: each submission is one picture that comes into the ring, so pictures seen less pictures submitted never changes, but for two moments. A
// picture is announced up to 3 ms before it is submitted: one more. And the frame reads the ring some time before its own submission, so one submitted
// less than 6 ms ago may not be there yet: one less. In between, with the last submission 7 to 13 ms old, 950 frames of 950 on the headset had just
// the distance, in a game at 72 and in one at 48 pictures a second. So those frames vote, and the others do not. A frame of vrcompositor's that was late
// itself votes wrong now and then: one that disagrees takes three votes away. Four make it known. Until then, and at a frame that is further off than
// those two moments explain, nothing changes: vrcompositor's own choice stands.
//
// That distance is wrong in a slow game, whose numbers come at another moment (issue #224): since 2026-12-26 the textures say it (quest1_app_order.h),
// and the count is asked only as long as they do not: another SteamVR, or a game that has just begun.
//
// The page lies in the shared memory of a semaphore of vrcompositor's (quest1_compat_timeline.c), which both processes have anyway: no file, and gone
// with it.
#ifndef QUEST1_APP_DONE_H
#define QUEST1_APP_DONE_H

#include <stdbool.h>
#include <stdint.h>

#define Q1_DONE_VOTE_FROM_NS 7000000ull // the last submission's age at a frame that votes
#define Q1_DONE_VOTE_TO_NS 13000000ull
#define Q1_DONE_VOTES 4                 // so many make it known; and there are 12 at most
#define Q1_DONE_STALE_NS 300000000ull // a game that submitted nothing for so long says nothing

#define Q1_APP_TEXTURES 64
//! One of the textures that the game's pictures are written into (quest1_apporder.c)
struct q1_app_tex
{
	uint32_t id;    //!< 0: none; another one for each texture that ever was there
	int32_t fd;     //!< its file, in the game's process
	uint64_t wrote; //!< the count of the last picture written into it, 0: none yet
};

//! In the memory of vrcompositor's semaphore, all 0 until a game's layer writes there
struct q1_app_page
{
	uint32_t pid; //!< the game's
	uint32_t pad;
	uint64_t ns;   //!< of the last picture submitted
	uint64_t sent; //!< its count
	uint64_t done; //!< the count of the last one that the GPU is done with
	struct q1_app_tex tex[Q1_APP_TEXTURES];
};

enum q1_done { Q1_DONE_UNKNOWN, Q1_DONE_NOT, Q1_DONE_YES };

//! The game's, as vrclient submits a picture. (`done` first: a reader must not take the last game's for this one's.)
static inline void q1_done_sent(struct q1_app_page *d, uint32_t pid, uint64_t count, uint64_t done, uint64_t now)
{
	__atomic_store_n(&d->done, done, __ATOMIC_SEQ_CST);
	__atomic_store_n(&d->pid, pid, __ATOMIC_SEQ_CST);
	__atomic_store_n(&d->sent, count, __ATOMIC_SEQ_CST);
	__atomic_store_n(&d->ns, now, __ATOMIC_SEQ_CST);
}

//! ... and as the GPU is done with it, and with all before it
static inline void q1_done_fence(struct q1_app_page *d, uint32_t pid, uint64_t count)
{
	if (__atomic_load_n(&d->pid, __ATOMIC_SEQ_CST) == pid)
		__atomic_store_n(&d->done, count, __ATOMIC_SEQ_CST);
}

//! What vrcompositor's layer has learnt (the render thread's own)
struct q1_done_reader
{
	uint32_t pid;
	bool any;           //!< a frame was looked at
	uint32_t number[3]; //!< the ring's pictures at the last frame
	int64_t seen[3];    //!< the how many-th each of them is, 0: it was there before we looked
	int64_t count;      //!< pictures seen
	int64_t off;        //!< pictures seen less pictures submitted
	unsigned votes;     //!< for that
};

//! A frame at `now`, with the pictures `number` in the ring: whether the GPU is done with each.
static inline void q1_done_look(struct q1_done_reader *r, const struct q1_app_page *d, const uint32_t number[3], uint64_t now, enum q1_done done[3])
{
	uint32_t top = r->number[0], newest = number[0];
	for (int i = 1; i < 3; i++) {
		top = (int32_t)(r->number[i] - top) > 0 ? r->number[i] : top;
		newest = (int32_t)(number[i] - newest) > 0 ? number[i] : newest;
	}
	const bool first = !r->any || (int32_t)(newest - top) < 0; // (or the numbers began again)
	if (first) {
		*r = (struct q1_done_reader){0};
		top = newest - 1; // only the newest is counted: whether the two others came right before it is not known
	}
	const int64_t before = r->count;
	for (;;) { // the new ones, in their order
		int next = -1;
		for (int i = 0; i < 3; i++)
			if ((int32_t)(number[i] - top) > 0 && (next < 0 || (int32_t)(number[i] - number[next]) < 0))
				next = i;
		if (next < 0)
			break;
		top = number[next];
		r->seen[next] = ++r->count;
	}
	for (int i = 0; i < 3; i++) {
		if (number[i] != r->number[i] && r->seen[i] <= before)
			r->seen[i] = 0; // (not newer than all before it: not in SteamVR's order)
		r->number[i] = number[i];
	}
	r->any = true;

	done[0] = done[1] = done[2] = Q1_DONE_UNKNOWN;
	const uint64_t ns = d ? __atomic_load_n(&d->ns, __ATOMIC_SEQ_CST) : 0;
	const uint32_t pid = d ? __atomic_load_n(&d->pid, __ATOMIC_SEQ_CST) : 0;
	if (!ns || pid != r->pid || first) {
		r->pid = pid;
		r->votes = 0;
		if (!ns || first)
			return;
	}
	const uint64_t age = now > ns ? now - ns : 0;
	if (age > Q1_DONE_STALE_NS)
		return;
	const int64_t off = r->count - (int64_t)__atomic_load_n(&d->sent, __ATOMIC_SEQ_CST);
	if (age >= Q1_DONE_VOTE_FROM_NS && age <= Q1_DONE_VOTE_TO_NS) {
		r->votes = off == r->off ? r->votes + (r->votes < 12) : r->votes > 3 ? r->votes - 3 : 0;
		if (!r->votes) {
			r->off = off;
			r->votes = 1;
		}
	}
	if (r->votes < Q1_DONE_VOTES || off < r->off - 1 || off > r->off + 1)
		return;
	const int64_t finished = (int64_t)__atomic_load_n(&d->done, __ATOMIC_SEQ_CST);
	for (int i = 0; i < 3; i++)
		if (r->seen[i])
			done[i] = r->seen[i] - r->off <= finished ? Q1_DONE_YES : Q1_DONE_NOT;
}

// Which picture a frame takes: the newest of the ring's last two that is finished. Never one that is proven unfinished, never one older than the last
// one shown.
//
// But with both finished and the older one never shown, that one first: the next frame has the other. A game that keeps each vsync finishes its pictures
// at the same moment of every frame, and when that is about the moment a frame looks, two are there at one and none at the next: 71.7 pictures a second
// made, 9 of them never shown and as many shown twice (Beat Saber, 2026-12-26). It costs one frame of age, for as long as it serves: once Q1_TAKE_BEHIND
// frames in a row had a newer finished one than they showed, nothing came late meanwhile, and the next frame goes to the newest. (To wait longer when it
// was needed again soon after showed no more pictures.)
//
// Both of these are the fallback now: which picture is finished is read off the textures where that is possible (quest1_app_order.h, 2026-12-26).
//
// This reads no texture that the game may be drawing into. vrclient draws picture n into the texture of n-3 once vrcompositor has signalled the end of
// its first frame at which n-2 or a later one was there (quest1_appring.h). So with v the newest, until this frame has ended the game draws v+1 at
// most, into the texture of v-2, and v is safe; v-1 is too, unless a frame before this one had v there already: then v+2 may be under way in its
// texture. (vrcompositor's own choice is v or v-1.) The ring in any order: test_app_done.c. A number used up by a missed frame moves v+1 into the texture
// of v-1; that is taken only while the GPU has v before it, and all of v+1, behind which vrclient's copy into that texture waits.
// A game that lags (worn, 2026-12-29, Pistol Whip and Phantom: "large parts of the view are broken for one frame"). A picture can be in the ring long
// before the game submits it: 0.4 s in that session's log, with every picture submitted before it finished. Two rules then showed it, not begun:
// - six frames without a new finished picture made what is known doubtful. But as long as the GPU has finished nothing since the frame before (`idle`),
//   there is nothing newer to show, and no reason to doubt: the last copy stays, for Q1_TAKE_IDLE_NS;
// - after a silence of Q1_DONE_STALE_NS nothing is known, and vrcompositor's own choice stood. That is right while it is the picture shown already.
//   A newer one waits for its submission; but a game that goes on without a word (Q1_TAKE_HUSH pictures of it) is shown as before.
#define Q1_TAKE_HUSH 3u
#define Q1_TAKE_IDLE_NS 1500000000ull
#define Q1_TAKE_LAST 3u               // the copy that the last frame showed, once more
#define Q1_TAKE_LAST_NS 400000000ull  // for so long after it was made at most: its view is kept for 500 ms (quest1_keep_view.h). A fence later than
                                      // that is a GPU that hangs or a game that died, and a frozen picture must not stay for it
#define Q1_TAKE_BEHIND 72u            // a second of a game's
#define Q1_TAKE_LASTS 6               // so many frames in a row without a new picture though the game went on: a long hitch, or what is known of its
#define Q1_TAKE_DOUBT_NS 500000000ull // pictures is wrong. Nothing is believed for so long, and twice as long each time it comes again (64 times at most),
#define Q1_TAKE_GOOD 300              // until so many frames in a row went well. A hitch as a game loads had cost 5 s of the old way each time.
#define Q1_TAKE_PROOF 36u             // It ends sooner once so many frames, looked at meanwhile, would have gone well, twice as many each time it comes
                                      // again (8 times at most). The hitches of a song that loads had added up to 32 s of the old way: 57
                                      // pictures a second shown in the song's first half, 67 in the rest (2026-12-26)

struct q1_take_pic
{
	uint32_t number; //!< SteamVR's count of the game's pictures
	enum q1_done done;
};

struct q1_take
{
	uint32_t shown;    //!< the number of the picture of the last copy
	uint64_t shown_ns; //!< when that was made, 0: none
	uint32_t would;    //!< the number of the one that would have been taken, while nothing is believed
	uint32_t there;    //!< the newest picture that was there at a frame
	bool any;          //!< there was one
	bool sure;         //!< the caller's: what is finished is known from the textures (quest1_app_order.h), so nothing is doubted
	bool hushed;       //!< the caller's: the game submitted nothing for Q1_DONE_STALE_NS, that is why nothing is known
	bool idle;         //!< the caller's: the GPU finished none of the game's pictures since the frame before
	unsigned hush;     //!< pictures in a row that waited for its first word
	uint32_t hush_number; //!< the last of them
	unsigned lasts;    //!< frames in a row that showed it again, or would have
	uint64_t doubt_ns; //!< nothing is believed until then
	unsigned doubts;   //!< how often that came
	unsigned good;     //!< frames since the last such row that was too long
	unsigned behind;   //!< frames in a row that showed the older of two finished ones
};

//! The place in the ring that this frame's copy is made from, or Q1_TAKE_LAST. p: the ring's three by their places, own: the frame's place in it
static inline uint32_t q1_take(struct q1_take *t, const struct q1_take_pic p[3], uint32_t own, uint64_t now)
{
	const bool last = t->shown_ns && now - t->shown_ns < (t->idle ? Q1_TAKE_IDLE_NS : Q1_TAKE_LAST_NS);
	uint32_t newest = 0, best = 3;
	for (uint32_t i = 1; i < 3; i++)
		newest = (int32_t)(p[i].number - p[newest].number) > 0 ? i : newest;
	const bool second = !t->any || (int32_t)(p[newest].number - t->there) > 0; // (whether v-1 is safe)
	if (second)
		t->there = p[newest].number;
	t->any = true;
	if (t->sure)
		t->doubt_ns = 0;
	const bool doubting = now < t->doubt_ns;
	if (p[own].done == Q1_DONE_UNKNOWN) {
		if (doubting)
			t->good = 0; // (no proof)
		if (t->hushed && last && p[own].number != t->shown) {
			t->hush += t->hush <= Q1_TAKE_HUSH && (!t->hush || t->hush_number != p[own].number);
			t->hush_number = p[own].number;
			if (t->hush <= Q1_TAKE_HUSH)
				return Q1_TAKE_LAST;
		}
		if (p[own].number == t->shown)
			t->hush = 0;
		return own;
	}
	t->hush = 0;
	// While nothing is believed: what would have been shown, for the proof. What is shown meanwhile is vrcompositor's choice, often not finished yet,
	// and nothing finished is as new as that: by it no proof ever came (53 to 58 pictures of 71 shown for half a minute, 2026-12-26).
	const uint32_t shown = doubting ? t->would : t->shown;
	for (uint32_t i = 0; i < 3; i++) {
		const bool safe = i == newest || (second && p[newest].number - p[i].number == 1);
		if (safe && p[i].done == Q1_DONE_YES && (!last || (int32_t)(p[i].number - shown) >= 0) &&
		    (best > 2 || (int32_t)(p[i].number - p[best].number) > 0))
			best = i;
	}
	if (best < 3) {
		uint32_t older = best;
		for (uint32_t i = 0; i < 3; i++)
			if (last && best == newest && second && p[newest].number - p[i].number == 1 && p[i].done == Q1_DONE_YES && (int32_t)(p[i].number - shown) > 0)
				older = i;
		t->behind = older != best && t->behind < Q1_TAKE_BEHIND ? t->behind + 1 : 0;
		best = t->behind ? older : best;
		t->lasts = 0;
		t->would = p[best].number;
	} else if (last && (t->sure || t->idle || ++t->lasts < Q1_TAKE_LASTS || (int32_t)(p[own].number - shown) < 3)) {
		best = Q1_TAKE_LAST;
	} else {
		t->good = t->lasts = 0;
		t->would = p[own].number;
		if (last && !doubting) {
			t->doubt_ns = now + (Q1_TAKE_DOUBT_NS << t->doubts);
			t->doubts += t->doubts < 6;
		}
		return own;
	}
	if (++t->good >= Q1_TAKE_GOOD)
		t->doubts = 0;
	if (doubting) {
		if (t->good < Q1_TAKE_PROOF << (t->doubts < 3 ? t->doubts : 3))
			return own;
		t->doubt_ns = 0;
		if (best != Q1_TAKE_LAST && (int32_t)(p[best].number - t->shown) < 0)
			return own; // (never back)
	}
	return best;
}

//! The frame's copy was made from picture `number`
static inline void q1_took(struct q1_take *t, uint32_t number, uint64_t now)
{
	t->shown = number;
	t->shown_ns = now;
}

#endif
