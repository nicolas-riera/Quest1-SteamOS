// quest1_keep_view.h: Steam Link VR's view of the picture kept over the frames that have none (quest1_compose.c,
// qmc_keep_view; test_keep_view.c). Needs struct q1d_stream_half (quest1_direct_proto.h) declared first.
//
// A frame of vrcompositor with no app layer (its layers' count 0) has no view of the picture: composited by Monado, or
// in the spectator's copy of it, the picture showed black for that frame. They came one or two at a time as the
// dashboard opened or closed and as its popups came and went (2026-12-16, issue #101). The frame's stream buffer holds
// the latest picture all the same, so such a half takes the last view seen, if it is recent: a longer run (the stream
// gone) still shows none. The PC's chroma key comes from the same layer, so it goes with the view: kept without it, the
// picture of a frame with the room view on showed its key colour, a green flash (user, 2026-12-16). And the picture is
// always the latest: as the room view comes on, the last view may have no key while the picture is keyed already, so
// vrlink's word for it counts too (`keyed`, its submits' flag).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define QKV_KEEP_NS 500000000ull //!< a view is kept this long after the last frame that had one

struct qkv
{
	struct q1d_stream_half last[2]; //!< per half of the display image, the last view a frame had
	uint32_t key[2];                //!< and the key colour it came with (q1d_stream's key)
	uint32_t colour;                //!< the last key colour there was (0: none yet)
	uint64_t last_ns[2];            //!< and when (0: none yet)
};

//! Half h of a frame at time now: a view (inside's half size not 0) is remembered; none takes the last one if it is
//! younger than QKV_KEEP_NS, and its key colour with it (`key`: the frame's). True when the half's view was kept from an
//! earlier frame.
static inline bool qkv_apply(struct qkv *k, int h, struct q1d_stream_half *half, uint32_t *key, bool keyed, uint64_t now)
{
	if (h < 0 || h > 1)
		return false;
	if (half->inside[2] > 0.0f && half->inside[3] > 0.0f) {
		k->last[h] = *half;
		k->key[h] = *key;
		if (*key)
			k->colour = *key;
		k->last_ns[h] = now;
		return false;
	}
	if (k->last_ns[h] && now >= k->last_ns[h] && now - k->last_ns[h] < QKV_KEEP_NS) {
		*half = k->last[h];
		*key = k->key[h] || !keyed ? k->key[h] : k->colour ? k->colour : 2; // (green, SteamVR's default)
		return true;
	}
	return false;
}
