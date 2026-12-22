// quest1_decode_margin.h: the room the PC leaves between the end of a picture's decoding and the moment vrlink takes it
// (2026-12-22, docs/streaming.md "A picture waited a whole period in vrlink").
//
// vrlink tells the PC when each picture's decoding ended (message 04 0f, +8), and the PC times its frames so that this comes
// 0.8 ms before vrlink takes the picture: tight, made for a decoder as steady as the Steam Frame's. Venus takes 10 to 14 ms,
// so half of the pictures missed that moment, one was then always waiting behind another, and every picture was shown a whole
// period (13.9 ms) later than it could: decoded to taken 14.7 ms, steady. Told that the decoding ends Q1_DECODE_MARGIN_US later,
// the PC sends each picture that much sooner, it is there in time, and none waits: 5.6 ms (p10 3.5, p90 7.9).
//
// No vrlink in here: test_decode_margin.c.
#pragma once
#include <stdint.h>

//! 2 ms: one picture in ten had less than 1 ms left, and some missed; 5: none did in a game; 6: only later
#define Q1_DECODE_MARGIN_US 5000u
//! A decoding that ended longer ago than this, or not yet, is not one: the message is not the one we know
#define Q1_DECODE_AGE_MAX_US 200000u

//! What to say of a decoding that ended at `said`, in a message sent at `now` (vrlink's clock, microseconds, both wrap).
//! `said` itself when it does not look like one (0: no picture yet).
static inline uint32_t q1_decode_end(uint32_t said, uint32_t now)
{
	int32_t age = (int32_t)(now - said);
	if (!said || age < 0 || age > (int32_t)Q1_DECODE_AGE_MAX_US)
		return said;
	uint32_t v = said + Q1_DECODE_MARGIN_US;
	return v ? v : 1;
}
