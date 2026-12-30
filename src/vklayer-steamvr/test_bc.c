// test_bc.c: quest1_bc.h, BC blocks rewritten as ETC2 and EAC. What it writes is decoded here as the GPU would and compared
// with the texels of the BC block. Exits 0 when every check passes. Built and run by tests/test_native.py.
#include <stdio.h>
#include <stdlib.h>

#include "quest1_bc.h"
#include "quest1_bc6h.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static uint64_t be64(const uint8_t *b)
{
	uint64_t v = 0;
	for (int i = 0; i < 8; i++)
		v = v << 8 | b[i];
	return v;
}
static unsigned bits(uint64_t v, int hi, int lo) { return (unsigned)(v >> lo & ((1ull << (hi - lo + 1)) - 1)); }

//! ETC2 colour; false for the T and H modes, which the encoder never writes.
static bool etc(const uint8_t *in, bool a1, uint8_t px[16][4])
{
	uint64_t v = be64(in);
	bool d = bits(v, 33, 33), flip = bits(v, 32, 32), diff = a1 || d, punch = a1 && !d;
	int base[2][3];
	for (int k = 0; k < 3; k++) {
		int s = 59 - 8 * k;
		if (!diff) {
			base[0][k] = (int)bits(v, s + 4, s + 1) * 17;
			base[1][k] = (int)bits(v, s, s - 3) * 17;
			continue;
		}
		int a = (int)bits(v, s + 4, s), e = (int)bits(v, s - 1, s - 3), b = a + (e > 3 ? e - 8 : e);
		if (b < 0 || b > 31) {
			if (k < 2)
				return false;
			int q[3][3] = {{(int)bits(v, 62, 57), (int)(bits(v, 56, 56) << 6 | bits(v, 54, 49)),
			                (int)(bits(v, 48, 48) << 5 | bits(v, 44, 43) << 3 | bits(v, 41, 39))},
			               {(int)(bits(v, 38, 34) << 1 | bits(v, 32, 32)), (int)bits(v, 31, 25), (int)bits(v, 24, 19)},
			               {(int)bits(v, 18, 13), (int)bits(v, 12, 6), (int)bits(v, 5, 0)}};
			for (int j = 0; j < 3; j++)
				for (int c = 0; c < 3; c++)
					q[j][c] = c == 1 ? q[j][c] << 1 | q[j][c] >> 6 : q[j][c] << 2 | q[j][c] >> 4;
			for (int i = 0; i < 16; i++) {
				for (int c = 0; c < 3; c++)
					px[i][c] = (uint8_t)q1_clamp(((i & 3) * (q[1][c] - q[0][c]) + (i >> 2) * (q[2][c] - q[0][c]) + 4 * q[0][c] + 2) >> 2, 0, 255);
				px[i][3] = 255;
			}
			return true;
		}
		base[0][k] = a << 3 | a >> 2;
		base[1][k] = b << 3 | b >> 2;
	}
	for (int i = 0; i < 16; i++) {
		int x = i & 3, y = i >> 2, h = flip ? y > 1 : x > 1, n = x * 4 + y;
		const int16_t *m = q1_etc_mod[h ? bits(v, 36, 34) : bits(v, 39, 37)];
		unsigned idx = bits(v, 16 + n, 16 + n) << 1 | bits(v, n, n);
		int add = (idx & 1 ? m[1] : punch ? 0 : m[0]) * (idx & 2 ? -1 : 1);
		bool clear = punch && idx == 2;
		for (int k = 0; k < 3; k++)
			px[i][k] = (uint8_t)(clear ? 0 : q1_clamp(base[h][k] + add, 0, 255));
		px[i][3] = clear ? 0 : 255;
	}
	return true;
}

static void eac(const uint8_t *in, bool s, int v[16])
{
	uint64_t b = be64(in);
	int base = s ? (int8_t)in[0] : in[0], mul = in[1] >> 4;
	for (int i = 0; i < 16; i++) {
		int n = (i & 3) * 4 + (i >> 2);
		v[i] = q1_clamp(base + q1_eac_mod[in[1] & 15][b >> (45 - 3 * n) & 7] * mul, s ? -127 : 0, s ? 127 : 255);
	}
}

static void put565(uint8_t *o, int r, int g, int b)
{
	unsigned c = (unsigned)(r >> 3 << 11 | g >> 2 << 5 | b >> 3);
	o[0] = (uint8_t)c;
	o[1] = (uint8_t)(c >> 8);
}

// the texels of a BC block, row by row
static void bc_color(const uint8_t *in, bool three, uint8_t px[16][4])
{
	struct q1_colors c;
	q1_bc_color(in, three, &c);
	for (int i = 0; i < 16; i++)
		for (int k = 0; k < c.n; k++)
			if (c.at[k] >> q1_texel(i) & 1)
				memcpy(px[i], c.c[k], 4);
}

static void bc_channel(const uint8_t *in, bool s, int v[16])
{
	struct q1_values c;
	q1_bc_channel(in, s, &c);
	for (int i = 0; i < 16; i++)
		for (int k = 0; k < c.n; k++)
			if (c.at[k] >> q1_texel(i) & 1)
				v[i] = c.v[k];
}

static int worst(const uint8_t a[16][4], const uint8_t b[16][4])
{
	int w = 0;
	for (int i = 0; i < 16; i++)
		for (int k = 0; k < 3; k++)
			w = a[i][3] && abs(a[i][k] - b[i][k]) > w ? abs(a[i][k] - b[i][k]) : w;
	return w;
}

int main(void)
{
	uint8_t in[16], out[16], want[16][4], got[16][4];
	int v[16], w[16];
	srand(1);

	// flat colours, most of a texture's blocks
	for (int n = 0; n < 4096; n++) {
		memset(in, 0, 8);
		put565(in, rand() & 255, rand() & 255, rand() & 255);
		memcpy(in + 2, in, 2);
		bc_color(in, true, want);
		q1_bc_block(Q1_BC1, in, out);
		CHECK(etc(out, true, got));
		CHECK(worst(want, got) <= 6);
	}
	// transparent texels stay so, and only they
	int clear = 0;
	for (int n = 0; n < 4096; n++) {
		for (int i = 0; i < 8; i++)
			in[i] = (uint8_t)rand();
		bc_color(in, true, want);
		q1_bc_block(Q1_BC1, in, out);
		CHECK(etc(out, true, got));
		for (int i = 0; i < 16; i++) {
			CHECK(want[i][3] == got[i][3]);
			clear += !want[i][3];
		}
	}
	CHECK(clear > 1000);
	// any two colours and any indices: always a mode the GPU reads as meant, and near on average
	long sum = 0;
	for (int n = 0; n < 4096; n++) {
		int r = rand() & 255, g = rand() & 255, b = rand() & 255, d = rand() % 60 - 30;
		for (int i = 0; i < 16; i++)
			in[i] = (uint8_t)rand();
		put565(in + 8, r, g, b);
		put565(in + 10, q1_clamp(r + d, 0, 255), q1_clamp(g + d, 0, 255), q1_clamp(b + d, 0, 255));
		bc_color(in + 8, false, want);
		q1_bc_block(Q1_BC3, in, out);
		CHECK(etc(out + 8, false, got));
		for (int i = 0; i < 16; i++)
			for (int k = 0; k < 3; k++)
				sum += abs(want[i][k] - got[i][k]);
	}
	CHECK(sum / (4096 * 48) <= 5);
	// one channel: flat ones exact, the rest within a few steps of their span; signed ones too, at both ends
	for (int s = 0; s < 2; s++)
		for (int n = 0; n < 4096; n++) {
			for (int i = 0; i < 8; i++)
				in[i] = (uint8_t)rand();
			if (n < 256)
				in[0] = in[1] = (uint8_t)n, memset(in + 2, 0, 6);
			bc_channel(in, s, v);
			q1_bc_block(s ? Q1_BC4S : Q1_BC4, in, out);
			eac(out, s, w);
			int lo = 999, hi = -999, far = 0;
			for (int i = 0; i < 16; i++) {
				lo = v[i] < lo ? v[i] : lo;
				hi = v[i] > hi ? v[i] : hi;
				far = abs(v[i] - w[i]) > far ? abs(v[i] - w[i]) : far;
			}
			CHECK(lo == hi ? !far : far <= (hi - lo) / 5 + 2);
		}
	// BC6H: every mode's fields fill the 82 bits of two regions or the 65 of one, and three blocks as the format has them
	q1_bc6h_init();
	for (int m = 0; m < 14; m++) {
		unsigned sum = m < 2 ? 2 : 5;
		for (unsigned i = 0; i < q1_bc6h_plans[m].n; i++)
			sum += q1_bc6h_plans[m].s[i].n;
		CHECK(sum + (q1_bc6h_modes[m].two ? 5 : 0) == (q1_bc6h_modes[m].two ? 82 : 65));
	}
	uint16_t hdr[16][3];
	uint8_t six[16] = {0x03}; // ten bits an endpoint, no deltas: 0 to the largest, by the index of each texel
	for (int i = 35; i < 65; i++)
		six[i / 8] |= (uint8_t)(1 << i % 8);
	for (int i = 1; i < 16; i++)
		six[8 + i / 2] |= (uint8_t)(i << 4 * (i & 1));
	q1_bc6h(six, false, hdr);
	CHECK(hdr[0][0] == 0 && hdr[15][0] == 0x7BFF && hdr[15][2] == 0x7BFF);
	for (int i = 1; i < 16; i++)
		CHECK(hdr[i][1] > hdr[i - 1][1]);
	q1_bc6h(six, true, hdr); // with a sign all ones are -1, next to nothing
	CHECK(hdr[0][0] == 0 && hdr[15][0] == (0x8000 | (96 * 31 >> 5)));
	// a delta that goes below zero is a negative number: base 1, delta -2 in the mode of 11 and 9 bits (Pillow 13 has it wrong)
	uint8_t below[16] = {0x07};
	for (int c = 0; c < 3; c++) {
		int v[2] = {5 + 10 * c, 35 + 10 * c};
		below[v[0] / 8] |= (uint8_t)(1 << v[0] % 8);
		for (int i = 1; i < 9; i++)
			below[(v[1] + i) / 8] |= (uint8_t)(1 << (v[1] + i) % 8);
	}
	below[15] = 0xF0;
	q1_bc6h(below, true, hdr);
	CHECK(hdr[0][0] < 0x100 && hdr[15][0] > 0x8000 && hdr[15][0] < 0x8100 && hdr[15][1] == hdr[15][0]);
	uint16_t white[3] = {0x3C00, 0x3C00, 0x3C00}, most[3] = {0x7BFF, 0, 0x7BFF};
	CHECK(q1_e5b9g9r9(white) == (16u << 27 | 256 << 18 | 256 << 9 | 256));
	CHECK(q1_e5b9g9r9(most) == (31u << 27 | 511 << 18 | 511));

	// BC7: mode 5 of one flat colour (7 bits a channel, 8 of alpha), and mode 6 from black to white
	memset(in, 0, 16);
	in[0] = 1 << 5;
	uint64_t lo = (uint64_t)100 << 8 | (uint64_t)100 << 15 | (uint64_t)50 << 22 | (uint64_t)50 << 29 | (uint64_t)20 << 36 | (uint64_t)20 << 43 |
	              (uint64_t)200 << 50;
	for (int i = 1; i < 8; i++)
		in[i] = (uint8_t)(lo >> 8 * i);
	in[7] |= (uint8_t)(200 << 2);
	in[8] = 200 >> 6;
	q1_bc7(in, want);
	CHECK(want[7][0] == 201 && want[7][1] == 100 && want[7][2] == 40 && want[7][3] == 200);
	q1_bc_block(Q1_BC7, in, out);
	CHECK(etc(out + 8, false, got) && worst(want, got) <= 6);
	eac(out, false, w);
	CHECK(w[0] == 200 && w[15] == 200);
	memset(in, 0, 16);
	q1_bc7(in, want); // no mode bit: reserved, transparent black
	CHECK(!want[3][0] && !want[3][3]);
	// BC2's alpha is given texel by texel, BC5 is two BC4 blocks
	for (int i = 0; i < 16; i++)
		in[i] = i < 8 ? 0xF0 : 0;
	q1_bc_block(Q1_BC2, in, out);
	eac(out, false, w);
	for (int i = 0; i < 16; i++)
		CHECK(abs(w[i] - (i & 1 ? 255 : 0)) <= 2);
	for (int i = 0; i < 16; i++)
		in[i] = (uint8_t)rand();
	uint8_t half[16];
	q1_bc_block(Q1_BC5, in, out);
	q1_bc_block(Q1_BC4, in, half);
	q1_bc_block(Q1_BC4, in + 8, half + 8);
	CHECK(!memcmp(out, half, 16));

	if (!failed)
		printf("ok\n");
	return failed;
}
