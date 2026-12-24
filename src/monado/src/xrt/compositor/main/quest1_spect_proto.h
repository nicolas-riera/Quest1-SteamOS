// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The spectator's pictures, handed from Monado to the encoder in Steam's process without a copy.
 *
 * Monado (comp_window_mdp_spect.c) draws Remote Play's picture straight into buffers that the video encoder reads. The library in
 * Steam's client (src/v4l2shim/quest1_v4l2.c) connects as Steam sets its encoder up, says how the encoder wants a frame laid out, gets the
 * buffers and registers them with the driver as inputs beside Steam's own. SOCK_SEQPACKET, one struct spect_msg a packet.
 *
 * Each buffer belongs to one side at a time: Monado's until SPECT_PICTURE, the client's until SPECT_FREE. So no picture is written while the
 * encoder reads it, and none is made when nobody takes them.
 *
 * The same file in src/monado/src/xrt/compositor/main and in src/v4l2shim, which are built apart: tests/test_spect_proto.py compares them.
 */
#ifndef QUEST1_SPECT_PROTO_H // (a test includes both copies)
#define QUEST1_SPECT_PROTO_H

#include <stdint.h>

#define SPECT_SOCKET "/run/monado/quest1_spect"
#define SPECT_MAGIC3 0x33535051u // "QPS3"
//! The encoder has one, the next one waits, one is drawn, one is on its way back
#define SPECT_POOL 4

enum spect_msg_type
{
	//! client -> Monado, first: an NV12 frame of width x height, BT.709 full range: `stride` bytes a row, U and V from row `uv_row`,
	//! `bytes` in all
	SPECT_HELLO = 1,
	//! Monado -> client: the `count` buffers' descriptors (SCM_RIGHTS). 0: none in this shape, the connection ends
	SPECT_BUFFERS = 2,
	//! Monado -> client: buffer `index` holds a new picture, and is the client's
	SPECT_PICTURE = 3,
	//! client -> Monado: buffer `index` is Monado's again
	SPECT_FREE = 4,
};

struct spect_msg
{
	uint32_t magic, type;
	uint32_t width, height, stride, uv_row, bytes;
	uint32_t count, index;
};

#endif
