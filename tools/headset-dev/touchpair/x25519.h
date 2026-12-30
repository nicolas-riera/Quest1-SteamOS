/* x25519.h - X25519 (Curve25519 Diffie-Hellman, RFC 7748).
 *
 * Part of the Touch Plus pairing work (issue #78). The secure-pairing
 * handshake exchanges X25519 public keys and derives a shared secret; this
 * is the host-side primitive. Clean-room from RFC 7748, radix-2^51 field
 * arithmetic (needs a compiler with __int128: GCC/Clang, as on the headset
 * and the Linux CI). Validated by the RFC 7748 test vectors in
 * test_touchpair.c.
 */
#ifndef Q1_TOUCHPAIR_X25519_H
#define Q1_TOUCHPAIR_X25519_H

#include <stdint.h>

/* The canonical base point u = 9. */
extern const uint8_t x25519_basepoint[32];

/* out = X25519(scalar, point). The scalar is clamped per RFC 7748.
 * out may alias neither scalar nor point. */
void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);

/* Convenience: public key = X25519(private_key, basepoint). */
void x25519_public(uint8_t public_key[32], const uint8_t private_key[32]);

#endif /* Q1_TOUCHPAIR_X25519_H */
