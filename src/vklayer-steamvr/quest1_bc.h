// quest1_bc: PC block-compressed textures (BC1 to BC5 and BC7) rewritten as the ones the Adreno 540 reads (ETC2 and EAC).
//
// The GPU has no BC formats at all, and nearly every PC game ships its textures in them. Unpacked to RGBA8 they take 4 to 8
// times the memory; ETC2 and EAC have blocks of the same 4x4 texels and the same 8 or 16 bytes, so an image keeps its size
// and a copy between two such images stays a plain copy. The price is a second lossy compression, made while the game loads.
//
//   BC1 -> ETC2 RGB8A1   BC2, BC3, BC7 -> ETC2 RGBA8   BC4 -> EAC R11   BC5 -> EAC RG11
//
// Only the codec is here, with no Vulkan in it (test_bc.c); quest1_vkshim_bc.c puts it to use.
#ifndef QUEST1_BC_H
#define QUEST1_BC_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "quest1_bc7.h"

enum q1_bc { Q1_BC1, Q1_BC2, Q1_BC3, Q1_BC4, Q1_BC4S, Q1_BC5, Q1_BC5S, Q1_BC7 };

static inline unsigned q1_bc_block_bytes(enum q1_bc f) { return f == Q1_BC1 || f == Q1_BC4 || f == Q1_BC4S ? 8 : 16; }

static inline int q1_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// ---- decoding, into the few values a block has and the texels that take each: BC1 to BC5 have 4 colours and 8 values a
// channel for 16 texels, and the encoders below look at each value once. Texels are bits of a mask, numbered as ETC2 does:
// down the columns, x * 4 + y.

struct q1_colors {
	int n;
	uint8_t c[16][4];
	uint16_t at[16];
};
struct q1_values {
	int n;
	int v[16];
	uint16_t at[16];
};

static inline int q1_texel(int i) { return (i & 3) * 4 + (i >> 2); } // row by row -> down the columns

//! The colours of a BC1, BC2 or BC3 block; `three`: BC1's mode with three colours and transparent black is allowed.
static void q1_bc_color(const uint8_t *b, bool three, struct q1_colors *o)
{
	unsigned c0 = b[0] | b[1] << 8, c1 = b[2] | b[3] << 8;
	uint8_t(*p)[4] = o->c;
	for (int i = 0; i < 2; i++) {
		unsigned c = i ? c1 : c0, r = c >> 11, g = c >> 5 & 63, l = c & 31;
		p[i][0] = (uint8_t)(r << 3 | r >> 2);
		p[i][1] = (uint8_t)(g << 2 | g >> 4);
		p[i][2] = (uint8_t)(l << 3 | l >> 2);
	}
	bool four = c0 > c1 || !three;
	for (int k = 0; k < 3; k++) {
		int x = p[0][k], y = p[1][k];
		p[2][k] = (uint8_t)(four ? (2 * x + y + 1) / 3 : (x + y + 1) / 2);
		p[3][k] = (uint8_t)(four ? (x + 2 * y + 1) / 3 : 0);
	}
	p[0][3] = p[1][3] = p[2][3] = 255;
	p[3][3] = four ? 255 : 0;
	o->n = 4;
	memset(o->at, 0, sizeof(o->at));
	uint32_t s = b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24;
	for (int i = 0; i < 16; i++, s >>= 2)
		o->at[s & 3] |= (uint16_t)(1u << q1_texel(i));
}

//! A BC4 block, also BC3's alpha and each half of BC5.
static void q1_bc_channel(const uint8_t *b, bool is_signed, struct q1_values *o)
{
	int *p = o->v, lo = is_signed ? -127 : 0, hi = is_signed ? 127 : 255;
	p[0] = is_signed ? q1_clamp((int8_t)b[0], -127, 127) : b[0];
	p[1] = is_signed ? q1_clamp((int8_t)b[1], -127, 127) : b[1];
	int n = p[0] > p[1] ? 7 : 5;
	for (int i = 1; i < n; i++) {
		int s = (n - i) * p[0] + i * p[1];
		p[i + 1] = (s + (s < 0 ? -n / 2 : n / 2)) / n;
	}
	if (n == 5) {
		p[6] = lo;
		p[7] = hi;
	}
	o->n = 8;
	memset(o->at, 0, sizeof(o->at));
	uint64_t s = 0;
	for (int i = 0; i < 6; i++)
		s |= (uint64_t)b[2 + i] << 8 * i;
	for (int i = 0; i < 16; i++, s >>= 3)
		o->at[s & 7] |= (uint16_t)(1u << q1_texel(i));
}

// ---- encoding

static void q1_put64(uint8_t *o, uint64_t v)
{
	for (int i = 7; i >= 0; i--, v >>= 8)
		o[i] = (uint8_t)v;
}

static const int16_t q1_etc_mod[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};

static inline int q1_ones(unsigned v)
{
	v -= v >> 1 & 0x5555;
	v = (v & 0x3333) + (v >> 2 & 0x3333);
	v = (v + (v >> 4)) & 0x0F0F;
	return (int)((v + (v >> 8)) & 31);
}

//! One half of a block with its base colour: the best of the tables around the one its spread asks for. Returns the error.
static uint32_t q1_etc_half(const struct q1_colors *in, uint16_t half, const int base[3], bool punch, int *table, uint32_t *bits)
{
	// the modifiers add the same amount to the three channels: only the mean of the differences counts for the choice
	int d[16], count[16], most = 0, n = 0;
	uint16_t at[16];
	uint32_t clear = 0, hue = 0;
	for (int i = 0; i < in->n; i++) {
		uint16_t m = in->at[i] & half;
		if (!m)
			continue;
		const uint8_t *p = in->c[i];
		if (punch && p[3] < 128) {
			clear |= (uint32_t)m << 16; // index 2: transparent
			continue;
		}
		int e[3] = {p[0] - base[0], p[1] - base[1], p[2] - base[2]};
		at[n] = m;
		count[n] = q1_ones(m);
		d[n] = e[0] + e[1] + e[2]; // three times the difference
		int a = d[n] < 0 ? -d[n] : d[n];
		most = a > most ? a : most;
		// what the modifiers can't mend: the hue against the base's
		hue += (uint32_t)(count[n] * (3 * (e[0] * e[0] + e[1] * e[1] + e[2] * e[2]) - d[n] * d[n]));
		n++;
	}
	int t0 = 0;
	while (t0 < 7 && 3 * q1_etc_mod[t0][1] < most)
		t0++;
	uint32_t best = UINT32_MAX;
	for (int t = t0 ? t0 - 1 : 0; t <= t0; t++) {
		int s = punch ? 0 : 3 * q1_etc_mod[t][0], l = 3 * q1_etc_mod[t][1];
		uint32_t err = 0, b = clear;
		for (int i = 0; i < n; i++) {
			bool neg = d[i] < 0;
			int a = neg ? -d[i] : d[i];
			bool large = 2 * a > s + l;
			int e = a - (large ? l : s);
			err += (uint32_t)(count[i] * e * e);
			if (large)
				b |= at[i];
			if (neg && (large || !punch)) // with transparent texels index 0 is the base colour itself, and 2 is clear
				b |= (uint32_t)at[i] << 16;
		}
		if (err < best) {
			best = err;
			*table = t;
			*bits = b;
		}
	}
	return best + hue;
}

//! ETC2's planar mode: a smooth ramp over the block, which two flat halves draw as steps. Returns its error, or gives up early.
static uint32_t q1_etc_planar(const struct q1_colors *in, uint32_t limit, uint64_t *out)
{
	uint8_t of[16]; // texel, row by row -> its colour
	for (int c = 0; c < in->n; c++)
		for (unsigned m = in->at[c]; m; m &= m - 1)
			of[q1_texel(__builtin_ctz(m))] = (uint8_t)c;
	int q[3][3]; // O, H, V by channel, quantised
	uint32_t err = 0;
	static const uint8_t order[3] = {1, 0, 2}; // green first: most blocks are given up there
	for (int j3 = 0; j3 < 3; j3++) {
		int k = order[j3], px[16];
		// least squares of o + x * h + y * v over x, y in 0..3
		int s = 0, sx = 0, sy = 0;
		for (int i = 0; i < 16; i++) {
			int v = px[i] = in->c[of[i]][k];
			s += v;
			sx += v * (2 * (i & 3) - 3);
			sy += v * (2 * (i >> 2) - 3);
		}
		// slope per texel = sx / 40; mean = s / 16; o = mean - 1.5 (gx + gy); h = o + 4 gx
		float gx = (float)sx / 40.0f, gy = (float)sy / 40.0f, o = (float)s / 16.0f - 1.5f * (gx + gy);
		float want[3] = {o, o + 4.0f * gx, o + 4.0f * gy};
		int top = k == 1 ? 127 : 63, full[3];
		for (int j = 0; j < 3; j++) {
			q[j][k] = q1_clamp((int)(want[j] * (float)top / 255.0f + 0.5f), 0, top);
			full[j] = k == 1 ? q[j][k] << 1 | q[j][k] >> 6 : q[j][k] << 2 | q[j][k] >> 4;
		}
		for (int i = 0; i < 16; i++) {
			int v = q1_clamp(((i & 3) * (full[1] - full[0]) + (i >> 2) * (full[2] - full[0]) + 4 * full[0] + 2) >> 2, 0, 255) - px[i];
			err += (uint32_t)(3 * v * v); // the scale of q1_etc_half: nine times a third of the squares
		}
		if (err >= limit)
			return UINT32_MAX;
	}
	uint32_t ro = (uint32_t)q[0][0], go = (uint32_t)q[0][1], bo = (uint32_t)q[0][2], rh = (uint32_t)q[1][0], gh = (uint32_t)q[1][1],
	         bh = (uint32_t)q[1][2], rv = (uint32_t)q[2][0], gv = (uint32_t)q[2][1], bv = (uint32_t)q[2][2];
	uint32_t hi = ro << 25 | (go >> 6) << 24 | (go & 63) << 17 | (bo >> 5) << 16 | (bo >> 3 & 3) << 11 | (bo & 7) << 7 |
	              (rh >> 1) << 2 | 1u << 1 | (rh & 1);
	uint32_t lo = gh << 25 | bh << 19 | rv << 13 | gv << 6 | bv;
	// planar is told by blue leaving its 5 bits, and red and green staying in theirs: the free bits see to it
	int r5 = (int)(hi >> 27 & 31), dr = (int)(hi >> 24 & 7), g5 = (int)(hi >> 19 & 31), dg = (int)(hi >> 16 & 7);
	dr -= dr > 3 ? 8 : 0;
	dg -= dg > 3 ? 8 : 0;
	if (r5 + dr < 0 || r5 + dr > 31)
		hi ^= 1u << 31;
	if (g5 + dg < 0 || g5 + dg > 31)
		hi ^= 1u << 23;
	int b2 = (int)(hi >> 11 & 3), db = (int)(hi >> 8 & 3);
	hi |= b2 + db >= 4 ? 7u << 13 : 1u << 10;
	*out = (uint64_t)hi << 32 | lo;
	return err;
}

//! An ETC2 colour block; `a1`: the RGB8A1 kind, where a texel under half alpha is transparent.
static void q1_etc_color(const struct q1_colors *in, bool a1, uint8_t *o)
{
	static const uint16_t half[2][2] = {{0x00FF, 0xFF00}, {0x3333, 0xCCCC}}; // left and right, top and bottom
	bool punch = false;
	for (int i = 0; a1 && i < in->n; i++)
		punch |= in->at[i] && in->c[i][3] < 128;
	uint64_t best = 0;
	uint32_t best_err = UINT32_MAX;
	for (int flip = 0; flip < 2; flip++) {
		int avg[2][3], q[2][3], base[2][3];
		for (int h = 0; h < 2; h++) {
			int s[3] = {0, 0, 0}, n = 0;
			for (int i = 0; i < in->n; i++) {
				const uint8_t *p = in->c[i];
				int c = punch && p[3] < 128 ? 0 : q1_ones(in->at[i] & half[flip][h]);
				s[0] += c * p[0], s[1] += c * p[1], s[2] += c * p[2], n += c;
			}
			for (int k = 0; k < 3; k++)
				avg[h][k] = n == 8 ? s[k] >> 2 : n ? s[k] * 2 / n : -1; // twice the mean
		}
		for (int k = 0; k < 3; k++) { // a half with nothing to show takes the other's colour
			if (avg[0][k] < 0)
				avg[0][k] = avg[1][k];
			if (avg[1][k] < 0)
				avg[1][k] = avg[0][k];
			avg[0][k] = avg[0][k] < 0 ? 0 : avg[0][k];
			avg[1][k] = avg[1][k] < 0 ? 0 : avg[1][k];
		}
		bool diff = true;
		for (int k = 0; k < 3; k++) {
			q[0][k] = (avg[0][k] * 31 + 255) / 510;
			q[1][k] = (avg[1][k] * 31 + 255) / 510;
			int e = q[1][k] - q[0][k];
			if (e < -4 || e > 3) {
				diff = false;
				if (a1) // no other mode there: the nearest it can say
					q[1][k] = q[0][k] + q1_clamp(e, -4, 3);
			}
		}
		diff |= a1;
		for (int h = 0; h < 2; h++)
			for (int k = 0; k < 3; k++) {
				if (!diff)
					q[h][k] = (avg[h][k] * 15 + 255) / 510;
				base[h][k] = diff ? q[h][k] << 3 | q[h][k] >> 2 : q[h][k] * 17;
			}
		int t[2];
		uint32_t bits[2], err = 0;
		for (int h = 0; h < 2; h++)
			err += q1_etc_half(in, half[flip][h], base[h], punch, &t[h], &bits[h]);
		if (err >= best_err)
			continue;
		best_err = err;
		uint32_t hi = 0;
		for (int k = 0; k < 3; k++)
			hi |= diff ? (uint32_t)q[0][k] << (27 - 8 * k) | (uint32_t)((q[1][k] - q[0][k]) & 7) << (24 - 8 * k)
			           : (uint32_t)q[0][k] << (28 - 8 * k) | (uint32_t)q[1][k] << (24 - 8 * k);
		// bit 33: differential, or in RGB8A1 "no transparent texel"
		hi |= (uint32_t)t[0] << 5 | (uint32_t)t[1] << 2 | (uint32_t)(a1 ? !punch : diff) << 1 | (uint32_t)flip;
		best = (uint64_t)hi << 32 | bits[0] | bits[1];
	}
	uint64_t planar;
	if (!punch && best_err > 16 * 9 * 4 && q1_etc_planar(in, best_err, &planar) < best_err)
		best = planar;
	q1_put64(o, best);
}

static const int8_t q1_eac_mod[16][8] = {
    {-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12}, {-2, -5, -8, -13, 1, 4, 7, 12}, {-2, -4, -6, -13, 1, 3, 5, 12},
    {-3, -6, -8, -12, 2, 5, 7, 11}, {-3, -7, -9, -11, 2, 6, 8, 10},  {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10},
    {-2, -6, -8, -10, 1, 5, 7, 9},  {-2, -5, -8, -10, 1, 4, 7, 9},   {-2, -4, -8, -10, 1, 3, 7, 9},  {-2, -5, -7, -10, 1, 4, 6, 9},
    {-3, -4, -7, -10, 2, 3, 6, 9},  {-1, -2, -3, -10, 0, 1, 2, 9},   {-4, -6, -8, -9, 3, 5, 7, 8},   {-3, -5, -7, -9, 2, 4, 6, 8}};

//! An EAC block: ETC2's alpha, R11 and half of RG11, whose values are 8 times the 8-bit ones (signed too).
static void q1_eac(const struct q1_values *in, bool is_signed, uint8_t *o)
{
	int lo = 999, hi = -999, floor_ = is_signed ? -127 : 0, ceil_ = is_signed ? 127 : 255, n = 0, v[16], count[16];
	uint16_t at[16];
	for (int i = 0; i < in->n; i++) {
		if (!in->at[i])
			continue;
		v[n] = in->v[i];
		at[n] = in->at[i];
		count[n] = q1_ones(at[n]);
		lo = v[n] < lo ? v[n] : lo;
		hi = v[n] > hi ? v[n] : hi;
		n++;
	}
	int best_t = 13, best_m = 1, best_b = lo;
	uint8_t best_pick[16];
	memset(best_pick, 4, sizeof(best_pick)); // table 13 has a zero: a flat block is exact
	uint32_t best = UINT32_MAX;
	// a wide, a clustered and a lopsided spread; two more tables were a third of the time for 1 dB
	static const uint8_t tries[3] = {0, 3, 13};
	for (int k = 0; lo != hi && k < 3; k++) {
		const int8_t *m = q1_eac_mod[tries[k]];
		int span = m[7] - m[3], mul = q1_clamp((hi - lo + span - 1) / span, 1, 15);
		int b = q1_clamp((lo - m[3] * mul + hi - m[7] * mul + 1) >> 1, floor_, ceil_);
		uint32_t err = 0;
		uint8_t pick[16];
		for (int i = 0; i < n && err < best; i++) {
			// from the smallest up a table goes 3 2 1 0 4 5 6 7: past each middle that the value is over
			int x = 2 * (v[i] - b), j;
			if (x > (m[0] + m[4]) * mul)
				j = x > (m[5] + m[6]) * mul ? x > (m[6] + m[7]) * mul ? 7 : 6 : x > (m[4] + m[5]) * mul ? 5 : 4;
			else
				j = x > (m[2] + m[1]) * mul ? x > (m[1] + m[0]) * mul ? 0 : 1 : x > (m[3] + m[2]) * mul ? 2 : 3;
			int e = q1_clamp(b + m[j] * mul, floor_, ceil_) - v[i];
			err += (uint32_t)(count[i] * e * e);
			pick[i] = (uint8_t)j;
		}
		if (err < best) {
			best = err, best_t = tries[k], best_m = mul, best_b = b;
			memcpy(best_pick, pick, sizeof(pick));
		}
	}
	uint64_t s = 0;
	for (int i = 0; i < n; i++)
		for (unsigned m = at[i]; m; m &= m - 1)
			s |= (uint64_t)best_pick[i] << (45 - 3 * __builtin_ctz(m));
	q1_put64(o, (uint64_t)(uint8_t)best_b << 56 | (uint64_t)(best_m << 4 | best_t) << 48 | s);
}

//! One block, from `in` to `out` (they may be the same).
static void q1_bc_block(enum q1_bc f, const uint8_t *in, uint8_t *out)
{
	struct q1_colors c;
	struct q1_values v;
	uint8_t px[16][4], tmp[16];
	switch (f) {
	case Q1_BC1:
		q1_bc_color(in, true, &c);
		q1_etc_color(&c, true, tmp);
		break;
	case Q1_BC3:
		q1_bc_channel(in, false, &v);
		q1_bc_color(in + 8, false, &c);
		q1_eac(&v, false, tmp);
		q1_etc_color(&c, false, tmp + 8);
		break;
	case Q1_BC2:
		q1_bc_color(in + 8, false, &c);
		v.n = 16;
		for (int i = 0; i < 16; i++) {
			v.v[i] = (in[i / 2] >> (i & 1) * 4 & 15) * 17;
			v.at[i] = (uint16_t)(1u << q1_texel(i));
		}
		q1_eac(&v, false, tmp);
		q1_etc_color(&c, false, tmp + 8);
		break;
	case Q1_BC7: // every texel may be of its own
		q1_bc7(in, px);
		c.n = v.n = 16;
		memcpy(c.c, px, sizeof(px));
		for (int i = 0; i < 16; i++) {
			v.v[i] = px[i][3];
			c.at[i] = v.at[i] = (uint16_t)(1u << q1_texel(i));
		}
		q1_eac(&v, false, tmp);
		q1_etc_color(&c, false, tmp + 8);
		break;
	default: {
		bool s = f == Q1_BC4S || f == Q1_BC5S;
		for (unsigned h = 0; h < q1_bc_block_bytes(f); h += 8) {
			q1_bc_channel(in + h, s, &v);
			q1_eac(&v, s, tmp + h);
		}
	}
	}
	memcpy(out, tmp, q1_bc_block_bytes(f));
}
#endif
