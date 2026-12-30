// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_warp_split.c: quest1_warp_split.h: the warp's cells cut at the lens' edge cover what the panel shows of the render once, and nothing else
// needs drawing; with the head still each point reads the place it did in the whole grid; with the head turned each colour ends at the same
// points, and up to there every place is in the render. Build: gcc -std=gnu11 -O2 test_warp_split.c -o test_warp_split -lm
#include "quest1_warp_soa.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c) && fails++ < 10) \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	} while (0)

#define G Q1_SPLIT_GRID
#define NV Q1_SPLIT_NV

static float
rnd(float a, float b)
{
	return a + (b - a) * (float)rand() / (float)RAND_MAX;
}

static void
rotation(float yaw, float pitch, float roll, float m[9])
{
	const float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch), cr = cosf(roll), sr = sinf(roll);
	const float r[9] = {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp, cp * sr, cp * cr, -sp,
	                    -sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp};
	memcpy(m, r, sizeof(r));
}

static const float L = -0.9f, R = 1.28f, U = 1.07f, D = -1.33f;

//! The grid's vertices' directions through a lens
static void
lens(float bend, float (*dir)[6])
{
	for (int n = 0; n < NV; n++) {
		const float x = 0.763f * (2.0f * (float)(n % (G + 1)) / G - 1) + 0.077f, y = -0.848f * (2.0f * (float)(n / (G + 1)) / G - 1) - 0.07f;
		const float r2 = x * x + y * y, s = 1 + bend * (r2 + r2 * r2);
		for (int k = 0; k < 3; k++) {
			const float q = s * (k == 0 ? 0.996f - 0.007f * r2 : k == 1 ? 1 : 1.006f + 0.02f * r2);
			dir[n][2 * k] = x * q, dir[n][2 * k + 1] = y * q;
		}
	}
}

//! The place of a vertex in the render, turned by m, and clamped to it if the panel shows it with the head still: one after the other, as until 2026-12-30
static void
one(const float d[6], const float m[9], const float half[2], float at[6])
{
	const bool seen = q1_warp_edge_seen(d[2], d[3], L, R, D, U);
	for (int k = 0; k < 3; k++) {
		const float a = d[2 * k], b = d[2 * k + 1], e = -(m[6] * a + m[7] * b - m[8]);
		at[2 * k] = q1_warp_edge_fill(((m[0] * a + m[1] * b - m[2]) / e - L) / (R - L), seen, half[0]);
		at[2 * k + 1] = q1_warp_edge_fill((U - (m[3] * a + m[4] * b - m[5]) / e) / (U - D), seen, half[1]);
	}
}

//! All of the split's vertices as a mesh, the head turned from rotation `top` at the first row to `bot` at the last
static void
turn(const struct q1_split *s, const float top[9], const float bot[9], const float half[2], float *mesh)
{
	static struct q1_soa at;
	float rows[G + 1][9];
	const float tan[4] = {L, R, U, D};
	for (int j = 0; j <= G; j++) {
		for (int k = 0; k < 9; k++) {
			rows[j][k] = top[k] + (bot[k] - top[k]) * (float)j / G;
		}
	}
	memset(&at, 0x7f, sizeof(at));
	q1_soa_turn(s, (const float(*)[9])rows, tan, half, &at);
	q1_soa_store(s, &at, mesh, 0, s->n);
}

//! The place of the point (x, y) of the panel, in the triangle a, b, c of a mesh. False: beside it. `in`: how far inside, at least
static bool
place(const float *mesh, const uint16_t *q, float x, float y, float at[6], float *in)
{
	const float *a = mesh + 8 * q[0], *b = mesh + 8 * q[1], *c = mesh + 8 * q[2];
	const double area = ((double)b[0] - a[0]) * ((double)c[1] - a[1]) - ((double)c[0] - a[0]) * ((double)b[1] - a[1]);
	if (area == 0) {
		return false;
	}
	const double wb = (((double)x - a[0]) * ((double)c[1] - a[1]) - ((double)c[0] - a[0]) * ((double)y - a[1])) / area;
	const double wc = (((double)b[0] - a[0]) * ((double)y - a[1]) - ((double)x - a[0]) * ((double)b[1] - a[1])) / area, wa = 1 - wb - wc;
	if (wa < 0 || wb < 0 || wc < 0) {
		return false;
	}
	*in = (float)(fmin(wa, fmin(wb, wc)) * sqrt(fabs(area)));
	for (int k = 0; k < 6; k++) {
		at[k] = (float)(wa * a[2 + k] + wb * b[2 + k] + wc * c[2 + k]);
	}
	return true;
}

int
main(void)
{
	srand(7);
	static struct q1_split s, none;
	static float dir[NV][6], still[8 * Q1_SPLIT_ALL], first[8 * Q1_SPLIT_ALL], turned[8 * Q1_SPLIT_ALL];
	const float tan[4] = {L, R, U, D};
	const float half[2] = {0.5f / 1216, 0.5f / 1344}, identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
	int dark = 0, fringe = 0;
	for (int round = 0; round < 6; round++) {
		const float bend = 0.22f + 0.03f * (float)round;
		lens(bend, dir);
		q1_split_none(&none, (const float(*)[6])dir);
		CHECK(none.grid == NV && none.n == NV + 3 && none.count == G * G * 6 && none.whole == none.count);
		for (int n = 0; n < NV; n++) {
			still[8 * n] = none.x[n], still[8 * n + 1] = none.y[n];
			one(dir[n], identity, half, still + 8 * n + 2);
		}
		CHECK(q1_split_make(&s, (const float(*)[6])dir, tan, half));
		CHECK(s.grid < NV && s.cuts % 4 == 0 && s.cuts - s.grid < 4 && s.n % 4 == 0 && s.n > s.cuts + 100 && s.whole < s.count && s.count % 6 == 0 && s.whole % 6 == 0);
		static bool used[Q1_SPLIT_ALL];
		memset(used, 0, sizeof(used));
		for (uint32_t i = 0; i < s.count; i++) {
			CHECK(s.idx[i] < s.n && (s.idx[i] < s.grid || s.idx[i] >= s.cuts) && (i >= s.whole || s.idx[i] < s.grid));
			used[s.idx[i]] = true;
		}
		for (int i = 0; i < s.n; i++) { // (nothing is turned for nothing)
			CHECK(used[i] || (i >= s.grid && i < s.cuts) || i >= s.n - 3);
		}
		for (int j = 0; j <= G; j++) {
			for (int i = s.start[j]; i < s.start[j + 1]; i++) {
				CHECK(fabsf(s.y[i] - (2.0f * (float)j / G - 1)) < 1e-6f && (i == s.start[j] || s.x[i] > s.x[i - 1]));
			}
			for (uint32_t c = s.cells[j]; j < G && c < s.cells[j + 1]; c += 6) {
				CHECK(s.idx[c] >= s.start[j] && s.idx[c] < s.start[j + 1] && s.idx[c + 2] >= s.start[j + 1] && s.idx[c + 2] < s.start[j + 2]);
			}
		}
		CHECK(s.start[0] == 0 && s.start[G + 1] == s.grid && s.cells[0] == 0 && s.cells[G] == s.whole);
		turn(&s, identity, identity, half, first);
		float m[9], more[9];
		const float yaw = rnd(-0.09f, 0.09f), pitch = rnd(-0.09f, 0.09f), roll = rnd(-0.05f, 0.05f);
		rotation(yaw, pitch, roll, m), rotation(yaw * 1.2f, pitch * 1.2f, roll, more);
		turn(&s, m, more, half, turned);
		for (int i = 0; i < s.grid; i++) { // four at a time as one by one
			float d[6], at[6], row[9];
			for (int k = 0; k < 9; k++) {
				row[k] = m[k] + (more[k] - m[k]) * 0.5f * (s.y[i] + 1);
			}
			for (int k = 0; k < 3; k++) {
				d[2 * k] = s.tx[k][i], d[2 * k + 1] = s.ty[k][i];
			}
			one(d, row, half, at);
			for (int k = 0; k < 6; k++) {
				CHECK(fabsf(at[k] - turned[8 * i + 2 + k]) < 2e-6f);
			}
		}
		for (int i = 0; i < 6000; i++) {
			const float x = rnd(-1, 1), y = rnd(-1, 1);
			float whole[6], in = 0, at[6], now[6];
			const int cell = (int)((y + 1) * 0.5f * G) * G + (int)((x + 1) * 0.5f * G);
			if (cell < 0 || cell >= G * G || (!place(still, none.idx + 6 * cell, x, y, whole, &in) && !place(still, none.idx + 6 * cell + 3, x, y, whole, &in))) {
				continue;
			}
			int found = 0;
			bool sure = in > 1e-4f; // (on an edge: in two of them, or in none by the last digit)
			for (uint32_t k = 0; k < s.count; k += 3) {
				if (place(first, s.idx + k, x, y, at, &in)) {
					found++;
					sure &= in > 1e-4f;
					float unused;
					CHECK(place(turned, s.idx + k, x, y, now, &unused));
					for (int c = 0; c < 6; c++) {
						CHECK(fabsf(at[c] - whole[c]) < 2e-5f);
					}
				}
			}
			if (!sure) {
				continue;
			}
			bool shows = false, ends = false;
			for (int c = 0; c < 3; c++) {
				const float *w = whole + 2 * c, *n = now + 2 * c;
				const bool lit = w[0] > -half[0] && w[0] < 1 + half[0] && w[1] > -half[1] && w[1] < 1 + half[1];
				const bool full = w[0] >= half[0] && w[0] <= 1 - half[0] && w[1] >= half[1] && w[1] <= 1 - half[1];
				shows |= lit, ends |= !full;
				if (found == 0) {
					continue;
				}
				// a colour's share of the border's black, the head still and turned
				const float was = fminf(fminf(w[0], 1 - w[0]) / half[0], fminf(w[1], 1 - w[1]) / half[1]);
				const float is = fminf(fminf(n[0], 1 - n[0]) / half[0], fminf(n[1], 1 - n[1]) / half[1]);
				CHECK(fabsf(fmaxf(fminf(was, 1), -1) - fmaxf(fminf(is, 1), -1)) < 0.05f);
			}
			CHECK(found <= 1 && (found == 1 || !shows));
			dark += found == 0, fringe += found && ends;
		}
	}
	CHECK(dark > 100 && fringe > 100);
	// no room for the pieces (a grid that folds over the edge all over): whole, as before
	for (int n = 0; n < NV; n++) {
		for (int k = 0; k < 6; k++) {
			dir[n][k] = (n + n / (G + 1)) & 1 ? 1.4f : 0.6f;
		}
	}
	CHECK(!q1_split_make(&s, (const float(*)[6])dir, tan, half) && s.grid == NV && s.count == none.count && memcmp(s.idx, none.idx, sizeof(uint16_t) * none.count) == 0);
	if (!fails) {
		printf("test_warp_split: all checks passed (%d points of the fringe, %d beyond it)\n", fringe, dark);
	}
	return fails != 0;
}
