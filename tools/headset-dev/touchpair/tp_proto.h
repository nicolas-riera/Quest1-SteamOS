/* tp_proto.h - Touch Plus (Quest 3) secure-pairing protocol, host side.
 *
 * Builds the two ECDH device-management (DM) requests and derives the link
 * key, exactly as reconstructed from the Quest 2/3 SyncBoss firmware
 * (docs/controllers-native.md section 10, issue #78). The transport that
 * carries these requests to the controller (the Quest 1 MCU's DM send,
 * driven over SWD) and the X25519 scalar multiplication are provided by the
 * caller; this file is the pure, host-testable protocol layer.
 *
 * Handshake:
 *   1. host X25519 keypair; send our 32-byte public key   (req_type 0, tag 0x12)
 *   2. controller replies with its 32-byte public key
 *   3. shared = X25519(our_priv, their_pub); KEK = shared[0:16] (no KDF)
 *   4. plaintext = [4-byte FICR-id header][16-byte PDK]
 *      ciphertext = AES-128-CCM(KEK, nonce, plaintext) + 4-byte MIC
 *      payload = [8-byte nonce][24-byte ciphertext]            (32 bytes)
 *   5. send payload                              (req_type 1, pkt_id 0x11 with-PDK, or 0x1d no-PDK)
 *   6. on success the 16-byte PDK is the per-device link key.
 */
#ifndef Q1_TOUCHPAIR_TP_PROTO_H
#define Q1_TOUCHPAIR_TP_PROTO_H

#include <stddef.h>
#include <stdint.h>

/* DM/SPL pkt_id values (the endpoint the controller dispatches on). The
 * on-air packet header byte 0 = (pkt_id << 1) | class_bit, class 1 =
 * read-with-reply, class 0 = command; byte 1 is DM sub-framing (the
 * controller skips it), payload from byte 2. Confirmed from the controller's
 * own SPL dispatch (FUN_0000822c) and the Quest 1 MCU packet builder
 * (FUN_00010bc8), 2026-12-30 — which fixed an earlier with/no-PDK swap. */
#define TP_TAG_PUBKEY      0x12  /* get_public_key, class 1 -> header byte 0x25 */
#define TP_TAG_PAIR_PDK    0x11  /* pair_ecdh, with per-device key, class 0 -> header 0x22 */
#define TP_TAG_PAIR_NOPDK  0x1d  /* ecdh, no per-device key, class 0 -> header 0x3a */

/* Offset of the tag byte inside the 20-byte header. The firmware versions
 * differ by one: Quest 2/3 use 0x13, the Quest 1 primitive (FUN_00012440)
 * uses 0x12. The wire-correct value for the controller is to be confirmed
 * live; both are provided so the harness can try each. */
#define TP_TAG_OFF_Q3  0x13
#define TP_TAG_OFF_Q1  0x12

/* req_type (== the DM pkt_id) for each phase. */
#define TP_REQ_PUBKEY  0
#define TP_REQ_PAIR    1

#define TP_HDR_LEN        20
#define TP_PUBKEY_LEN     32
#define TP_NONCE_LEN       8
#define TP_FICR_HDR_LEN    4
#define TP_PDK_LEN        16
#define TP_MIC_LEN         4
#define TP_PAIRINFO_LEN   32  /* 8-byte nonce + 24-byte (20 ct + 4 MIC)   */

/* Default reply timeout the firmware writes at header[0x10..0x11]. */
#define TP_TIMEOUT_MS   2000

/* Build the 20-byte request header: all zero but for the little-endian
 * timeout at [0x10..0x11] and the tag at [tag_off]. */
void tp_build_header(uint8_t hdr[TP_HDR_LEN], uint16_t timeout_ms,
                     uint8_t tag, size_t tag_off);

/* Assemble a full DM request as the firmware queues it:
 *   [req_type(1)][dev(1)][data_len(1)][20-byte header][data...]
 * Returns the total length, or 0 if it would not fit in outcap. */
size_t tp_build_request(uint8_t *out, size_t outcap,
                        uint8_t req_type, uint8_t dev,
                        uint8_t tag, size_t tag_off,
                        const uint8_t *data, size_t data_len);

/* Phase 1: the public-key request (req_type 0, tag 0x12, data = our pubkey). */
size_t tp_build_pubkey_req(uint8_t *out, size_t outcap, uint8_t dev,
                           const uint8_t our_pubkey[TP_PUBKEY_LEN], size_t tag_off);

/* Derive the 16-byte KEK from the 32-byte X25519 shared secret (the low
 * half, no KDF). */
void tp_derive_kek(uint8_t kek[16], const uint8_t shared_secret[32]);

/* Build the 32-byte pairing-info payload: [8-byte nonce][CCM(KEK, header||PDK)+MIC].
 * The CCM nonce is [5 zero bytes][the 8-byte nonce] and the AAD is a single
 * 0x00 byte: the nRF52 CCM peripheral's BLE-CCM* use (4-byte MIC, L=2, packet
 * counter and direction 0, the 8 nonce bytes as the IV), confirmed from the
 * controller's SPL (FUN_00009198 / FUN_0000904c, 2026-12-30). Returns 0. */
int tp_build_pairinfo_payload(uint8_t out[TP_PAIRINFO_LEN],
                              const uint8_t shared_secret[32],
                              const uint8_t ficr_hdr[TP_FICR_HDR_LEN],
                              const uint8_t pdk[TP_PDK_LEN],
                              const uint8_t nonce[TP_NONCE_LEN]);

/* Phase 2: the full pairing-info request (req_type 1, tag 0x1d or 0x11). */
size_t tp_build_pairinfo_req(uint8_t *out, size_t outcap, uint8_t dev,
                             const uint8_t payload[TP_PAIRINFO_LEN],
                             int with_pdk, size_t tag_off);

/* Extract the controller's 32-byte public key from a public-key reply.
 * The reply is the payload the firmware delivers after the request's header,
 * i.e. the controller public key sits at offset 0 of the data. Returns 0 on
 * success, -1 if the reply is too short. */
int tp_parse_pubkey_reply(const uint8_t *data, size_t data_len,
                          uint8_t pubkey_out[TP_PUBKEY_LEN]);

#endif /* Q1_TOUCHPAIR_TP_PROTO_H */
