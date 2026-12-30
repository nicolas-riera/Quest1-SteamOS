/* test_touchpair.c - host-runnable tests for the Touch Plus pairing crypto
 * and packet layout (issue #78). No headset, no controller.
 *
 * Proves the software crypto against published known-answer vectors
 * (AES-128 FIPS-197, AES-128-CCM RFC 3610) and the DM request/payload byte
 * layout against the reverse-engineered firmware protocol
 * (docs/controllers-native.md section 10).
 *
 * Build (standalone): cc -std=c11 -Wall -Wextra -o test_touchpair test_touchpair.c
 * It includes the units whole, so the one translation unit is self-contained
 * (the pattern the repository's native tests use).
 */
#include "aes_ccm.c"
#include "tp_proto.c"
#include "x25519.c"
#include <stdio.h>
#include <string.h>

static int failures = 0;

static void check(int cond, const char *name) {
    printf("%s: %s\n", cond ? "PASS" : "FAIL", name);
    if (!cond) failures++;
}

static int eq(const uint8_t *a, const uint8_t *b, size_t n) {
    return memcmp(a, b, n) == 0;
}

static void unhex(uint8_t *out, const char *hex) {
    for (size_t i = 0; hex[2 * i]; i++) {
        unsigned v;
        sscanf(hex + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

static void test_aes_kat(void) {
    /* FIPS-197 Appendix B / C.1 */
    const uint8_t key[16] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,
                             0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f};
    const uint8_t pt[16]  = {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,
                             0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    const uint8_t exp[16] = {0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,
                             0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a};
    aes128_ctx ctx;
    uint8_t out[16];
    aes128_init(&ctx, key);
    aes128_encrypt_block(&ctx, pt, out);
    check(eq(out, exp, 16), "AES-128 FIPS-197 known-answer");
}

static void test_ccm_kat(void) {
    /* RFC 3610 Packet Vector #1: L=2, M=8, 8-byte AAD, 23-byte payload. */
    const uint8_t key[16] = {0xC0,0xC1,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,
                             0xC8,0xC9,0xCA,0xCB,0xCC,0xCD,0xCE,0xCF};
    const uint8_t nonce[13] = {0x00,0x00,0x00,0x03,0x02,0x01,0x00,
                               0xA0,0xA1,0xA2,0xA3,0xA4,0xA5};
    const uint8_t aad[8] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07};
    const uint8_t pt[23] = {0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F,0x10,0x11,0x12,0x13,
                            0x14,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,0x1C,0x1D,0x1E};
    const uint8_t exp_ct[23] = {0x58,0x8C,0x97,0x9A,0x61,0xC6,0x63,0xD2,0xF0,0x66,0xD0,0xC2,
                                0xC0,0xF9,0x89,0x80,0x6D,0x5F,0x6B,0x61,0xDA,0xC3,0x84};
    const uint8_t exp_mic[8] = {0x17,0xE8,0xD1,0x2C,0xFD,0xF9,0x26,0xE0};
    uint8_t ct[23], mic[8];
    int rc = aes128_ccm_encrypt(key, nonce, 13, aad, 8, pt, 23, ct, mic, 8);
    check(rc == 0, "CCM RFC 3610 #1 returns ok");
    check(eq(ct, exp_ct, 23), "CCM RFC 3610 #1 ciphertext");
    check(eq(mic, exp_mic, 8), "CCM RFC 3610 #1 MIC");
}

static void test_ccm_kat3(void) {
    /* RFC 3610 Packet Vector #3: L=2, M=8, 8-byte AAD, 25-byte payload. */
    const uint8_t key[16] = {0xC0,0xC1,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,
                             0xC8,0xC9,0xCA,0xCB,0xCC,0xCD,0xCE,0xCF};
    const uint8_t nonce[13] = {0x00,0x00,0x00,0x05,0x04,0x03,0x02,
                               0xA0,0xA1,0xA2,0xA3,0xA4,0xA5};
    const uint8_t aad[8] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07};
    const uint8_t pt[25] = {0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F,0x10,0x11,0x12,0x13,0x14,
                            0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,0x1C,0x1D,0x1E,0x1F,0x20};
    const uint8_t exp_ct[25] = {0x51,0xB1,0xE5,0xF4,0x4A,0x19,0x7D,0x1D,0xA4,0x6B,0x0F,0x8E,0x2D,
                                0x28,0x2A,0xE8,0x71,0xE8,0x38,0xBB,0x64,0xDA,0x85,0x96,0x57};
    const uint8_t exp_mic[8] = {0x4A,0xDA,0xA7,0x6F,0xBD,0x9F,0xB0,0xC5};
    uint8_t ct[25], mic[8];
    int rc = aes128_ccm_encrypt(key, nonce, 13, aad, 8, pt, 25, ct, mic, 8);
    check(rc == 0, "CCM RFC 3610 #3 returns ok");
    check(eq(ct, exp_ct, 25), "CCM RFC 3610 #3 ciphertext");
    check(eq(mic, exp_mic, 8), "CCM RFC 3610 #3 MIC");
}

static void test_pubkey_req_layout(void) {
    uint8_t pub[32];
    for (int i = 0; i < 32; i++) pub[i] = (uint8_t)(0x40 + i);
    uint8_t out[64];
    size_t n = tp_build_pubkey_req(out, sizeof out, 0x07, pub, TP_TAG_OFF_Q3);
    check(n == 3 + TP_HDR_LEN + 32, "pubkey request length = 55");
    check(out[0] == TP_REQ_PUBKEY, "pubkey request: req_type 0 (= pkt_id)");
    check(out[1] == 0x07, "pubkey request: device handle");
    check(out[2] == 32, "pubkey request: data length 32");
    /* header at out+3, all zero but timeout@0x10..0x11 and tag@0x13 */
    const uint8_t *hdr = out + 3;
    check(hdr[0x10] == (TP_TIMEOUT_MS & 0xff) && hdr[0x11] == (TP_TIMEOUT_MS >> 8),
          "pubkey request: timeout 2000 at header[0x10..0x11]");
    check(hdr[0x13] == TP_TAG_PUBKEY, "pubkey request: tag 0x12 at header[0x13] (Q3)");
    int hdr_zero = 1;
    for (int i = 0; i < TP_HDR_LEN; i++)
        if (i != 0x10 && i != 0x11 && i != 0x13 && hdr[i] != 0) hdr_zero = 0;
    check(hdr_zero, "pubkey request: header otherwise zero");
    check(eq(out + 3 + TP_HDR_LEN, pub, 32), "pubkey request: our public key follows");

    /* Q1 primitive puts the tag one byte earlier. */
    size_t n1 = tp_build_pubkey_req(out, sizeof out, 0x07, pub, TP_TAG_OFF_Q1);
    check(n1 == n && out[3 + 0x12] == TP_TAG_PUBKEY && out[3 + 0x13] == 0,
          "pubkey request: Q1 tag offset 0x12");
}

static void test_pairinfo_payload(void) {
    uint8_t shared[32], ficr[4], pdk[16], nonce[8];
    for (int i = 0; i < 32; i++) shared[i] = (uint8_t)(0x10 + i);
    for (int i = 0; i < 4; i++)  ficr[i]  = (uint8_t)(0xA0 + i);
    for (int i = 0; i < 16; i++) pdk[i]   = (uint8_t)(0xB0 + i);
    for (int i = 0; i < 8; i++)  nonce[i] = (uint8_t)(0xC0 + i);

    /* KEK = shared[0:16], no KDF. */
    uint8_t kek[16];
    tp_derive_kek(kek, shared);
    check(eq(kek, shared, 16), "KEK = shared_secret[0:16] (no KDF)");

    uint8_t payload[TP_PAIRINFO_LEN];
    int rc = tp_build_pairinfo_payload(payload, shared, ficr, pdk, nonce);
    check(rc == 0, "pairing-info payload builds");
    check(eq(payload, nonce, 8), "pairing-info payload: 8-byte nonce first");

    /* Independently recompute the CCM with the documented params and compare,
     * confirming the glue wires key/nonce/AAD/plaintext correctly. */
    uint8_t ccm_nonce[13] = {0,0,0,0,0, 0xC0,0xC1,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7};
    uint8_t aad = 0x00;
    uint8_t pt[20], ct[20], mic[4];
    memcpy(pt, ficr, 4);
    memcpy(pt + 4, pdk, 16);
    aes128_ccm_encrypt(kek, ccm_nonce, 13, &aad, 1, pt, 20, ct, mic, 4);
    check(eq(payload + 8, ct, 20), "pairing-info payload: ciphertext matches CCM(KEK,...)");
    check(eq(payload + 8 + 20, mic, 4), "pairing-info payload: 4-byte MIC trails");

    /* The full request wraps the 32-byte payload. */
    uint8_t out[64];
    size_t n = tp_build_pairinfo_req(out, sizeof out, 0x07, payload, 1, TP_TAG_OFF_Q3);
    check(n == 3 + TP_HDR_LEN + TP_PAIRINFO_LEN, "pairing-info request length = 55");
    check(out[0] == TP_REQ_PAIR, "pairing-info request: req_type 1 (= pkt_id)");
    check(out[2] == TP_PAIRINFO_LEN, "pairing-info request: data length 32");
    check(out[3 + 0x13] == TP_TAG_PAIR_PDK, "pairing-info request: pkt_id 0x11 (with PDK)");

    size_t n0 = tp_build_pairinfo_req(out, sizeof out, 0x07, payload, 0, TP_TAG_OFF_Q3);
    check(n0 == n && out[3 + 0x13] == TP_TAG_PAIR_NOPDK,
          "pairing-info request: pkt_id 0x1d (no PDK)");
}

static void test_parse_reply(void) {
    uint8_t data[40];
    for (int i = 0; i < 40; i++) data[i] = (uint8_t)(0x50 + i);
    uint8_t pub[32];
    check(tp_parse_pubkey_reply(data, 40, pub) == 0 && eq(pub, data, 32),
          "parse pubkey reply: 32 bytes from offset 0");
    check(tp_parse_pubkey_reply(data, 16, pub) == -1,
          "parse pubkey reply: short reply rejected");
}

static void test_x25519(void) {
    uint8_t scalar[32], u[32], exp[32], out[32];
    /* RFC 7748 section 5.2, first test vector */
    unhex(scalar, "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4");
    unhex(u,      "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c");
    unhex(exp,    "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
    x25519(out, scalar, u);
    check(eq(out, exp, 32), "X25519 RFC 7748 5.2 known-answer");

    /* RFC 7748 section 6.1: a full Diffie-Hellman exchange */
    uint8_t a_priv[32], a_pub[32], b_priv[32], b_pub[32];
    uint8_t exp_a_pub[32], exp_b_pub[32], exp_k[32], k1[32], k2[32];
    unhex(a_priv,     "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    unhex(exp_a_pub,  "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
    unhex(b_priv,     "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    unhex(exp_b_pub,  "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
    unhex(exp_k,      "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
    x25519_public(a_pub, a_priv);
    x25519_public(b_pub, b_priv);
    check(eq(a_pub, exp_a_pub, 32), "X25519 RFC 7748 6.1 Alice public key from base");
    check(eq(b_pub, exp_b_pub, 32), "X25519 RFC 7748 6.1 Bob public key from base");
    x25519(k1, a_priv, b_pub);
    x25519(k2, b_priv, a_pub);
    check(eq(k1, exp_k, 32) && eq(k2, exp_k, 32),
          "X25519 RFC 7748 6.1 both sides derive the same shared secret");
}

int main(void) {
    test_aes_kat();
    test_ccm_kat();
    test_ccm_kat3();
    test_x25519();
    test_pubkey_req_layout();
    test_pairinfo_payload();
    test_parse_reply();
    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "OK",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
