// q1_order_look (quest1_app_order.h): a game played through at several speeds, its numbers known to a frame some time after the submission, no
// picture may be said finished before the GPU is done with it, and none that is may stay unknown for long.
#include "quest1_app_order.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c) ((c) ? (void)0 : (void)(fails++, printf("line %d: %s\n", __LINE__, #c)))
#define MS 1000000ll

//! The game: picture n is known by its number from said[n] on, submitted at sent[n], finished at end[n], its number num[n], its place at[n]. A frame that the game
//! missed uses up a number, and with it a place in half of the cases (recorded on the headset, Phantom: Covert Ops, 2026-12-26).
#define N 3000
static int64_t said[N], sent[N], end[N];
static uint32_t num[N];
static int at[N];

static int64_t between(int64_t a, int64_t b) { return a + rand() % (b - a + 1); }

static void play(const char *name, int64_t period, int64_t from, int64_t to, int64_t gpu, int64_t frame, uint32_t first, int miss)
{
	int64_t t = 1000 * MS;
	uint32_t number = first;
	for (int n = 0; n < N; n++) {
		t += between(period * 9 / 10, period * 11 / 10) + (rand() % 40 == 0 ? 60 * MS : 0);
		if (n > 1 && t < said[n - 2] + frame)
			t = said[n - 2] + frame; // (SteamVR lets it draw this one once a frame that knew the one before the last is over: quest1_appring.h)
		sent[n] = t;
		said[n] = t + between(from, to);
		end[n] = t + between(gpu / 2, gpu);
		if (n && end[n] <= end[n - 1])
			end[n] = end[n - 1] + 1;
		if (n && said[n] <= said[n - 1])
			said[n] = said[n - 1] + 1;
		const bool missed = rand() % 100 < miss;
		number += missed ? 2 : 1;
		num[n] = number;
		at[n] = n ? (at[n - 1] + (missed && rand() % 2 ? 2 : 1)) % 3 : 0;
	}
	struct q1_order order = {0};
	unsigned wrong = 0, yes = 0, late = 0, looks = 0;
	for (int64_t now = sent[60]; now < sent[N - 10]; now += frame) {
		const int64_t ring = now;
		int v = 0, s = 0, d = 0;
		while (v + 1 < N && said[v + 1] <= ring)
			v++;
		while (s + 1 < N && sent[s + 1] <= now)
			s++;
		while (d + 1 < N && end[d + 1] <= now)
			d++;
		if (v < 60 || s > v + 3)
			continue;
		uint32_t number3[3];
		uint64_t wrote[3] = {0};
		int pic[3] = {-1, -1, -1}, in[3] = {-1, -1, -1}; // the picture announced at a place, and the one that its texture was given last
		for (int n = v; n >= 0 && n > v - 60; n--)
			if (pic[at[n]] < 0)
				pic[at[n]] = n;
		for (int n = s; n >= 0 && n > s - 60; n--)
			if (in[at[n]] < 0)
				in[at[n]] = n;
		for (int i = 0; i < 3; i++) {
			number3[i] = num[pic[i]];
			wrote[i] = (uint64_t)in[i] + 1;
		}
		enum q1_done out[3];
		CHECK(q1_order_look(&order, number3, wrote, (uint64_t)d + 1, out));
		looks++;
		for (int i = 0; i < 3; i++) {
			const bool whole = pic[i] == in[i] && pic[i] <= d; // finished, and not written over
			wrong += out[i] == Q1_DONE_YES && !whole;
			yes += whole;
			late += whole && out[i] != Q1_DONE_YES;
		}
	}
	printf("%-28s %5u looks, %u said finished too soon, %.2f %% of the finished ones not known\n", name, looks, wrong, 100.0 * late / yes);
	CHECK(looks > 1000 && !wrong && late * 100 < yes);
}

int main(void)
{
	srand(1);
	play("72 a second", 13900000, 8 * MS, 24 * MS, 11 * MS, 9620000, 5, 5);
	play("90 a second", 11100000, 8 * MS, 24 * MS, 9 * MS, 11100000, 77, 2);
	play("35 a second", 28500000, 8 * MS, 24 * MS, 20 * MS, 9620000, 0xffffff00u, 25); // (its numbers go through 0)
	play("20 a second", 50000000, 8 * MS, 24 * MS, 45 * MS, 13900000, 1, 40);
	play("72 a second, known late", 13900000, 18 * MS, 34 * MS, 11 * MS, 13900000, 9, 5);

	// Phantom as the trace had it (2026-12-27): its pictures 825 to 837 are the numbers 6060 to 6072, each comes 28 to 30 ms after its submission
	{
		static const uint32_t num3[][3] = {{6059, 6060, 6061}, {6062, 6060, 6061}, {6062, 6063, 6061}, {6062, 6063, 6064}, {6065, 6063, 6064},
		                                   {6065, 6066, 6064}, {6065, 6066, 6067}, {6068, 6066, 6067}, {6068, 6069, 6067}, {6068, 6069, 6070}};
		static const uint64_t wrote3[][3] = {{827, 828, 826}, {827, 828, 829}, {830, 828, 829}, {830, 831, 829}, {830, 831, 832},
		                                     {833, 831, 832}, {833, 834, 832}, {833, 834, 835}, {836, 834, 835}, {836, 837, 835}};
		static const uint64_t done1[] = {827, 828, 829, 830, 831, 832, 833, 834, 835, 836};
		static const int newest[] = {2, 0, 1, 2, 0, 1, 2, 0, 1, 2};
		struct q1_order q = {0};
		enum q1_done e[3];
		for (int i = 0; i < 10; i++)
			CHECK(q1_order_look(&q, num3[i], wrote3[i], done1[i], e) && e[newest[i]] == Q1_DONE_YES && e[(newest[i] + 1) % 3] == Q1_DONE_NOT);
	}

	enum q1_done o[3];
	struct q1_order r = {0};
	const uint32_t n[3] = {12, 10, 11}; // v, v-2, v-1
	// the GPU is at v: what was shown half drawn; then finished
	CHECK(q1_order_look(&r, n, (uint64_t[]){10, 8, 9}, 9, o) && o[0] == Q1_DONE_NOT && o[2] == Q1_DONE_YES);
	CHECK(q1_order_look(&r, n, (uint64_t[]){10, 8, 9}, 10, o) && o[0] == Q1_DONE_YES);
	// the next two in the textures of v-2 and v-1, their numbers not known yet; then the first of them is
	CHECK(q1_order_look(&r, n, (uint64_t[]){10, 11, 12}, 11, o) && o[0] == Q1_DONE_YES && o[1] == Q1_DONE_NOT && o[2] == Q1_DONE_NOT);
	CHECK(q1_order_look(&r, (uint32_t[]){12, 13, 11}, (uint64_t[]){10, 11, 12}, 11, o) && o[1] == Q1_DONE_YES && o[2] == Q1_DONE_NOT);
	// 14 comes when its texture has the picture of 17 already
	CHECK(q1_order_look(&r, (uint32_t[]){12, 13, 14}, (uint64_t[]){13, 14, 15}, 15, o) && o[2] == Q1_DONE_NOT);
	// what is remembered is wrong (another game's): it does not stay so
	r = (struct q1_order){{12, 13, 14}, {110, 111, 112}, {true, true, true}, 0, 0, 0};
	bool back = false;
	for (int i = 0; i < 2 * Q1_ORDER_LOST + Q1_ORDER_REST; i++)
		back |= q1_order_look(&r, (uint32_t[]){12, 13, 14}, (uint64_t[]){10, 11, 12}, 12, o) && o[2] == Q1_DONE_YES;
	CHECK(back);
	// Phantom, three pictures ahead of its numbers: number k comes when its texture has the picture k + 3. Nothing is finished for the textures, so they are
	// asked for a moment only, less and less often
	r = (struct q1_order){0};
	unsigned asked = 0, finished = 0;
	for (uint32_t k = 100; k < 100 + 20000; k++) {
		uint32_t num3[3];
		uint64_t wrote3[3];
		for (uint32_t i = 0; i < 3; i++) {
			num3[(k - i) % 3] = k - i;
			wrote3[(k - i) % 3] = k - i + 3;
		}
		const bool told = q1_order_look(&r, num3, wrote3, k, o);
		asked += told;
		finished += told && (o[0] == Q1_DONE_YES || o[1] == Q1_DONE_YES || o[2] == Q1_DONE_YES);
	}
	printf("three ahead: the textures decided %u of 20000 looks, %u with a finished picture\n", asked, finished);
	CHECK(asked - finished < 200);
	// a view's texture is remembered until a view, an image or a memory comes or goes: its handle may be another texture's then
	struct q1_seen s = {0};
	struct q1_seen_one *p = q1_seen_get(&s, 1, 0xabc, 7);
	CHECK(!p->view);
	*p = (struct q1_seen_one){0xabc, 0, 7, 1, 18};
	CHECK(q1_seen_get(&s, 1, 0xabc, 7)->at == 18 && !q1_seen_get(&s, 1, 0xabc, 8)->view && q1_seen_get(&s, 1, 0xabc, 7)->at == 18);
	CHECK(!q1_seen_get(&s, 2, 0xabc, 7)->view);
	// one ring, as the game goes on; another scene's, once; and Synth Riders' three, a look each (2026-12-27): by the count, until that has been over for long
	struct q1_rings g = {0};
	bool one = true;
	for (int i = 0; i < 1000; i++)
		one &= q1_rings_one(&g, (int[]){4, 5, 6});
	one &= q1_rings_one(&g, (int[]){7, 8, 9}) && q1_rings_one(&g, (int[]){7, 8, 9});
	CHECK(one);
	unsigned told = 0;
	for (int i = 0; i < 360; i++)
		told += q1_rings_one(&g, (int[]){i % 3, 3 + i % 3, 6 + i % 3});
	CHECK(told < Q1_RINGS_MOVES);
	for (int i = 0; i < Q1_RINGS_STILL - 1; i++)
		CHECK(!q1_rings_one(&g, (int[]){2, 5, 8}));
	CHECK(q1_rings_one(&g, (int[]){2, 5, 8}));
	// nothing to go by
	CHECK(!q1_order_look(&r, n, (uint64_t[]){10, 0, 9}, 10, o) && !q1_order_look(&r, n, (uint64_t[]){9, 8, 9}, 10, o));
	printf(fails ? "%d failed\n" : "ok\n", fails);
	return fails != 0;
}
