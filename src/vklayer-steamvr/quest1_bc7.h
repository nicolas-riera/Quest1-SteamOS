// quest1_bc7: decodes a BC7 block (the "BPTC" of the Khronos Data Format specification, chapter 20) for quest1_bc.h.
#ifndef QUEST1_BC7_H
#define QUEST1_BC7_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

//! Which of two subsets each texel is in, by partition: bit i for texel i.
static const uint16_t q1_bc7_two[64] = {
    0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
    0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE, 0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
    0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
    0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22};
//! And of three: two bits a texel.
static const uint32_t q1_bc7_three[64] = {
    0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0, 0x5A5A5050, 0xAA550000, 0xAA555500, 0xAAAA5500,
    0x90909090, 0x94949494, 0xA4A4A4A4, 0xA9A59450, 0x2A0A4250, 0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040,
    0xA4A45000, 0x1A1A0500, 0x0050A4A4, 0xAAA59090, 0x14696914, 0x69691400, 0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200, 0xA9A58000,
    0x5090A0A8, 0xA8A09050, 0x24242424, 0x00AA5500, 0x24924924, 0x24499224, 0x50A50A50, 0x500AA550, 0xAAAA4444, 0x66660000, 0xA5A0A5A0,
    0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600, 0xAA444444, 0x54A854A8, 0x95809580, 0x96969600, 0xA85454A8, 0x80959580, 0xAA141414,
    0x96960000, 0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254};
//! The texel of each further subset whose index has one bit less.
static const uint8_t q1_bc7_anchor2[64] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8,  2,  2, 8,
                                           8,  15, 2,  8,  2,  2,  8,  8,  2,  2,  15, 15, 6,  8,  2,  8,  15, 15, 2, 8,  2, 2,
                                           2,  15, 15, 6,  6,  2,  6,  8,  15, 15, 2,  2,  15, 15, 15, 15, 15, 2,  2, 15};
static const uint8_t q1_bc7_anchor3a[64] = {3,  3,  15, 15, 8,  3,  15, 15, 8,  8,  6,  6,  6,  5,  3, 3, 3, 3,  8,  15, 3,  3,
                                            6,  10, 5,  8,  8,  6,  8,  5,  15, 15, 8,  15, 3,  5,  6, 10, 8, 15, 15, 3, 15, 5,
                                            15, 15, 15, 15, 3,  15, 5,  5,  5,  8,  5,  10, 5,  10, 8, 13, 15, 12, 3, 3};
static const uint8_t q1_bc7_anchor3b[64] = {15, 8,  8,  3,  15, 15, 3,  8,  15, 15, 15, 15, 15, 15, 15, 8,  15, 8,  15, 3, 15, 8,
                                            15, 8,  3,  15, 6,  10, 15, 15, 10, 8,  15, 3,  15, 10, 10, 8,  9,  10, 6,  15, 8, 15,
                                            3,  6,  6,  8,  15, 3,  15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3,  15, 15, 8};
static const uint8_t q1_bc7_w2[4] = {0, 21, 43, 64}, q1_bc7_w3[8] = {0, 9, 18, 27, 37, 46, 55, 64},
                     q1_bc7_w4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct q1_bits {
	uint64_t lo, hi;
};
static inline unsigned q1_take(struct q1_bits *b, unsigned n)
{
	if (!n)
		return 0;
	unsigned v = (unsigned)(b->lo & ((1u << n) - 1));
	b->lo = b->lo >> n | b->hi << (64 - n);
	b->hi >>= n;
	return v;
}

static void q1_bc7(const uint8_t *in, uint8_t px[16][4])
{
	// by mode: subsets, partition bits, rotation, index selection, colour, alpha, P bits per endpoint / per subset, index bits
	static const uint8_t modes[8][10] = {{3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},
	                                     {2, 6, 0, 0, 7, 0, 1, 0, 2, 0}, {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
	                                     {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};
	struct q1_bits b = {0, 0};
	for (int i = 0; i < 8; i++) {
		b.lo |= (uint64_t)in[i] << 8 * i;
		b.hi |= (uint64_t)in[8 + i] << 8 * i;
	}
	unsigned mode = 0;
	while (mode < 8 && !q1_take(&b, 1))
		mode++;
	if (mode == 8) { // reserved: transparent black
		memset(px, 0, 64);
		return;
	}
	const uint8_t *m = modes[mode];
	unsigned part = q1_take(&b, m[1]), rot = q1_take(&b, m[2]), sel = q1_take(&b, m[3]), n = m[0] * 2u, e[6][4];
	for (unsigned k = 0; k < 4; k++)
		for (unsigned i = 0; i < n; i++)
			e[i][k] = q1_take(&b, k == 3 ? m[5] : m[4]);
	unsigned p[6] = {0};
	for (unsigned i = 0; i < n; i++)
		p[i] = m[6] ? q1_take(&b, 1) : m[7] ? i & 1 ? p[i - 1] : q1_take(&b, 1) : 0;
	for (unsigned i = 0; i < n; i++)
		for (unsigned k = 0; k < 4; k++) {
			unsigned w = k == 3 ? m[5] : m[4], v = e[i][k];
			if (!w) {
				e[i][k] = 255;
				continue;
			}
			if (m[6] || m[7]) {
				v = v << 1 | p[i];
				w++;
			}
			v <<= 8 - w;
			e[i][k] = v | v >> w;
		}
	uint8_t set[16], idx[2][16] = {{0}};
	for (unsigned i = 0; i < 16; i++)
		set[i] = (uint8_t)(m[0] == 2 ? q1_bc7_two[part] >> i & 1 : m[0] == 3 ? q1_bc7_three[part] >> 2 * i & 3 : 0);
	for (unsigned t = 0; t < 2 && m[8 + t]; t++)
		for (unsigned i = 0; i < 16; i++) {
			bool anchor = !i || (m[0] == 2 && i == q1_bc7_anchor2[part]) ||
			              (m[0] == 3 && (i == q1_bc7_anchor3a[part] || i == q1_bc7_anchor3b[part]));
			idx[t][i] = (uint8_t)q1_take(&b, m[8 + t] - (anchor ? 1u : 0u));
		}
	for (unsigned i = 0; i < 16; i++) {
		const unsigned *a = e[set[i] * 2], *z = e[set[i] * 2 + 1];
		for (unsigned k = 0; k < 4; k++) {
			unsigned t = m[9] && (k == 3) != (sel != 0), w = m[8 + t];
			unsigned f = w == 2 ? q1_bc7_w2[idx[t][i]] : w == 3 ? q1_bc7_w3[idx[t][i]] : q1_bc7_w4[idx[t][i]];
			px[i][k] = (uint8_t)((a[k] * (64 - f) + z[k] * f + 32) >> 6);
		}
		if (rot) { // alpha changed places with a colour
			uint8_t s = px[i][3];
			px[i][3] = px[i][rot - 1];
			px[i][rot - 1] = s;
		}
	}
}
#endif
