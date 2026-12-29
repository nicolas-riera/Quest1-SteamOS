/* tp_proto.c - see tp_proto.h. */
#include "tp_proto.h"
#include "aes_ccm.h"
#include <string.h>

void tp_build_header(uint8_t hdr[TP_HDR_LEN], uint16_t timeout_ms,
                     uint8_t tag, size_t tag_off) {
    memset(hdr, 0, TP_HDR_LEN);
    hdr[0x10] = (uint8_t)(timeout_ms & 0xff);
    hdr[0x11] = (uint8_t)((timeout_ms >> 8) & 0xff);
    if (tag_off < TP_HDR_LEN) hdr[tag_off] = tag;
}

size_t tp_build_request(uint8_t *out, size_t outcap,
                        uint8_t req_type, uint8_t dev,
                        uint8_t tag, size_t tag_off,
                        const uint8_t *data, size_t data_len) {
    size_t total = 3 + TP_HDR_LEN + data_len;
    if (data_len > 0xfa || total > outcap) return 0;
    out[0] = req_type;
    out[1] = dev;
    out[2] = (uint8_t)data_len;
    tp_build_header(out + 3, TP_TIMEOUT_MS, tag, tag_off);
    if (data_len) memcpy(out + 3 + TP_HDR_LEN, data, data_len);
    return total;
}

size_t tp_build_pubkey_req(uint8_t *out, size_t outcap, uint8_t dev,
                           const uint8_t our_pubkey[TP_PUBKEY_LEN], size_t tag_off) {
    return tp_build_request(out, outcap, TP_REQ_PUBKEY, dev,
                            TP_TAG_PUBKEY, tag_off, our_pubkey, TP_PUBKEY_LEN);
}

void tp_derive_kek(uint8_t kek[16], const uint8_t shared_secret[32]) {
    memcpy(kek, shared_secret, 16);
}

int tp_build_pairinfo_payload(uint8_t out[TP_PAIRINFO_LEN],
                              const uint8_t shared_secret[32],
                              const uint8_t ficr_hdr[TP_FICR_HDR_LEN],
                              const uint8_t pdk[TP_PDK_LEN],
                              const uint8_t nonce[TP_NONCE_LEN]) {
    uint8_t kek[16];
    uint8_t plaintext[TP_FICR_HDR_LEN + TP_PDK_LEN]; /* 20 bytes */
    uint8_t ccm_nonce[13];
    uint8_t aad = 0x00;

    tp_derive_kek(kek, shared_secret);
    memcpy(plaintext, ficr_hdr, TP_FICR_HDR_LEN);
    memcpy(plaintext + TP_FICR_HDR_LEN, pdk, TP_PDK_LEN);

    /* nRF CCM data structure: packet counter (5 bytes, zero here) then the
     * 8-byte IV. */
    memset(ccm_nonce, 0, 5);
    memcpy(ccm_nonce + 5, nonce, TP_NONCE_LEN);

    /* payload = [nonce][ciphertext || MIC] */
    memcpy(out, nonce, TP_NONCE_LEN);
    return aes128_ccm_encrypt(kek, ccm_nonce, sizeof ccm_nonce,
                              &aad, 1,
                              plaintext, sizeof plaintext,
                              out + TP_NONCE_LEN,                 /* ciphertext */
                              out + TP_NONCE_LEN + sizeof plaintext, /* MIC */
                              TP_MIC_LEN);
}

size_t tp_build_pairinfo_req(uint8_t *out, size_t outcap, uint8_t dev,
                             const uint8_t payload[TP_PAIRINFO_LEN],
                             int with_pdk, size_t tag_off) {
    uint8_t tag = with_pdk ? TP_TAG_PAIR_PDK : TP_TAG_PAIR_NOPDK;
    return tp_build_request(out, outcap, TP_REQ_PAIR, dev,
                            tag, tag_off, payload, TP_PAIRINFO_LEN);
}

int tp_parse_pubkey_reply(const uint8_t *data, size_t data_len,
                          uint8_t pubkey_out[TP_PUBKEY_LEN]) {
    if (data_len < TP_PUBKEY_LEN) return -1;
    memcpy(pubkey_out, data, TP_PUBKEY_LEN);
    return 0;
}
