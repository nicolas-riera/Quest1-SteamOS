// quest1_bc6h: decodes a BC6H block (HDR colours, the "BPTC float" of the Khronos Data Format specification, chapter 20) for
// quest1_vkshim_bc.c, and packs its texels as E5B9G9R9.
#ifndef QUEST1_BC6H_H
#define QUEST1_BC6H_H
#include "quest1_bc7.h"

//! The fields of each mode in the order they are stored: a channel (r g b), an endpoint (w x y z), then its bits "last-first", the
//! low one stored first; "a:b" is stored from the high one down. `d` is the partition. Bits of the base, of the deltas, by channel.
struct q1_bc6h_mode {
	uint8_t id, base, r, g, b; // id: as read, two bits or five
	bool delta, two;
	const char *bits;
};
static const struct q1_bc6h_mode q1_bc6h_modes[14] = {
    {0, 10, 5, 5, 5, true, true, "gy4 by4 bz4 rw9-0 gw9-0 bw9-0 rx4-0 gz4 gy3-0 gx4-0 bz0 gz3-0 bx4-0 bz1 by3-0 ry4-0 bz2 rz4-0 bz3"},
    {1, 7, 6, 6, 6, true, true,
     "gy5 gz4 gz5 rw6-0 bz0 bz1 by4 gw6-0 by5 bz2 gy4 bw6-0 bz3 bz5 bz4 rx5-0 gy3-0 gx5-0 gz3-0 bx5-0 by3-0 ry5-0 rz5-0"},
    {2, 11, 5, 4, 4, true, true, "rw9-0 gw9-0 bw9-0 rx4-0 rw10 gy3-0 gx3-0 gw10 bz0 gz3-0 bx3-0 bw10 bz1 by3-0 ry4-0 bz2 rz4-0 bz3"},
    {6, 11, 4, 5, 4, true, true, "rw9-0 gw9-0 bw9-0 rx3-0 rw10 gz4 gy3-0 gx4-0 gw10 gz3-0 bx3-0 bw10 bz1 by3-0 ry3-0 bz0 bz2 rz3-0 gy4 bz3"},
    {10, 11, 4, 4, 5, true, true, "rw9-0 gw9-0 bw9-0 rx3-0 rw10 by4 gy3-0 gx3-0 gw10 bz0 gz3-0 bx4-0 bw10 by3-0 ry3-0 bz1 bz2 rz3-0 bz4 bz3"},
    {14, 9, 5, 5, 5, true, true, "rw8-0 by4 gw8-0 gy4 bw8-0 bz4 rx4-0 gz4 gy3-0 gx4-0 bz0 gz3-0 bx4-0 bz1 by3-0 ry4-0 bz2 rz4-0 bz3"},
    {18, 8, 6, 5, 5, true, true, "rw7-0 gz4 by4 gw7-0 bz2 gy4 bw7-0 bz3 bz4 rx5-0 gy3-0 gx4-0 bz0 gz3-0 bx4-0 bz1 by3-0 ry5-0 rz5-0"},
    {22, 8, 5, 6, 5, true, true, "rw7-0 bz0 by4 gw7-0 gy5 gy4 bw7-0 gz5 bz4 rx4-0 gz4 gy3-0 gx5-0 gz3-0 bx4-0 bz1 by3-0 ry4-0 bz2 rz4-0 bz3"},
    {26, 8, 5, 5, 6, true, true, "rw7-0 bz1 by4 gw7-0 by5 gy4 bw7-0 bz5 bz4 rx4-0 gz4 gy3-0 gx4-0 bz0 gz3-0 bx5-0 by3-0 ry4-0 bz2 rz4-0 bz3"},
    {30, 6, 6, 6, 6, false, true,
     "rw5-0 gz4 bz0 bz1 by4 gw5-0 gy5 by5 bz2 gy4 bw5-0 gz5 bz3 bz5 bz4 rx5-0 gy3-0 gx5-0 gz3-0 bx5-0 by3-0 ry5-0 rz5-0"},
    {3, 10, 10, 10, 10, false, false, "rw9-0 gw9-0 bw9-0 rx9-0 gx9-0 bx9-0"},
    {7, 11, 9, 9, 9, true, false, "rw9-0 gw9-0 bw9-0 rx8-0 rw10 gx8-0 gw10 bx8-0 bw10"},
    {11, 12, 8, 8, 8, true, false, "rw9-0 gw9-0 bw9-0 rx7-0 rw10:11 gx7-0 gw10:11 bx7-0 bw10:11"},
    {15, 16, 4, 4, 4, true, false, "rw9-0 gw9-0 bw9-0 rx3-0 rw10:15 gx3-0 gw10:15 bx3-0 bw10:15"},
};

//! The table above as steps a decoder can run: where a run of bits goes.
struct q1_bc6h_step {
	uint8_t end, ch, shift, n; // endpoint 0..3, channel 0..2
	bool down;                 // stored from its high bit down
};
struct q1_bc6h_plan {
	struct q1_bc6h_step s[26];
	unsigned n;
};
static struct q1_bc6h_plan q1_bc6h_plans[14];
static int8_t q1_bc6h_by_id[32];

//! To be called once, before the first block.
static void q1_bc6h_init(void)
{
	memset(q1_bc6h_by_id, -1, sizeof(q1_bc6h_by_id));
	for (int m = 0; m < 14; m++) {
		struct q1_bc6h_plan *p = &q1_bc6h_plans[m];
		p->n = 0;
		for (const char *c = q1_bc6h_modes[m].bits; *c;) {
			struct q1_bc6h_step *s = &p->s[p->n++];
			unsigned v[2] = {0, 0}, k = 0;
			s->ch = *c == 'r' ? 0 : *c == 'g' ? 1 : 2;
			s->end = c[1] == 'w' ? 0 : (uint8_t)(c[1] - 'x' + 1);
			s->down = false;
			for (c += 2; *c && *c != ' '; c++) {
				if (*c == '-' || *c == ':') {
					s->down = *c == ':';
					k = 1;
				} else {
					v[k] = v[k] * 10 + (unsigned)(*c - '0');
				}
			}
			c += *c == ' ';
			unsigned lo = !k ? v[0] : s->down ? v[0] : v[1], hi = !k ? v[0] : s->down ? v[1] : v[0];
			s->shift = (uint8_t)lo;
			s->n = (uint8_t)(hi - lo + 1);
		}
		q1_bc6h_by_id[q1_bc6h_modes[m].id] = (int8_t)m;
	}
}

static inline int q1_sign(int v, unsigned bits) { return (int)((uint32_t)v << (32 - bits)) >> (32 - bits); }

static inline int q1_bc6h_wide(int v, unsigned bits, bool sign)
{
	if (!sign)
		return bits >= 15 || !v ? v : v == (1 << bits) - 1 ? 0xFFFF : ((v << 16) + 0x8000) >> bits;
	if (bits >= 16 || !v)
		return v;
	int a = v < 0 ? -v : v;
	a = a >= (1 << (bits - 1)) - 1 ? 0x7FFF : ((a << 15) + 0x4000) >> (bits - 1);
	return v < 0 ? -a : a;
}

//! The texels as half floats, row by row.
static void q1_bc6h(const uint8_t *in, bool sign, uint16_t px[16][3])
{
	struct q1_bits b = {0, 0};
	for (int i = 0; i < 8; i++) {
		b.lo |= (uint64_t)in[i] << 8 * i;
		b.hi |= (uint64_t)in[8 + i] << 8 * i;
	}
	unsigned id = q1_take(&b, 2);
	if (id > 1)
		id |= q1_take(&b, 3) << 2;
	int at = q1_bc6h_by_id[id], e[4][3] = {{0}};
	if (at < 0) { // reserved: black
		memset(px, 0, 16 * sizeof(px[0]));
		return;
	}
	const struct q1_bc6h_mode *m = &q1_bc6h_modes[at];
	for (unsigned i = 0; i < q1_bc6h_plans[at].n; i++) {
		const struct q1_bc6h_step *s = &q1_bc6h_plans[at].s[i];
		unsigned v = q1_take(&b, s->n);
		if (s->down) {
			unsigned r = 0;
			for (unsigned k = 0; k < s->n; k++)
				r |= (v >> k & 1) << (s->n - 1 - k);
			v = r;
		}
		e[s->end][s->ch] |= (int)(v << s->shift);
	}
	unsigned part = m->two ? q1_take(&b, 5) : 0, set = m->two ? q1_bc7_two[part] : 0;
	const uint8_t width[3] = {m->r, m->g, m->b};
	for (int c = 0; c < 3; c++) {
		if (sign)
			e[0][c] = q1_sign(e[0][c], m->base);
		for (int i = 1; i < (m->two ? 4 : 2); i++) {
			if (m->delta || sign)
				e[i][c] = q1_sign(e[i][c], width[c]);
			if (m->delta) {
				e[i][c] = (e[0][c] + e[i][c]) & ((1 << m->base) - 1);
				if (sign)
					e[i][c] = q1_sign(e[i][c], m->base);
			}
		}
		for (int i = 0; i < 4; i++)
			e[i][c] = q1_bc6h_wide(e[i][c], m->base, sign);
	}
	unsigned bits = m->two ? 3 : 4;
	for (unsigned i = 0; i < 16; i++) {
		bool anchor = !i || (m->two && i == q1_bc7_anchor2[part]);
		unsigned x = q1_take(&b, bits - anchor);
		int f = m->two ? q1_bc7_w3[x] : q1_bc7_w4[x];
		const int *lo = e[(set >> i & 1) * 2], *hi = e[(set >> i & 1) * 2 + 1];
		for (int c = 0; c < 3; c++) {
			int v = (lo[c] * (64 - f) + hi[c] * f + 32) >> 6;
			px[i][c] = (uint16_t)(!sign ? v * 31 >> 6 : v < 0 ? -v * 31 >> 5 | 0x8000 : v * 31 >> 5);
		}
	}
}

//! Three half floats that are not negative as one E5B9G9R9: 9 bits a channel under the exponent of the largest.
static inline uint32_t q1_e5b9g9r9(const uint16_t h[3])
{
	uint32_t top = h[0] > h[1] ? h[0] : h[1], out = 0;
	top = h[2] > top ? h[2] : top;
	uint32_t e = (top >> 10 ? top >> 10 : 1) + 1;
	if (e < 31 && (top & 1023) >= 1022) // it would round up to 512
		e++;
	for (int c = 0; c < 3; c++) {
		uint32_t own = h[c] >> 10, v = own ? 1024 | (h[c] & 1023) : h[c], s = e + 1 - (own ? own : 1);
		v = s > 12 ? 0 : (v + (1u << (s - 1))) >> s;
		out |= (v > 511 ? 511 : v) << 9 * c;
	}
	return out | e << 27;
}
#endif
