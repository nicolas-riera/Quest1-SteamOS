// What the VA-API driver reads and writes of a VP9 frame (quest1_drv_video.c). Tested off the headset: test_vp9.c.
//
// VA-API gives each VP9 frame whole, its header included, so venus gets it as it came. The one difficulty is a frame
// that is not shown (show_frame 0, the encoder's future reference): venus decodes it and gives nothing back, but the
// program wants it in the surface it named, because it shows that surface itself when the stream says "show the existing
// frame", without asking the driver. So the driver asks venus at once, with a one-byte frame of its own:
// show_existing_frame for a slot that the hidden frame has just been stored in. Such a frame changes no reference.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline uint32_t q1vp9_bits(const uint8_t *p, size_t len, uint32_t *at, int n)
{
	uint32_t v = 0;
	for (; n > 0; n--, (*at)++)
		v = v << 1 | (*at / 8 < len ? (p[*at / 8] >> (7 - *at % 8)) & 1u : 0);
	return v;
}

//! show_frame and refresh_frame_flags of a profile 0 frame; false if it is none (or a show_existing_frame).
static inline bool q1vp9_header(const uint8_t *p, size_t len, bool *shown, uint8_t *refresh)
{
	uint32_t at = 0;
	if (len < 3 || q1vp9_bits(p, len, &at, 2) != 2 || q1vp9_bits(p, len, &at, 2) != 0 || q1vp9_bits(p, len, &at, 1))
		return false;
	bool inter = q1vp9_bits(p, len, &at, 1);
	*shown = q1vp9_bits(p, len, &at, 1);
	bool resilient = q1vp9_bits(p, len, &at, 1);
	if (!inter) { // a key frame fills every slot
		*refresh = 0xff;
		return true;
	}
	bool intra_only = *shown ? false : q1vp9_bits(p, len, &at, 1);
	if (!resilient)
		q1vp9_bits(p, len, &at, 2); // reset_frame_context
	if (intra_only && q1vp9_bits(p, len, &at, 24) != 0x498342)
		return false;
	*refresh = (uint8_t)q1vp9_bits(p, len, &at, 8);
	return true;
}

//! The one-byte frame that shows a slot of refresh; false when there is none.
static inline bool q1vp9_show_existing(uint8_t refresh, uint8_t *frame)
{
	for (int i = 0; i < 8; i++)
		if (refresh >> i & 1) {
			*frame = (uint8_t)(0x88 | i); // frame_marker 2, profile 0, show_existing_frame, frame_to_show_map_idx
			return true;
		}
	return false;
}
