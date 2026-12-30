/* aes_ccm.c - see aes_ccm.h. Clean-room AES-128 (FIPS-197) + CCM (RFC 3610). */
#include "aes_ccm.h"
#include <string.h>

/* ---- AES-128 ---------------------------------------------------------- */

static const uint8_t SBOX[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t RCON[11] = {
    0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36
};

static uint8_t xtime(uint8_t x) {
    return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b));
}

void aes128_init(aes128_ctx *ctx, const uint8_t key[16]) {
    uint8_t *rk = ctx->round_key;
    memcpy(rk, key, 16);
    for (int i = 1; i <= 10; i++) {
        uint8_t *prev = rk + (i - 1) * 16;
        uint8_t *cur = rk + i * 16;
        uint8_t t[4];
        t[0] = SBOX[prev[13]] ^ RCON[i];
        t[1] = SBOX[prev[14]];
        t[2] = SBOX[prev[15]];
        t[3] = SBOX[prev[12]];
        for (int j = 0; j < 4; j++) cur[j] = prev[j] ^ t[j];
        for (int j = 4; j < 16; j++) cur[j] = prev[j] ^ cur[j - 4];
    }
}

void aes128_encrypt_block(const aes128_ctx *ctx, const uint8_t in[16], uint8_t out[16]) {
    const uint8_t *rk = ctx->round_key;
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];

    for (int round = 1; round <= 10; round++) {
        /* SubBytes */
        for (int i = 0; i < 16; i++) s[i] = SBOX[s[i]];
        /* ShiftRows (state is column-major: byte r + 4c) */
        uint8_t t;
        t = s[1];  s[1] = s[5];  s[5] = s[9];  s[9] = s[13]; s[13] = t;
        t = s[2];  s[2] = s[10]; s[10] = t;    t = s[6];     s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
        /* MixColumns (skip on last round) */
        if (round != 10) {
            for (int c = 0; c < 4; c++) {
                uint8_t *col = s + 4 * c;
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                uint8_t all = a0 ^ a1 ^ a2 ^ a3;
                col[0] ^= all ^ xtime(a0 ^ a1);
                col[1] ^= all ^ xtime(a1 ^ a2);
                col[2] ^= all ^ xtime(a2 ^ a3);
                col[3] ^= all ^ xtime(a3 ^ a0);
            }
        }
        /* AddRoundKey */
        const uint8_t *k = rk + round * 16;
        for (int i = 0; i < 16; i++) s[i] ^= k[i];
    }
    memcpy(out, s, 16);
}

/* ---- CCM (RFC 3610) --------------------------------------------------- */

int aes128_ccm_encrypt(const uint8_t key[16],
                       const uint8_t *nonce, size_t nonce_len,
                       const uint8_t *aad, size_t aad_len,
                       const uint8_t *pt, size_t pt_len,
                       uint8_t *ct_out, uint8_t *mic_out, size_t mic_len) {
    if (nonce_len < 7 || nonce_len > 13) return -1;
    if (mic_len < 4 || mic_len > 16 || (mic_len & 1)) return -1;
    size_t L = 15 - nonce_len;
    /* message length must fit in L bytes */
    if (L < 8) {
        uint64_t max = (L >= 8) ? ~0ull : ((uint64_t)1 << (8 * L));
        if ((uint64_t)pt_len >= max) return -1;
    }
    if (aad_len > 0xfeffu) return -1; /* only the 2-byte AAD-length encoding is implemented */

    aes128_ctx ctx;
    aes128_init(&ctx, key);

    uint8_t block[16], x[16], s0[16], a[16];

    /* B0: flags || nonce || l(m) */
    uint8_t flags = (uint8_t)((aad_len ? 0x40 : 0x00) | (((mic_len - 2) / 2) << 3) | (L - 1));
    block[0] = flags;
    memcpy(block + 1, nonce, nonce_len);
    for (size_t i = 0; i < L; i++)
        block[15 - i] = (uint8_t)((pt_len >> (8 * i)) & 0xff);

    /* X_1 = E(B0) */
    aes128_encrypt_block(&ctx, block, x);

    /* AAD blocks: 2-byte length prefix, then aad, zero-padded to 16 */
    if (aad_len > 0) {
        uint8_t ab[16];
        size_t pos = 0;
        memset(ab, 0, sizeof ab);
        ab[0] = (uint8_t)((aad_len >> 8) & 0xff);
        ab[1] = (uint8_t)(aad_len & 0xff);
        size_t n = aad_len < 14 ? aad_len : 14;
        memcpy(ab + 2, aad, n);
        for (int i = 0; i < 16; i++) x[i] ^= ab[i];
        aes128_encrypt_block(&ctx, x, x);
        pos = n;
        while (pos < aad_len) {
            memset(ab, 0, sizeof ab);
            n = (aad_len - pos) < 16 ? (aad_len - pos) : 16;
            memcpy(ab, aad + pos, n);
            for (int i = 0; i < 16; i++) x[i] ^= ab[i];
            aes128_encrypt_block(&ctx, x, x);
            pos += n;
        }
    }

    /* Message blocks into the CBC-MAC */
    {
        size_t pos = 0;
        while (pos < pt_len) {
            memset(block, 0, sizeof block);
            size_t n = (pt_len - pos) < 16 ? (pt_len - pos) : 16;
            memcpy(block, pt + pos, n);
            for (int i = 0; i < 16; i++) x[i] ^= block[i];
            aes128_encrypt_block(&ctx, x, x);
            pos += n;
        }
    }
    /* T = first mic_len bytes of X */

    /* CTR encryption. A_i: flags(L-1) || nonce || counter(L bytes) */
    uint8_t ctr_flags = (uint8_t)(L - 1);
    a[0] = ctr_flags;
    memcpy(a + 1, nonce, nonce_len);
    /* A_0 for the MIC */
    memset(a + 1 + nonce_len, 0, L);
    aes128_encrypt_block(&ctx, a, s0);
    for (size_t i = 0; i < mic_len; i++) mic_out[i] = x[i] ^ s0[i];

    /* A_1.. for the payload */
    uint8_t s[16];
    size_t pos = 0;
    uint64_t counter = 1;
    while (pos < pt_len) {
        for (size_t i = 0; i < L; i++)
            a[15 - i] = (uint8_t)((counter >> (8 * i)) & 0xff);
        aes128_encrypt_block(&ctx, a, s);
        size_t n = (pt_len - pos) < 16 ? (pt_len - pos) : 16;
        for (size_t i = 0; i < n; i++) ct_out[pos + i] = pt[pos + i] ^ s[i];
        pos += n;
        counter++;
    }
    return 0;
}
