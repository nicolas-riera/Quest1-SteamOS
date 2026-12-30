// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_page.c: quest1_page.h: the texture coordinates of a place in the eye's buffer are those of the point SteamVR's vertex shader puts
// there, flat and bent, from anywhere; the rectangle left out of the frame shows nothing but the panel; and every cell of the warp is
// drawn once, with the page wherever one of its pixels may read it. Build: gcc -std=gnu11 -O2 test_page.c -o test_page -lm
#include "quest1_page.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c) && fails++ < 10) \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	} while (0)

static float
rnd(float a, float b)
{
	return a + (b - a) * (float)rand() / (float)RAND_MAX;
}

static void
turn(float *m, float yaw, float pitch, float roll, float scale, float x, float y, float z)
{
	const float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch), cr = cosf(roll), sr = sinf(roll);
	const float r[9] = {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp, cp * sr, cp * cr, -sp,
	                    -sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp};
	for (int i = 0; i < 3; i++) {
		for (int k = 0; k < 3; k++) {
			m[i * 4 + k] = r[i * 3 + k] * scale;
		}
	}
	m[3] = x, m[7] = y, m[11] = z;
	m[12] = m[13] = m[14] = 0, m[15] = 1;
}

#define G 40
#define NV ((G + 1) * (G + 1))

int
main(void)
{
	srand(5);
	int made = 0;
	for (int round = 0; round < 4000; round++) {
		float model[16], view[16], proj[16] = {0};
		// the eye looks along -z, the panel in front of it faces it
		turn(view, rnd(-0.6f, 0.6f), rnd(-0.4f, 0.4f), rnd(-0.3f, 0.3f), 1, rnd(-0.3f, 0.3f), rnd(-0.3f, 0.3f), 0);
		turn(model, rnd(-0.5f, 0.5f), rnd(-0.3f, 0.3f), 0, rnd(0.6f, 2.5f), rnd(-0.5f, 0.5f), rnd(-0.5f, 0.5f), rnd(-3, -1));
		proj[0] = rnd(0.7f, 1.1f), proj[2] = rnd(-0.2f, 0.2f), proj[5] = rnd(0.7f, 1.1f), proj[6] = rnd(-0.2f, 0.2f);
		proj[10] = -1, proj[11] = -0.1f, proj[14] = -1;
		const bool curved = round & 1;
		struct q1_page_draw d = {.model = model, .view = view, .proj = proj, .sy = 0.5625f, .ty = rnd(-0.1f, 0.1f), .sx = 1, .tx = 0,
		                         .curved = curved, .radius = rnd(0.6f, 3), .ax = 0.5f, .bx = 1, .ay = 0.5f, .by = 1,
		                         .uv0 = {0, 1}, .uv1 = {1, 0}};
		d.span = 1.0f / d.radius, d.start = d.span / 2; // as SteamVR's: the panel's width along the arc
		struct q1d_page_half p;
		if (!q1_page_make(&d, 1500, 1664, &p)) {
			continue;
		}
		made++;
		for (int i = 0; i < 40; i++) {
			const float s = rnd(0, 1), t = rnd(0, 1);
			float at[2], uv[2] = {-1, -1}, depth = -1;
			if (!q1_page_project(&d, s, t, at) || at[0] < 0 || at[0] > 1 || at[1] < 0 || at[1] > 1) {
				continue;
			}
			CHECK(q1_page_uv(&p, at[0], at[1], uv, &depth));
			CHECK(fabsf(uv[0] - s) < 2e-3f && fabsf(uv[1] - (1 - t)) < 2e-3f && depth > 0.05f);
		}
		for (int i = 0; i < 40; i++) { // in the rectangle: the panel, all of it
			float uv[2] = {-1, -1};
			CHECK(q1_page_uv(&p, rnd(p.rect[0], p.rect[2]), rnd(p.rect[1], p.rect[3]), uv, NULL));
			CHECK(uv[0] > 0 && uv[0] < 1 && uv[1] > 0 && uv[1] < 1);
		}
		// the warp's cells over it: a bent grid, its channels apart
		static float uv[NV][6];
		static uint8_t mask[NV];
		static uint16_t idx[G * G * 6], was[G * G * 6];
		const float zoom = rnd(0.9f, 1.3f), dx = rnd(-0.1f, 0.1f), dy = rnd(-0.1f, 0.1f), roll = rnd(-0.1f, 0.1f);
		for (int j = 0; j <= G; j++) {
			for (int i = 0; i <= G; i++) {
				const float x = (float)i / G - 0.5f, y = (float)j / G - 0.5f, k = zoom * (1 + 0.6f * (x * x + y * y));
				for (int c = 0; c < 3; c++) {
					const float q = k * (1 + 0.01f * (float)(c - 1));
					uv[j * (G + 1) + i][2 * c] = 0.5f + dx + q * (x - roll * y);
					uv[j * (G + 1) + i][2 * c + 1] = 0.5f + dy + q * (y + roll * x);
				}
				mask[j * (G + 1) + i] = q1_page_mask(uv[j * (G + 1) + i], p.rect, 1500, 1664);
			}
		}
		uint32_t n = 0;
		for (int j = 0; j < G; j++) {
			for (int i = 0; i < G; i++) {
				if (rand() % 8 == 0) {
					continue; // (warp_cull left it out)
				}
				const uint16_t a = (uint16_t)(j * (G + 1) + i), b = a + 1, c = a + G + 1, e = c + 1;
				uint16_t *q = idx + n;
				q[0] = a, q[1] = b, q[2] = c, q[3] = b, q[4] = e, q[5] = c;
				n += 6;
			}
		}
		memcpy(was, idx, sizeof(was));
		uint32_t edge, in;
		const uint32_t none = q1_page_split(mask, idx, n, &edge, &in);
		CHECK(none + edge + in == n && none % 6 == 0 && edge % 6 == 0);
		static uint8_t seen[NV];
		memset(seen, 0, sizeof(seen));
		for (uint32_t k = 0; k < n; k += 6) {
			const uint16_t *q = idx + k;
			CHECK(q[1] == q[0] + 1 && q[2] == q[0] + G + 1 && q[4] == q[2] + 1 && q[3] == q[1] && q[5] == q[2]);
			CHECK(seen[q[0]]++ == 0);
			int hit = 0, all = 1, join = 0; // (the frame holds the page, or a tap reads it, up to 3.5 of its pixels inside of the rectangle)
			for (int s = 0; s < 6; s++) {
				const float fx = rnd(0, 1), fy = rnd(0, 1);
				for (int c = 0; c < 3; c++) {
					float g[2];
					for (int o = 0; o < 2; o++) {
						g[o] = (1 - fy) * ((1 - fx) * uv[q[0]][2 * c + o] + fx * uv[q[1]][2 * c + o]) +
						       fy * ((1 - fx) * uv[q[2]][2 * c + o] + fx * uv[q[4]][2 * c + o]);
					}
					const int inside = g[0] > p.rect[0] + 1e-5f && g[0] < p.rect[2] - 1e-5f && g[1] > p.rect[1] + 1e-5f &&
					                   g[1] < p.rect[3] - 1e-5f;
					const int outside = g[0] < p.rect[0] - 1e-5f || g[0] > p.rect[2] + 1e-5f || g[1] < p.rect[1] - 1e-5f ||
					                    g[1] > p.rect[3] + 1e-5f;
					hit |= inside, all &= !outside;
					join |= g[0] < p.rect[0] + 3.49f / 1500 || g[0] > p.rect[2] - 3.49f / 1500 || g[1] < p.rect[1] + 3.49f / 1664 ||
					        g[1] > p.rect[3] - 3.49f / 1664;
				}
			}
			CHECK(k >= none || !hit);      // nothing of the page in a cell drawn without it
			CHECK(k < none + edge || (all && !join)); // and nothing else in one drawn without looking, nor where the two meet
		}
		for (uint32_t k = 0; k < n; k += 6) {
			CHECK(seen[was[k]] == 1);
		}
	}
	CHECK(made > 1000);
	// what it does not know is drawn as ever
	float m[16], v[16], P[16] = {0};
	turn(v, 0, 0, 0, 1, 0, 0, 0), turn(m, 0, 0, 0, 1, 0, 0, -1.5f);
	P[0] = P[5] = 0.9f, P[14] = -1;
	struct q1_page_draw d = {.model = m, .view = v, .proj = P, .sy = 0.5625f, .sx = 1, .ax = 0.5f, .bx = 1, .ay = 0.5f, .by = 1,
	                         .uv0 = {0, 1}, .uv1 = {1, 0}};
	struct q1d_page_half p;
	CHECK(q1_page_make(&d, 1500, 1664, &p));
	m[11] = -9; // too small
	CHECK(!q1_page_make(&d, 1500, 1664, &p));
	m[11] = 1; // behind the eye
	CHECK(!q1_page_make(&d, 1500, 1664, &p));
	m[11] = -1.5f, P[1] = 0.1f; // another projection
	CHECK(!q1_page_make(&d, 1500, 1664, &p));
	// what else is drawn over the page's part: the page 1.5 m away, flat, over most of the eye
	P[1] = 0;
	CHECK(q1_page_make(&d, 1500, 1664, &p));
	float part[4], clear[2][4];
	unsigned nc;
	const float *r = p.rect;
	const float left[4] = {r[0] - 0.05f, r[1] + 0.05f, r[0] + 0.1f, r[1] + 0.1f}, right[4] = {r[2] - 0.1f, r[1], r[2] + 0.05f, r[3]};
#define OTHER(q, m, n) ((struct q1_page_other){{(q)[0], (q)[1], (q)[2], (q)[3]}, m, n})
	const struct q1_page_other hidden = OTHER(left, 2.1f, 2.0f), laser = OTHER(right, 1.0f, 0.5f), across = OTHER(left, 1.7f, 1.4f);
	CHECK(q1_page_other_is(&p, &hidden, part) == Q1_PAGE_OVER_HIDDEN);
	CHECK(part[0] == r[0] && part[1] == left[1] && part[2] == left[2] && part[3] == left[3]);
	CHECK(q1_page_other_is(&p, &laser, part) == Q1_PAGE_OVER_NOT);
	CHECK(q1_page_other_is(&p, &across, part) == Q1_PAGE_OVER_MIXED);
	CHECK(q1_page_other_is(&p, &OTHER(left, 0, 0), part) == Q1_PAGE_OVER_MIXED);
	const float beside[4] = {0, 0, r[0], r[1]}; // wherever it is
	CHECK(q1_page_other_is(&p, &OTHER(beside, 0, 0), part) == Q1_PAGE_OVER_NOT);
	const struct q1_page_other two[2] = {hidden, laser}; // a panel behind and a laser in front, apart: the page stays Monado's
	CHECK(q1_page_fits(&p, two, 2, clear, 2, &nc) && nc == 1 && clear[0][0] == r[0] && clear[0][2] == left[2]);
	const struct q1_page_other over[2] = {hidden, OTHER(left, 1.0f, 0.9f)}; // the one in front would be made transparent too
	CHECK(!q1_page_fits(&p, over, 2, clear, 2, &nc));
	const struct q1_page_other cut[2] = {laser, across};
	CHECK(!q1_page_fits(&p, cut, 2, clear, 2, &nc));
	const struct q1_page_other many[3] = {hidden, hidden, hidden};
	CHECK(q1_page_fits(&p, many, 2, clear, 2, &nc) && nc == 2 && !q1_page_fits(&p, many, 3, clear, 2, &nc));
	// the level of its texture that is read: a page near its own size stays whole, SteamVR's settings, on the dashboard at 2.05, do not
	CHECK(q1_page_level(0, 1.45f, 11) == 0 && q1_page_level(0, 2.05f, 11) == 1 && q1_page_level(1, 2.05f, 11) == 1);
	CHECK(q1_page_level(0, 1.66f, 11) == 0 && q1_page_level(1, 1.66f, 11) == 1); // (a head that moves a little does not switch it)
	CHECK(q1_page_level(1, 1.5f, 11) == 0);
	CHECK(q1_page_level(1, 0, 11) == 1 && q1_page_level(0, 0, 11) == 0); // (no whole cell of it in view: as it was)
	CHECK(q1_page_level(1, 3, 1) == 0); // it has no half size, or one that is older than the picture
	if (!fails) {
		printf("test_page: all checks passed (%d panels)\n", made);
	}
	return fails != 0;
}
