/* tp_host.c - host-side driver glue for the Touch Plus secure pairing (issue #78).
 *
 * The live harness (SWD, or the SPI op-0x8f relay) transmits raw bytes to the
 * controller; the X25519 and AES-CCM must run on the host. This CLI does that
 * host maths so the harness only has to carry precomputed bytes:
 *
 *   tp_host genpriv
 *       -> a fresh random host private key and its public key.
 *   tp_host pub <priv32hex>
 *       -> the host public key for a given private key (what get_public_key sends).
 *   tp_host pairinfo <priv32hex> <tppub32hex> <pdk16hex> <nonce8hex> [prefix4hex]
 *       -> shared secret, KEK, the 16-byte link key to inject into the Quest 1
 *          whitelist, and the 32-byte pair_ecdh payload ([8B nonce][24B ct+MIC])
 *          to send on pkt_id 0x11 (header 0x22).
 *
 * Clean-room; uses this folder's x25519 / aes_ccm / tp_proto units.
 * Build: cc -std=c11 -O2 -o tp_host tp_host.c tp_proto.c aes_ccm.c x25519.c
 */
#include "x25519.h"
#include "aes_ccm.h"
#include "tp_proto.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int hex2bin(const char *h, uint8_t *out, size_t n) {
    if (strlen(h) != 2 * n) return -1;
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(h + 2 * i, "%2x", &v) != 1) return -1;
        out[i] = (uint8_t)v;
    }
    return 0;
}

static void phex(const char *label, const uint8_t *b, size_t n) {
    printf("%s=", label);
    for (size_t i = 0; i < n; i++) printf("%02x", b[i]);
    printf("\n");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr,
            "usage:\n"
            "  tp_host genpriv\n"
            "  tp_host pub <priv32hex>\n"
            "  tp_host pairinfo <priv32hex> <tppub32hex> <pdk16hex> <nonce8hex> [prefix4hex]\n");
        return 2;
    }

    if (!strcmp(argv[1], "genpriv")) {
        uint8_t priv[32];
        FILE *f = fopen("/dev/urandom", "rb");
        if (!f || fread(priv, 1, 32, f) != 32) { fprintf(stderr, "urandom read failed\n"); if (f) fclose(f); return 1; }
        fclose(f);
        uint8_t pub[32];
        x25519_public(pub, priv);
        phex("priv", priv, 32);
        phex("pub", pub, 32);
        return 0;
    }

    if (!strcmp(argv[1], "pub")) {
        if (argc < 3) return 2;
        uint8_t priv[32];
        if (hex2bin(argv[2], priv, 32)) { fprintf(stderr, "bad priv\n"); return 2; }
        uint8_t pub[32];
        x25519_public(pub, priv);
        phex("pub", pub, 32);
        return 0;
    }

    if (!strcmp(argv[1], "pairinfo")) {
        if (argc < 6) { fprintf(stderr, "pairinfo needs <priv32> <tppub32> <pdk16> <nonce8> [prefix4]\n"); return 2; }
        uint8_t priv[32], tppub[32], pdk[16], nonce[8], prefix[4] = {0, 0, 0, 0};
        if (hex2bin(argv[2], priv, 32) || hex2bin(argv[3], tppub, 32) ||
            hex2bin(argv[4], pdk, 16) || hex2bin(argv[5], nonce, 8)) { fprintf(stderr, "bad hex arg\n"); return 2; }
        if (argc > 6 && hex2bin(argv[6], prefix, 4)) { fprintf(stderr, "bad prefix\n"); return 2; }

        uint8_t shared[32];
        x25519(shared, priv, tppub);
        uint8_t kek[16];
        tp_derive_kek(kek, shared);
        uint8_t payload[TP_PAIRINFO_LEN];
        if (tp_build_pairinfo_payload(payload, shared, prefix, pdk, nonce) != 0) { fprintf(stderr, "ccm failed\n"); return 1; }

        uint8_t hostpub[32];
        x25519_public(hostpub, priv);
        phex("hostpub", hostpub, 32);                    /* send this in get_public_key (pkt 0x12) */
        phex("shared", shared, 32);
        phex("kek", kek, 16);
        phex("linkkey", pdk, 16);                        /* inject this into the Quest 1 whitelist */
        phex("pair_ecdh_payload", payload, TP_PAIRINFO_LEN); /* send on pkt 0x11 (header 0x22) */
        return 0;
    }

    fprintf(stderr, "unknown mode %s\n", argv[1]);
    return 2;
}
