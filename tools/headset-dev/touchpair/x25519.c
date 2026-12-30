/* x25519.c - see x25519.h. Clean-room X25519 (RFC 7748), radix-2^51 field
 * arithmetic over GF(2^255-19), constant-time Montgomery ladder. */
#include "x25519.h"
#include <string.h>

typedef uint64_t fe[5];
#define MASK 0x7ffffffffffffULL /* 2^51 - 1 */

const uint8_t x25519_basepoint[32] = {9};

static uint64_t load64(const uint8_t *p) {
    uint64_t r = 0;
    for (int i = 0; i < 8; i++) r |= (uint64_t)p[i] << (8 * i);
    return r;
}

static void fe_0(fe h) { for (int i = 0; i < 5; i++) h[i] = 0; }
static void fe_1(fe h) { h[0] = 1; for (int i = 1; i < 5; i++) h[i] = 0; }
static void fe_copy(fe h, const fe f) { for (int i = 0; i < 5; i++) h[i] = f[i]; }

static void fe_frombytes(fe h, const uint8_t s[32]) {
    uint64_t t0 = load64(s), t1 = load64(s + 8), t2 = load64(s + 16), t3 = load64(s + 24);
    h[0] = t0 & MASK;
    h[1] = ((t0 >> 51) | (t1 << 13)) & MASK;
    h[2] = ((t1 >> 38) | (t2 << 26)) & MASK;
    h[3] = ((t2 >> 25) | (t3 << 39)) & MASK;
    h[4] = (t3 >> 12) & MASK; /* bit 255 dropped, as RFC 7748 requires */
}

static void fe_tobytes(uint8_t s[32], const fe h_in) {
    fe h; fe_copy(h, h_in);
    /* final reduction mod p */
    uint64_t q = (h[0] + 19) >> 51;
    q = (h[1] + q) >> 51; q = (h[2] + q) >> 51; q = (h[3] + q) >> 51; q = (h[4] + q) >> 51;
    h[0] += 19 * q;
    uint64_t c;
    c = h[0] >> 51; h[0] &= MASK; h[1] += c;
    c = h[1] >> 51; h[1] &= MASK; h[2] += c;
    c = h[2] >> 51; h[2] &= MASK; h[3] += c;
    c = h[3] >> 51; h[3] &= MASK; h[4] += c;
    h[4] &= MASK;
    uint64_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4];
    s[0]  = (uint8_t)h0;        s[1]  = (uint8_t)(h0 >> 8);  s[2]  = (uint8_t)(h0 >> 16);
    s[3]  = (uint8_t)(h0 >> 24); s[4] = (uint8_t)(h0 >> 32); s[5]  = (uint8_t)(h0 >> 40);
    s[6]  = (uint8_t)((h0 >> 48) | (h1 << 3));
    s[7]  = (uint8_t)(h1 >> 5);  s[8]  = (uint8_t)(h1 >> 13); s[9]  = (uint8_t)(h1 >> 21);
    s[10] = (uint8_t)(h1 >> 29); s[11] = (uint8_t)(h1 >> 37);
    s[12] = (uint8_t)((h1 >> 45) | (h2 << 6));
    s[13] = (uint8_t)(h2 >> 2);  s[14] = (uint8_t)(h2 >> 10); s[15] = (uint8_t)(h2 >> 18);
    s[16] = (uint8_t)(h2 >> 26); s[17] = (uint8_t)(h2 >> 34); s[18] = (uint8_t)(h2 >> 42);
    s[19] = (uint8_t)((h2 >> 50) | (h3 << 1));
    s[20] = (uint8_t)(h3 >> 7);  s[21] = (uint8_t)(h3 >> 15); s[22] = (uint8_t)(h3 >> 23);
    s[23] = (uint8_t)(h3 >> 31); s[24] = (uint8_t)(h3 >> 39);
    s[25] = (uint8_t)((h3 >> 47) | (h4 << 4));
    s[26] = (uint8_t)(h4 >> 4);  s[27] = (uint8_t)(h4 >> 12); s[28] = (uint8_t)(h4 >> 20);
    s[29] = (uint8_t)(h4 >> 28); s[30] = (uint8_t)(h4 >> 36); s[31] = (uint8_t)(h4 >> 44);
}

static void fe_add(fe h, const fe f, const fe g) {
    for (int i = 0; i < 5; i++) h[i] = f[i] + g[i];
}

static void fe_sub(fe h, const fe f, const fe g) {
    /* add 2p so the result stays non-negative */
    h[0] = f[0] + 0xfffffffffffdaULL - g[0];
    h[1] = f[1] + 0xffffffffffffeULL - g[1];
    h[2] = f[2] + 0xffffffffffffeULL - g[2];
    h[3] = f[3] + 0xffffffffffffeULL - g[3];
    h[4] = f[4] + 0xffffffffffffeULL - g[4];
}

static void fe_mul(fe h, const fe f, const fe g) {
    uint64_t f0 = f[0], f1 = f[1], f2 = f[2], f3 = f[3], f4 = f[4];
    uint64_t g0 = g[0], g1 = g[1], g2 = g[2], g3 = g[3], g4 = g[4];
    uint64_t g1_19 = 19 * g1, g2_19 = 19 * g2, g3_19 = 19 * g3, g4_19 = 19 * g4;
    __uint128_t r0 = (__uint128_t)f0 * g0 + (__uint128_t)f1 * g4_19 + (__uint128_t)f2 * g3_19 + (__uint128_t)f3 * g2_19 + (__uint128_t)f4 * g1_19;
    __uint128_t r1 = (__uint128_t)f0 * g1 + (__uint128_t)f1 * g0    + (__uint128_t)f2 * g4_19 + (__uint128_t)f3 * g3_19 + (__uint128_t)f4 * g2_19;
    __uint128_t r2 = (__uint128_t)f0 * g2 + (__uint128_t)f1 * g1    + (__uint128_t)f2 * g0    + (__uint128_t)f3 * g4_19 + (__uint128_t)f4 * g3_19;
    __uint128_t r3 = (__uint128_t)f0 * g3 + (__uint128_t)f1 * g2    + (__uint128_t)f2 * g1    + (__uint128_t)f3 * g0    + (__uint128_t)f4 * g4_19;
    __uint128_t r4 = (__uint128_t)f0 * g4 + (__uint128_t)f1 * g3    + (__uint128_t)f2 * g2    + (__uint128_t)f3 * g1    + (__uint128_t)f4 * g0;
    uint64_t c, h0, h1, h2, h3, h4;
    c = (uint64_t)(r0 >> 51); h0 = (uint64_t)r0 & MASK; r1 += c;
    c = (uint64_t)(r1 >> 51); h1 = (uint64_t)r1 & MASK; r2 += c;
    c = (uint64_t)(r2 >> 51); h2 = (uint64_t)r2 & MASK; r3 += c;
    c = (uint64_t)(r3 >> 51); h3 = (uint64_t)r3 & MASK; r4 += c;
    c = (uint64_t)(r4 >> 51); h4 = (uint64_t)r4 & MASK; h0 += 19 * c;
    c = h0 >> 51; h0 &= MASK; h1 += c;
    h[0] = h0; h[1] = h1; h[2] = h2; h[3] = h3; h[4] = h4;
}

static void fe_sq(fe h, const fe f) { fe_mul(h, f, f); }

static void fe_mul121666(fe h, const fe f) {
    __uint128_t r0 = (__uint128_t)f[0] * 121666, r1 = (__uint128_t)f[1] * 121666,
                r2 = (__uint128_t)f[2] * 121666, r3 = (__uint128_t)f[3] * 121666,
                r4 = (__uint128_t)f[4] * 121666;
    uint64_t c, h0, h1, h2, h3, h4;
    c = (uint64_t)(r0 >> 51); h0 = (uint64_t)r0 & MASK; r1 += c;
    c = (uint64_t)(r1 >> 51); h1 = (uint64_t)r1 & MASK; r2 += c;
    c = (uint64_t)(r2 >> 51); h2 = (uint64_t)r2 & MASK; r3 += c;
    c = (uint64_t)(r3 >> 51); h3 = (uint64_t)r3 & MASK; r4 += c;
    c = (uint64_t)(r4 >> 51); h4 = (uint64_t)r4 & MASK; h0 += 19 * c;
    c = h0 >> 51; h0 &= MASK; h1 += c;
    h[0] = h0; h[1] = h1; h[2] = h2; h[3] = h3; h[4] = h4;
}

static void fe_cswap(uint64_t swap, fe a, fe b) {
    uint64_t mask = 0 - swap;
    for (int i = 0; i < 5; i++) {
        uint64_t t = mask & (a[i] ^ b[i]);
        a[i] ^= t;
        b[i] ^= t;
    }
}

static void fe_invert(fe out, const fe z) {
    fe z2, z9, z11, z2_5_0, z2_10_0, z2_20_0, z2_50_0, z2_100_0, t;
    int i;
    fe_sq(z2, z);                                   /* 2 */
    fe_sq(t, z2); fe_sq(t, t);                      /* 8 */
    fe_mul(z9, t, z);                               /* 9 */
    fe_mul(z11, z9, z2);                            /* 11 */
    fe_sq(t, z11);                                  /* 22 */
    fe_mul(z2_5_0, t, z9);                          /* 2^5 - 1 */
    fe_sq(t, z2_5_0); for (i = 1; i < 5; i++) fe_sq(t, t); fe_mul(z2_10_0, t, z2_5_0);
    fe_sq(t, z2_10_0); for (i = 1; i < 10; i++) fe_sq(t, t); fe_mul(z2_20_0, t, z2_10_0);
    fe_sq(t, z2_20_0); for (i = 1; i < 20; i++) fe_sq(t, t); fe_mul(t, t, z2_20_0);
    fe_sq(t, t); for (i = 1; i < 10; i++) fe_sq(t, t); fe_mul(z2_50_0, t, z2_10_0);
    fe_sq(t, z2_50_0); for (i = 1; i < 50; i++) fe_sq(t, t); fe_mul(z2_100_0, t, z2_50_0);
    fe_sq(t, z2_100_0); for (i = 1; i < 100; i++) fe_sq(t, t); fe_mul(t, t, z2_100_0);
    fe_sq(t, t); for (i = 1; i < 50; i++) fe_sq(t, t); fe_mul(t, t, z2_50_0);
    fe_sq(t, t); for (i = 1; i < 5; i++) fe_sq(t, t); fe_mul(out, t, z11);
}

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]) {
    uint8_t e[32];
    memcpy(e, scalar, 32);
    e[0] &= 248;
    e[31] &= 127;
    e[31] |= 64;

    fe x1, x2, z2, x3, z3, t0, t1;
    fe_frombytes(x1, point);
    fe_1(x2); fe_0(z2); fe_copy(x3, x1); fe_1(z3);

    uint64_t swap = 0;
    for (int pos = 254; pos >= 0; pos--) {
        uint64_t b = (e[pos / 8] >> (pos & 7)) & 1;
        swap ^= b;
        fe_cswap(swap, x2, x3);
        fe_cswap(swap, z2, z3);
        swap = b;

        fe_sub(t0, x3, z3);
        fe_sub(t1, x2, z2);
        fe_add(x2, x2, z2);
        fe_add(z2, x3, z3);
        fe_mul(z3, t0, x2);
        fe_mul(z2, z2, t1);
        fe_sq(t0, t1);
        fe_sq(t1, x2);
        fe_add(x3, z3, z2);
        fe_sub(z2, z3, z2);
        fe_mul(x2, t1, t0);
        fe_sub(t1, t1, t0);
        fe_sq(z2, z2);
        fe_mul121666(z3, t1);
        fe_sq(x3, x3);
        fe_add(t0, t0, z3);
        fe_mul(z3, x1, z2);
        fe_mul(z2, t1, t0);
    }
    fe_cswap(swap, x2, x3);
    fe_cswap(swap, z2, z3);

    fe_invert(z2, z2);
    fe_mul(x2, x2, z2);
    fe_tobytes(out, x2);
}

void x25519_public(uint8_t public_key[32], const uint8_t private_key[32]) {
    x25519(public_key, private_key, x25519_basepoint);
}
