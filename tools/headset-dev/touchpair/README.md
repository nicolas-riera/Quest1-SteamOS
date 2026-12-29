# Touch Plus pairing — host-side crypto and protocol (issue #78)

The Quest 3 "Touch Plus" controller pairs with a **secure (ECDH) handshake** that the Quest 1's SyncBoss MCU
firmware does not implement, so the controller's pair is refused before any handshake (see
`docs/controllers-native.md` §10 for the full reverse engineering and the plan). The chosen non-flash route runs
that handshake ourselves: the crypto in software on the host, the device-management (DM) packets pushed into the
live MCU over its SWD debug port.

This directory is the **host-side, hardware-independent** half of that route — the part that can be written and
proven without the headset or the controller:

- **`aes_ccm.{c,h}`** — AES-128 (FIPS-197) and AES-128-CCM (RFC 3610), clean-room, no third-party code. CCM is what
  the nRF52 CCM peripheral computes on the controller and the MCU; we reproduce it to build the encrypted pairing
  info.
- **`x25519.{c,h}`** — X25519 (Curve25519 Diffie-Hellman, RFC 7748), clean-room, radix-2^51 field arithmetic (needs
  `__int128`: GCC/Clang, as on the headset and the Linux CI). Generates our key pair and the shared secret.
- **`tp_proto.{c,h}`** — the protocol layer: it builds the two ECDH DM requests (public-key read, then the encrypted
  pairing info) and derives the link key, byte-for-byte as reconstructed from the Quest 2/3 firmware. The SWD
  transport is provided by the caller; this file is pure logic.
- **`test_touchpair.c`** — host-runnable tests: AES and CCM against their published known-answer vectors, and the DM
  request / payload byte layout against the reverse-engineered protocol. Run by `tests/test_native.py` under
  `python3 -m pytest`.

```sh
cc -std=c11 -Wall -Wextra -o /tmp/test_touchpair test_touchpair.c && /tmp/test_touchpair
```

## What is proven here, and what is not

Proven in software (these tests): X25519, AES-128 and CCM are all correct against their RFC/FIPS known-answer
vectors (X25519 also passes a full Alice/Bob agreement); the KEK is the X25519 shared secret's low 16 bytes with no
KDF; the pairing-info payload is `[8-byte nonce][AES-CCM(KEK, [4-byte FICR id ‖ 16-byte PDK]) ‖ 4-byte MIC]`; and the
request framing is `[req_type][dev][len][20-byte header]` + data, with the tag at `header[0x13]`. The whole pairing
crypto therefore runs in self-contained, dependency-free software.

Still to confirm on hardware (not in this directory): the exact nRF CCM nonce/AAD mapping (modelled here as a
5-byte-zero packet counter + the 8-byte IV, and a single 0x00 AAD byte); whether the controller expects the tag at
`header[0x12]` (the Quest 1 primitive) or
`header[0x13]` (Quest 2/3); and the SWD transport that sends the requests and injects the derived key. The SWD side
touches the MCU's pairing path, so it only runs with the maintainer's explicit go (see `AGENTS.md` §2).
