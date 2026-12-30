// test_app_done.c: which of a game's pictures a frame takes, and what proves that one is finished (quest1_app_done.h). On the PC: tests/test_native.py
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quest1_app_done.h"
#include "quest1_appcopy.h"
#include "quest1_appring.h"

static int failed;
#define CHECK(x) ((x) ? (void)0 : (void)(printf("line %d: %s\n", __LINE__, #x), failed = 1))
#define MS 1000000ll
#define PID 77

//! A frame at `t` with the newest picture v (numbers one apart): what is known of v (0), v-1 (1) and v-2 (2)
static enum q1_done look(struct q1_done_reader *r, const struct q1_app_page *d, uint32_t v, uint64_t t, int back)
{
	uint32_t n[3];
	enum q1_done done[3];
	for (uint32_t i = 0; i < 3; i++)
		n[(v - i) % 3] = v - i;
	q1_done_look(r, d, n, t, done);
	return done[(v - (uint32_t)back) % 3];
}

#define SEND(done_) (c++, q1_done_sent(&d, PID, c, (done_), t))

static void test_count(void)
{
	struct q1_app_page d = {0};
	struct q1_done_reader r = {0};
	uint64_t t = 5000 * MS, c = 4976;
	uint32_t v = 10582;
	CHECK(look(&r, NULL, v, t, 0) == Q1_DONE_UNKNOWN && look(&r, &d, v, t, 0) == Q1_DONE_UNKNOWN); // no page, no game
	// a picture a frame, each seen 11 ms after its submission: known after a few
	for (int i = 0; i < 20; i++) {
		SEND(c - 1);
		const enum q1_done is = look(&r, &d, ++v, t += 11 * MS, 0);
		CHECK(is == (i < Q1_DONE_VOTES ? Q1_DONE_UNKNOWN : Q1_DONE_NOT) || (i == Q1_DONE_VOTES - 1));
		q1_done_fence(&d, PID, c);
		CHECK(i < Q1_DONE_VOTES || look(&r, &d, v, t, 0) == Q1_DONE_YES);
		t += 3 * MS;
	}
	// submitted 2 ms before the frame, which does not have it yet, for as long as you like
	for (int i = 0; i < 400; i++) {
		SEND(c - 1);
		CHECK(look(&r, &d, v, t += 2 * MS, 0) == Q1_DONE_YES);
		q1_done_fence(&d, PID, c);
		CHECK(look(&r, &d, ++v, t += 4 * MS, 0) == Q1_DONE_YES);
		t += 8 * MS;
	}
	// announced and not submitted yet, 20 ms after the last one
	for (int i = 0; i < 400; i++) {
		SEND(c - 1);
		q1_done_fence(&d, PID, c);
		CHECK(look(&r, &d, ++v, t += 6 * MS, 0) == Q1_DONE_YES);
		CHECK(look(&r, &d, ++v, t += 14 * MS, 0) == Q1_DONE_NOT && look(&r, &d, v, t, 1) == Q1_DONE_YES);
		t += 2 * MS;
		SEND(c - 1);
		q1_done_fence(&d, PID, c);
		t += 14 * MS;
	}
	q1_done_fence(&d, PID + 1, c + 9); // another process
	CHECK(look(&r, &d, v + 1, t, 0) == Q1_DONE_NOT);
	SEND(c - 1);
	v++;
	// a game that stands still: nothing is said, and all is known again as it goes on
	CHECK(look(&r, &d, v, t + 2 * (uint64_t)Q1_DONE_STALE_NS, 0) == Q1_DONE_UNKNOWN);
	t += 900 * MS;
	SEND(c);
	CHECK(look(&r, &d, ++v, t += 6 * MS, 0) == Q1_DONE_YES);

	// pictures that came and went between two frames: nothing is said until it is known again
	t += 8 * MS;
	for (int i = 0; i < 6; i++)
		SEND(c - 1);
	v += 6;
	unsigned until = 0;
	for (; until < 30 && look(&r, &d, v, t += 10 * MS, 0) == Q1_DONE_UNKNOWN; until++) {
		t += 4 * MS;
		SEND(c - 1);
		v++;
	}
	CHECK(until > 3 && until < 12 && look(&r, &d, v, t, 1) == Q1_DONE_YES);

	// one frame that was late itself votes wrong: that changes nothing, and a wrong start is put right
	for (int i = 0; i < 40; i++) {
		t += 4 * MS;
		SEND(c - 1);
		const bool late = i % 10 == 9;
		CHECK(late || look(&r, &d, v + 1, t += 10 * MS, 1) == Q1_DONE_YES);
		if (late)
			look(&r, &d, v, t += 10 * MS, 0);
		v++;
	}
	r.off--;
	for (int i = 0; i < 9; i++) {
		t += 4 * MS;
		SEND(c - 1);
		look(&r, &d, ++v, t += 10 * MS, 0);
	}
	CHECK(look(&r, &d, v, t, 1) == Q1_DONE_YES && look(&r, &d, v, t, 0) == Q1_DONE_NOT);

	// SteamVR's numbers begin again; and the next game, in the same memory
	for (int game = 0; game < 2; game++) {
		v = game ? v : 3;
		c = 0;
		for (int i = 0; i < 8; i++) {
			t += 4 * MS;
			c++;
			q1_done_sent(&d, PID + (uint32_t)game, c, c - 1, t);
			const enum q1_done is = look(&r, &d, ++v, t += 10 * MS, 0);
			CHECK(is == (i < Q1_DONE_VOTES - 1 ? Q1_DONE_UNKNOWN : Q1_DONE_NOT) || i == Q1_DONE_VOTES - 1);
		}
	}
}

//! A missed frame uses up a number of SteamVR's (a song on the headset: 88 of 394 frames), and the ring's place goes with the number
static void test_numbers(void)
{
	struct q1_app_page d = {0};
	struct q1_done_reader r = {0};
	uint32_t ring[3] = {8679, 8680, 8681}, v = 8681;
	uint64_t t = 5000 * MS, c = 2416;
	unsigned known = 0;
	for (int i = 0; i < 3000; i++) {
		enum q1_done done[3];
		t += 14 * MS;
		if (i % 3 != 2) { // two pictures in three frames, the second number of each pair is used up
			v += i % 3 ? 2 : 1;
			ring[v % 3] = v;
			(c++, q1_done_sent(&d, PID, c, c - 1, t));
		}
		q1_done_look(&r, &d, ring, t + 8 * MS, done);
		if (i < 12)
			continue;
		known++;
		for (uint32_t k = 0; k < 3; k++) // (those of the first ring but its newest are not counted, and one of them stays there here)
			CHECK(done[k] == (ring[k] < 8681 ? Q1_DONE_UNKNOWN : ring[k] == v ? Q1_DONE_NOT : Q1_DONE_YES));
	}
	CHECK(known > 2900);
}

//! q1_take for the ring with the pictures v-2, v-1 and v (each in its place, the number's rest by 3), `done` theirs, and `own` the frame's
static uint32_t take3(const struct q1_take *was, uint32_t v, uint32_t own, enum q1_done d2, enum q1_done d1, enum q1_done d0, uint64_t t)
{
	struct q1_take_pic p[3];
	const enum q1_done done[3] = {d0, d1, d2};
	for (uint32_t i = 0; i < 3; i++)
		p[(v - i) % 3] = (struct q1_take_pic){v - i, done[i]};
	struct q1_take k = *was; // (one frame, and what came before it as it was)
	const uint32_t s = q1_take(&k, p, own % 3, t);
	return s == Q1_TAKE_LAST ? 0 : p[s].number;
}

static void test_take(void)
{
	const enum q1_done Y = Q1_DONE_YES, N = Q1_DONE_NOT, U = Q1_DONE_UNKNOWN;
	const uint64_t t = 5000 * MS;
	struct q1_take k = {0};
	// the newest that is proven finished, the frame's own or not
	CHECK(take3(&k, 8, 7, Y, Y, Y, t) == 8);
	CHECK(take3(&k, 8, 7, Y, Y, N, t) == 7);
	CHECK(take3(&k, 8, 8, Y, Y, N, t) == 7); // (its own is the unfinished one)
	CHECK(take3(&k, 8, 7, U, U, U, t) == 7 && take3(&k, 8, 8, Y, Y, U, t) == 8); // a game that says nothing: as before
	CHECK(take3(&k, 8, 7, Y, N, N, t) == 7); // (the oldest may be drawn into: its own, as before)
	// (the numbers go round)
	struct q1_take_pic p[3] = {{~0u, Y}, {0, Y}, {~0u - 1, Y}};
	CHECK(q1_take(&k, p, 0, t) == 1);
	// none finished: the last copy, when there is a recent one
	CHECK(take3(&k, 7, 7, N, N, N, t) == 7);
	q1_took(&k, 6, t - 14 * MS);
	CHECK(take3(&k, 7, 7, N, N, N, t + 300 * MS) == 0);
	CHECK(take3(&k, 7, 7, N, N, N, t + 500 * MS) == 7);
	// never back
	q1_took(&k, 8, t - 14 * MS);
	CHECK(take3(&k, 9, 7, Y, N, N, t) == 0);
	CHECK(take3(&k, 9, 7, Y, Y, N, t) == 8);
	// the one before the newest may be drawn into once a frame had the newest there
	k.there = 9;
	k.any = true;
	CHECK(take3(&k, 9, 9, Y, Y, N, t) == 0 && take3(&k, 9, 8, Y, Y, N, t) == 0 && take3(&k, 9, 9, Y, Y, Y, t) == 9 && take3(&k, 10, 9, Y, Y, N, t) == 9);
}

//! A game that goes on after a long silence: its first picture is there before anything is known of it (Pistol Whip, 2026-12-29)
static void test_hush(void)
{
	const enum q1_done U = Q1_DONE_UNKNOWN;
	struct q1_take k = {0};
	uint64_t t = 5000 * MS;
	uint32_t n = 50;
	unsigned blind = 0, waited = 0;
	for (int hitch = 0; hitch < 5; hitch++) {
		q1_took(&k, n, t);
		for (int f = 0; f < 60; f++, t += 14 * MS) { // the same picture all the time, of which nothing is known any more
			struct q1_take_pic q[3];
			for (uint32_t b = 0; b < 3; b++)
				q[(n - b) % 3] = (struct q1_take_pic){n - b, U};
			k.hushed = f > 21;
			CHECK(q1_take(&k, q, n % 3, t) == n % 3);
			q1_took(&k, n, t);
		}
		n++; // the next one, not submitted yet, then submitted, then finished
		for (int f = 0; f < 4; f++, t += 14 * MS) {
			struct q1_take_pic q[3];
			for (uint32_t b = 0; b < 3; b++)
				q[(n - b) % 3] = (struct q1_take_pic){n - b, f == 0 ? U : b || f == 3 ? Q1_DONE_YES : Q1_DONE_NOT};
			k.hushed = f == 0;
			k.sure = f > 0;
			const uint32_t s = q1_take(&k, q, n % 3, t);
			waited += s == Q1_TAKE_LAST;
			blind += s != Q1_TAKE_LAST && q[s].done != Q1_DONE_YES;
			CHECK(f < 3 || (s == n % 3));
			if (s != Q1_TAKE_LAST)
				q1_took(&k, q[s].number, t);
		}
		k.sure = false;
	}
	CHECK(!blind && waited >= 5);
	// a picture that is there 0.4 s before the game submits it, by the count, as that session had it: all submitted before it are finished
	for (int silence = 0; silence < 2; silence++) {
		k = (struct q1_take){0};
		q1_took(&k, n - 1, t);
		for (int f = 0; f < 60; f++, t += 14 * MS) {
			struct q1_take_pic q[3];
			const bool sent = f >= 30, unknown = !sent && f > 21, finished = f >= 32;
			for (uint32_t b = 0; b < 3; b++)
				q[(n - b) % 3] = (struct q1_take_pic){n - b, unknown ? U : b || finished ? Q1_DONE_YES : Q1_DONE_NOT};
			k.hushed = unknown;
			k.idle = f != 32 && !(silence && f < 8); // (or the pictures before it end meanwhile)
			const uint32_t s = q1_take(&k, q, n % 3, t);
			CHECK(finished ? s == n % 3 : s == Q1_TAKE_LAST || q[s].number == n - 1);
			if (s != Q1_TAKE_LAST)
				q1_took(&k, q[s].number, t);
		}
		CHECK(!k.doubts);
		n += 3;
	}
	// a game that never says anything again is shown all the same, a new picture each frame
	k.hushed = true;
	unsigned shown = 0;
	for (int f = 0; f < 100; f++, t += 14 * MS) {
		struct q1_take_pic q[3];
		n++;
		for (uint32_t b = 0; b < 3; b++)
			q[(n - b) % 3] = (struct q1_take_pic){n - b, U};
		if (q1_take(&k, q, n % 3, t) != Q1_TAKE_LAST)
			shown++, q1_took(&k, n, t);
	}
	CHECK(shown == 100 - Q1_TAKE_HUSH);
}

//! The picture's pose and its place are read through the same choice, whatever vrcompositor meant to show.
static void test_pose(void)
{
	static uint8_t L[2800];
	for (uint32_t newest = 0; newest < 4; newest++)
		for (uint32_t own = 0; own < 3; own++)
			for (uint32_t s = 0; s < 3; s++)
				for (int made_for_it = 0; made_for_it < 2; made_for_it++) {
					float B[100] = {0};
					const uint32_t frame = 500, was[2] = {own, frame};
					memcpy(L, &newest, 4);
					for (uint32_t k = 0; k < 3; k++) {
						const uint32_t f = made_for_it ? frame : frame - 1;
						const float pose = 10.0f + (float)k;
						memcpy(L + Q1_RING_PICS_AT + k * Q1_RING_PIC + 8, &f, 4);
						memcpy(L + Q1_RING_PICS_AT + k * Q1_RING_PIC + 32 + 256, &pose, 4);
					}
					memcpy(B + 96, was, 8);
					CHECK(q1_app_slot_of(L, B) == (made_for_it && newest < 3 ? newest : own)); // as the shader
					q1_app_take_slot(B, s);
					float pose;
					memcpy(&pose, L + Q1_RING_PICS_AT + q1_app_slot_of(L, B) * Q1_RING_PIC + 32 + 256, 4);
					CHECK(q1_app_slot_of(L, B) == s && pose == 10.0f + (float)s);
				}
}

//! What is believed of the pictures is wrong (they are "not finished" for ever): the picture does not freeze for it
static void test_doubt(void)
{
	struct q1_take k = {0};
	uint64_t t = 5000 * MS;
	uint32_t n = 100;
	q1_took(&k, n, t);
	unsigned lasts = 0, row = 0, worst = 0;
	for (int i = 0; i < 4000; i++) {
		t += 14 * MS;
		n++;
		struct q1_take_pic p[3];
		for (uint32_t b = 0; b < 3; b++)
			p[(n - b) % 3] = (struct q1_take_pic){n - b, Q1_DONE_NOT};
		const uint32_t s = q1_take(&k, p, n % 3, t) == Q1_TAKE_LAST ? 0 : n;
		row = !s ? row + 1 : 0;
		worst = row > worst ? row : worst;
		lasts += !s;
		if (s)
			q1_took(&k, n, t);
	}
	CHECK(worst < Q1_TAKE_LASTS && lasts <= 7 * Q1_TAKE_LASTS && k.doubts == 6); // 56 s of it
	// one hitch in a game that goes well costs half a second
	k = (struct q1_take){.doubts = 3};
	for (int i = 0; i < 2 * Q1_TAKE_GOOD; i++, n++) {
		const struct q1_take_pic p[3] = {{n / 3 * 3, Q1_DONE_YES}, {n / 3 * 3 + 1, Q1_DONE_YES}, {n / 3 * 3 + 2, Q1_DONE_YES}};
		const uint32_t s = q1_take(&k, p, n % 3, t += 14 * MS);
		q1_took(&k, p[s].number, t);
	}
	CHECK(k.doubts == 0);
	// the hitches of a song that loads cost its first seconds at most, not the 32 s they had added up to. 7: another hitch starts the proof anew. 8: at every
	// other frame nothing new is finished, which is no reason to doubt
	for (unsigned doubts = 1; doubts <= 8; doubts++) {
		k = (struct q1_take){.doubts = doubts < 6 ? doubts : 6, .doubt_ns = t + 32000 * MS, .would = n - 1};
		q1_took(&k, n - 1, t);
		int own = 0;
		for (int i = 0; i < 1000; i++, n++) {
			struct q1_take_pic p[3];
			const uint32_t late = doubts == 7 && i >= 50 && i < 56 ? 3 : doubts == 8 && i % 2 ? 2 : 1;
			for (uint32_t b = 0; b < 3; b++) // the newest is not finished: a frame that believes takes the one before, or the last once more
				p[(n - b) % 3] = (struct q1_take_pic){n - b, b >= late ? Q1_DONE_YES : Q1_DONE_NOT};
			const uint32_t s = q1_take(&k, p, n % 3, t += 14 * MS);
			own += s == n % 3;
			if (s != Q1_TAKE_LAST)
				q1_took(&k, p[s].number, t);
		}
		CHECK(own == (int)(36u << (doubts < 3 ? doubts : 3)) - 1 + (doubts == 7 ? 56 : 0));
	}
}

//! The game, its GPU, vrclient's ring and vrcompositor in any order, the page between them: no frame reads a texture that is not finished or that
//! the game may be drawing into, none goes back, and each shows the newest that was finished as it was submitted.
static void test_ring(void)
{
	unsigned took_newest = 0, took_last = 0;
	for (unsigned seed = 1; seed < 6000 && !failed; seed++) {
		struct q1_app_page d = {0};
		struct q1_done_reader reader = {0};
		struct q1_take take = {0};
		unsigned r = seed, drawing = 1, announced = 0, submitted = 0, waits = 0, finished = 0, own = 0, frame_newest = 0, was_newest = 0, reading = 0, last = 0;
		uint64_t signalled = 0, now = 5000 * MS;
		int busy = 0;
		for (uint32_t i = 0; i < 12; i++) { // (what came before, so that the distance is known)
			q1_done_sent(&d, PID, 89 + i, 89 + i, now += 4 * MS);
			look(&reader, &d, 989 + i, now += 10 * MS, 0);
		}
#define COUNT(k) (uint64_t)(101 + (k))
#define NUMBER(k) (uint32_t)(1001 + (k))
		for (int step = 0; step < 140 && drawing < 120; step++) {
			r = r * 1103515245u + 12345u;
			now += 7 * MS;
			const bool due = announced == drawing;
			switch ((r >> 16) % 6) {
			case 0: // the picture is announced to vrcompositor, before anything is submitted for it
				if (announced == drawing || waits != submitted || submitted > finished + 1 || // (an engine has two frames in hand at most)
				    signalled < q1_app_ring_wait(drawing - 1, true, true, true))
					break;
				CHECK(!reading || reading % 3 != drawing % 3); // its texture is written from now on
				announced = drawing;
				break;
			case 1: // ... and then its wait
				waits = submitted;
				break;
			case 2: // the GPU is done with the oldest one
				if (finished < submitted) {
					finished++;
					q1_done_fence(&d, PID, COUNT(finished));
				}
				break;
			case 3: // vrcompositor settles the next frame's own picture
				own = announced;
				break;
			case 4: { // ... submits the frame, with what is the newest then
				if (busy || !own)
					break;
				frame_newest = announced;
				struct q1_take_pic p[3];
				uint32_t numbers[3];
				enum q1_done done[3];
				for (int i = 0; i < 3; i++)
					numbers[(announced + 3 - (unsigned)i) % 3] = NUMBER((int)announced - i);
				q1_done_look(&reader, &d, numbers, now, done);
				if (now - d.ns > Q1_DONE_STALE_NS) { // (as vrcompositor would, and nothing to look at here)
					frame_newest = 0;
					break;
				}
				for (int i = 0; i < 3; i++) {
					p[i] = (struct q1_take_pic){numbers[i], done[i]};
					const int n = (int)(numbers[i] - NUMBER(0)); // (before the first: what was there before the test)
					CHECK(n < 1 || done[i] == (n <= (int)finished ? Q1_DONE_YES : Q1_DONE_NOT));
				}
				take.lasts = 0; // (test_doubt)
				const bool none = !take.shown_ns || now - take.shown_ns >= Q1_TAKE_LAST_NS; // no copy that could be shown instead
				const uint32_t s = q1_take(&take, p, own % 3, now);
				const unsigned before = was_newest;
				was_newest = announced;
				busy = 1;
				if (s == Q1_TAKE_LAST) {
					took_last++;
					CHECK(last); // and none of those that may be read is finished and as new
					CHECK(announced > finished && (announced - 1 > finished || announced - 1 < last || before >= announced));
					break;
				}
				const int v = (int)(p[s].number - NUMBER(0));
				if (v < 1) { // (a picture of before the test's)
					busy = 0;
					break;
				}
				CHECK(none || ((unsigned)v >= last && (unsigned)v <= finished));
				// no newer one was finished, but for the older of two that were both never shown
				CHECK(none || (unsigned)v == announced || p[announced % 3].done == Q1_DONE_NOT || (v == (int)announced - 1 && (unsigned)v > last));
				took_newest += (unsigned)v > own;
				reading = last = (unsigned)v;
				q1_took(&take, p[s].number, now);
				break;
			}
			case 5: // ... and the GPU ends it: the ring's textures before the newest picture's are the game's again
				if (busy && frame_newest > signalled)
					signalled = frame_newest;
				busy = 0;
				reading = 0;
				break;
			}
			if (due) { // ... and a moment later, at most a frame between, vrclient submits its copy into the ring
				submitted = drawing++;
				q1_done_sent(&d, PID, COUNT(submitted), COUNT(finished), now);
			}
		}
	}
	if (took_newest < 500 || took_last < 500) // (both happen)
		printf("%u newest, %u last\n", took_newest, took_last), failed = 1;
}

//! A game at the panels' rate whose pictures are finished about as the frames look, `at` before them on average, some a little earlier or later: each is
//! shown once. And the frame of age that this costs is given back as soon as they are finished well before.
static void test_same_rate(void)
{
	for (int at = -3; at <= 3; at++) {
		struct q1_take k = {0};
		const int64_t period = 13888889;
		uint64_t start = 5000 * MS;
		unsigned r = 7, shown = 0, twice = 0, old = 0;
		int64_t done[3200];
		for (int n = 0; n < 3200; n++) {
			r = r * 1103515245u + 12345u;
			const int64_t jitter = ((int64_t)((r >> 16) % 4001) - 2000) * 1000; // 2 ms each way
			done[n] = n * period - at * 1000000 + (n < 1000 ? jitter : -6000000);
		}
		uint32_t before = 0;
		for (int f = 10; f < 3000; f++) {
			const int64_t t = f * period;
			struct q1_take_pic p[3];
			for (int b = 0; b < 3; b++) // (picture f is there at frame f, finished or not)
				p[(f - b) % 3] = (struct q1_take_pic){(uint32_t)(f - b), done[f - b] <= t ? Q1_DONE_YES : Q1_DONE_NOT};
			const uint32_t s = q1_take(&k, p, (uint32_t)f % 3, start + (uint64_t)t);
			if (s == Q1_TAKE_LAST) {
				twice += f < 1000;
				continue;
			}
			CHECK(p[s].done == Q1_DONE_YES);
			shown += f < 1000 && p[s].number != before;
			old += f >= 1010 + (int)Q1_TAKE_BEHIND && p[s].number != (uint32_t)f;
			before = p[s].number;
			q1_took(&k, before, start + (uint64_t)t);
		}
		CHECK(shown >= 980 && twice <= 10); // of 990: a quarter of them was lost, as many shown twice
		CHECK(!old);
	}
}

int main(void)
{
	test_same_rate();
	test_count();
	test_numbers();
	test_take();
	test_hush();
	test_doubt();
	test_pose();
	test_ring();
	if (!failed)
		printf("ok\n");
	return failed;
}
