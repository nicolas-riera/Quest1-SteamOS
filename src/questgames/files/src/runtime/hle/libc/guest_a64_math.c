/* sinf, cosf and sincosf for a 64-bit game, as its own code (guest_a64.S has the why): Hand Physics Lab asks for 1.3 million of them in the 40 s of its
 * start, and the engine kept and brought back the floating point's whole state around each. They are Arm's own (optimized-routines v23.01: math/sinf.c,
 * cosf.c, sincosf.c, sincosf.h, sincosf_data.c), which Android's C library has too, with these changes: one file, the forms for a CPU that rounds and
 * converts in one instruction (TOINT_INTRINSICS), no errno.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND (MIT OR Apache-2.0 WITH LLVM-exception)
 * Arm's part: Copyright (c) 1999-2022, Arm Limited. The MIT License:
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Compiled for the game's side: nothing outside of this file is called, and the constants are linked behind the code (guest_a64.ld).
 */
typedef unsigned int u32;
typedef unsigned long long u64;

typedef struct {
	double sign[4];           /* sign of sine in quadrants 0..3 */
	double hpi_inv;           /* 2 / PI */
	double hpi;               /* PI / 2 */
	double c0, c1, c2, c3, c4; /* cosine polynomial */
	double s1, s2, s3;        /* sine polynomial */
} sincos_t;

/* The 2nd entry computes -cos(x) rather than cos(x) to get negation for free */
static const sincos_t table[2] = {
	{{1.0, -1.0, -1.0, 1.0}, 0x1.45F306DC9C883p-1, 0x1.921FB54442D18p0, 0x1p0, -0x1.ffffffd0c621cp-2, 0x1.55553e1068f19p-5, -0x1.6c087e89a359dp-10,
	 0x1.99343027bf8c3p-16, -0x1.555545995a603p-3, 0x1.1107605230bc4p-7, -0x1.994eb3774cf24p-13},
	{{1.0, -1.0, -1.0, 1.0}, 0x1.45F306DC9C883p-1, 0x1.921FB54442D18p0, -0x1p0, 0x1.ffffffd0c621cp-2, -0x1.55553e1068f19p-5, 0x1.6c087e89a359dp-10,
	 -0x1.99343027bf8c3p-16, -0x1.555545995a603p-3, 0x1.1107605230bc4p-7, -0x1.994eb3774cf24p-13}};

/* 4/PI to 192 bits, 8 new ones an entry */
static const u32 inv_pio4[24] = {0xa2, 0xa2f9, 0xa2f983, 0xa2f9836e, 0xf9836e4e, 0x836e4e44, 0x6e4e4415, 0x4e441529, 0x441529fc, 0x1529fc27, 0x29fc2757, 0xfc2757d1,
                                 0x2757d1f5, 0x57d1f534, 0xd1f534dd, 0xf534ddc0, 0x34ddc0db, 0xddc0db62, 0xc0db6295, 0xdb629599, 0x6295993c, 0x95993c43, 0x993c4390, 0x3c439041};

static inline u32 asuint(float f)
{
	union { float f; u32 i; } u = {f};
	return u.i;
}
/* The top 12 bits without the sign */
static inline u32 abstop12(float x) { return (asuint(x) >> 20) & 0x7ff; }

static inline void sincosf_poly(double x, double x2, const sincos_t *p, int n, float *sinp, float *cosp)
{
	const double x4 = x2 * x2, x3 = x2 * x, c2 = p->c3 + x2 * p->c4, s1 = p->s2 + x2 * p->s3;
	/* the two change places by the quadrant */
	float *tmp = (n & 1 ? cosp : sinp);
	cosp = (n & 1 ? sinp : cosp);
	sinp = tmp;
	const double c1 = p->c0 + x2 * p->c1, x5 = x3 * x2, x6 = x4 * x2;
	const double s = x + x3 * p->s1, c = c1 + x4 * p->c2;
	*sinp = s + x5 * s1;
	*cosp = c + x6 * c2;
}
static inline float sinf_poly(double x, double x2, const sincos_t *p, int n)
{
	if ((n & 1) == 0) {
		const double x3 = x * x2, s1 = p->s2 + x2 * p->s3, x7 = x3 * x2, s = x + x3 * p->s1;
		return s + x7 * s1;
	}
	const double x4 = x2 * x2, c2 = p->c3 + x2 * p->c4, c1 = p->c0 + x2 * p->c1, x6 = x4 * x2, c = c1 + x4 * p->c2;
	return c + x6 * c2;
}
static inline double reduce_fast(double x, const sincos_t *p, int *np)
{
	const double r = x * p->hpi_inv;
	*np = (int)__builtin_lround(r);
	return x - __builtin_round(r) * p->hpi;
}
/* `xi`: a float of 2 or more, its sign left out. A 32x96->128 bit product is its exact place in a quarter turn */
static inline double reduce_large(u32 xi, int *np)
{
	const u32 *arr = &inv_pio4[(xi >> 26) & 15];
	const int shift = (xi >> 23) & 7;
	xi = (xi & 0xffffff) | 0x800000;
	xi <<= shift;
	u64 res0 = (u64)xi * arr[0]; /* (only its low half is used) */
	const u64 res1 = (u64)xi * arr[4], res2 = (u64)xi * arr[8];
	res0 = (res2 >> 32) | (res0 << 32);
	res0 += res1;
	const u64 n = (res0 + (1ULL << 61)) >> 62;
	res0 -= n << 62;
	*np = (int)n;
	return (double)(long long)res0 * 0x1.921FB54442D18p-62;
}

#define PIO4 0x1.921FB6p-1f

/* The angle in [-PI/4, PI/4], with its sign for the polynomials, its quadrant and their table */
static inline double reduce(float y, const sincos_t **p, int *n, double *x2)
{
	double x = y;
	int q;
	if (__builtin_expect(abstop12(y) < abstop12(120.0f), 1)) {
		x = reduce_fast(x, table, n);
		q = *n;
	} else {
		x = reduce_large(asuint(y), n);
		q = *n + (int)(asuint(y) >> 31); /* the sign that was left out */
	}
	*x2 = x * x;
	*p = &table[(q & 2) != 0];
	return x * table[0].sign[q & 3];
}

float sinf(float y)
{
	const sincos_t *p = &table[0];
	double x = y, x2 = x * x;
	int n = 0;
	if (abstop12(y) < abstop12(PIO4)) {
		if (__builtin_expect(abstop12(y) < abstop12(0x1p-12f), 0))
			return y;
	} else if (__builtin_expect(abstop12(y) < 0x7f8, 1))
		x = reduce(y, &p, &n, &x2);
	else
		return y - y;
	return sinf_poly(x, x2, p, n);
}

float cosf(float y)
{
	const sincos_t *p = &table[0];
	double x = y, x2 = x * x;
	int n = 0;
	if (abstop12(y) < abstop12(PIO4)) {
		if (__builtin_expect(abstop12(y) < abstop12(0x1p-12f), 0))
			return 1.0f;
	} else if (__builtin_expect(abstop12(y) < 0x7f8, 1))
		x = reduce(y, &p, &n, &x2);
	else
		return y - y;
	return sinf_poly(x, x2, p, n ^ 1);
}

void sincosf(float y, float *sinp, float *cosp)
{
	const sincos_t *p = &table[0];
	double x = y, x2 = x * x;
	int n = 0;
	if (abstop12(y) < abstop12(PIO4)) {
		if (__builtin_expect(abstop12(y) < abstop12(0x1p-12f), 0)) {
			*sinp = y;
			*cosp = 1.0f;
			return;
		}
	} else if (__builtin_expect(abstop12(y) < 0x7f8, 1))
		x = reduce(y, &p, &n, &x2);
	else {
		*sinp = *cosp = y - y;
		return;
	}
	sincosf_poly(x, x2, p, n, sinp, cosp);
}
