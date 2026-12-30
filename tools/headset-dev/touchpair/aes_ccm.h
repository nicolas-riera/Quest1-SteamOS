/* aes_ccm.h - AES-128 block cipher and RFC 3610 CCM (encrypt + MIC).
 *
 * Part of the Touch Plus (Quest 3) pairing work on the Quest 1 (issue #78).
 * The Quest 2/3 SyncBoss MCU encrypts the secure-pairing payload with the
 * nRF52 CCM peripheral (AES-128-CCM). To run that pairing from the host we
 * must reproduce the same CCM output in software; this is that primitive.
 *
 * Clean-room: AES-128 from FIPS-197, CCM from RFC 3610. No third-party code.
 * Validated by the published test vectors in test_touchpair.c.
 */
#ifndef Q1_TOUCHPAIR_AES_CCM_H
#define Q1_TOUCHPAIR_AES_CCM_H

#include <stddef.h>
#include <stdint.h>

/* AES-128 single-block encryption (the only AES direction CCM needs). */
typedef struct {
    uint8_t round_key[176]; /* 11 round keys of 16 bytes */
} aes128_ctx;

void aes128_init(aes128_ctx *ctx, const uint8_t key[16]);
void aes128_encrypt_block(const aes128_ctx *ctx, const uint8_t in[16], uint8_t out[16]);

/* AES-128-CCM authenticated encryption (RFC 3610).
 *
 *   key       16-byte AES key
 *   nonce     CCM nonce, nonce_len bytes; CCM requires 7 <= nonce_len <= 13,
 *             and the length field L = 15 - nonce_len
 *   aad       additional authenticated data (may be NULL if aad_len == 0)
 *   pt        plaintext, pt_len bytes
 *   ct_out    ciphertext out, pt_len bytes (may alias pt)
 *   mic_out   authentication tag out, mic_len bytes
 *   mic_len   tag length in bytes; one of 4,6,8,10,12,14,16
 *
 * Returns 0 on success, -1 on a bad parameter.
 */
int aes128_ccm_encrypt(const uint8_t key[16],
                       const uint8_t *nonce, size_t nonce_len,
                       const uint8_t *aad, size_t aad_len,
                       const uint8_t *pt, size_t pt_len,
                       uint8_t *ct_out, uint8_t *mic_out, size_t mic_len);

#endif /* Q1_TOUCHPAIR_AES_CCM_H */
