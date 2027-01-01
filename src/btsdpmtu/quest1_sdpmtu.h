// quest1_sdpmtu: bluetoothd's SDP client channels with a large receive MTU (docs/bluetooth.md, "SDP and the WMR
// controllers"), its HID output reports dropped when the link is behind ("A controller lost while the headset looks
// for others"), and its answers to a controller's feature reports with their whole number ("A Steam Controller that
// stopped").
#pragma once

#include <stdint.h>
#include <string.h>
#ifndef _WIN32
#include <sys/uio.h>
#endif

#define Q1_AF_BLUETOOTH 31
#define Q1_BTPROTO_L2CAP 0
#define Q1_SDP_PSM 1
#define Q1_SDP_IMTU 65535 // what BlueZ's own SDP_LARGE_MTU flag asks for (lib/sdp.c)

//! True for a connect() of an L2CAP socket to the SDP PSM: family AF_BLUETOOTH and l2_psm 1 (little endian) in
//! struct sockaddr_l2 { sa_family_t l2_family; unsigned short l2_psm; bdaddr_t l2_bdaddr; ... }.
static inline int q1_is_sdp_connect(const void *addr, unsigned len, int protocol)
{
	if (!addr || len < 4 || protocol != Q1_BTPROTO_L2CAP)
		return 0;
	uint16_t family, psm;
	memcpy(&family, addr, 2);
	const uint8_t *p = (const uint8_t *)addr + 2;
	psm = (uint16_t)(p[0] | p[1] << 8);
	return family == Q1_AF_BLUETOOTH && psm == Q1_SDP_PSM;
}

//! struct l2cap_options { u16 omtu, imtu, flush_to; u8 mode, fcs, max_tx; u16 txwin_size }: imtu raised, never
//! lowered; returns 1 when it changed.
static inline int q1_raise_imtu(uint8_t opts[12], uint16_t want)
{
	uint16_t imtu = (uint16_t)(opts[2] | opts[3] << 8);
	if (imtu >= want)
		return 0;
	opts[2] = (uint8_t)want;
	opts[3] = (uint8_t)(want >> 8);
	return 1;
}

// struct uhid_event (linux/uhid.h), packed: the type, then in these four first the request's number
#define Q1_UHID_GET_REPORT 9
#define Q1_UHID_GET_REPORT_REPLY 10
#define Q1_UHID_SET_REPORT 13
#define Q1_UHID_SET_REPORT_REPLY 14

//! The kernel asks a HID device for a feature report, or to set one: 1, and the request's number
static inline int q1_uhid_asked(const void *event, uint32_t *number)
{
	uint32_t head[2];
	memcpy(head, event, sizeof(head));
	if (head[0] != Q1_UHID_GET_REPORT && head[0] != Q1_UHID_SET_REPORT)
		return 0;
	*number = head[1];
	return 1;
}

//! An answer with only the low 8 bits of the number that was asked: 1. Not so since BlueZ 5.85.
static inline int q1_uhid_cut(const void *event, uint32_t asked)
{
	uint32_t head[2];
	memcpy(head, event, sizeof(head));
	return (head[0] == Q1_UHID_GET_REPORT_REPLY || head[0] == Q1_UHID_SET_REPORT_REPLY) && head[1] != asked &&
	       head[1] == (asked & 0xff);
}

#ifndef _WIN32
//! An output report on a HID device's interrupt channel, as BlueZ writes it (profiles/input/device.c,
//! hidp_send_message): the header alone in the first part, DATA | OUTPUT.
static inline int q1_is_hid_output(const struct iovec *iov, int parts)
{
	return parts == 2 && iov[0].iov_len == 1 && *(const uint8_t *)iov[0].iov_base == 0xa2;
}
#endif
