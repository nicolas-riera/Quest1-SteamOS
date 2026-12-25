// quest1_late_frame: how long a poll() on the decoder goes on after the client's own time is over (q1dec_poll, quest1_vdec.c).
// Logic alone, tested on the PC (test_late_frame.c).
//
// Steam's stream client (CV4L2Accel) decodes one packet at a time and gives each frame 30 ms. When it has not come it starts the decoder
// all over: 4 to 5 pictures dropped and a keyframe asked of the PC (docs/streaming.md, 2026-12-12), for a frame that is a few ms away.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define Q1LF_FIRST_NS 1000000000ull //!< a stream's first frame, from its first packet: the firmware's reconfiguration comes before it
#define Q1LF_LATE_NS 120000000ull   //!< any other frame of the stream client, from the poll's start: a reset costs about as much

struct q1_late_frame
{
	bool stream_client;       //!< Steam's 2D stream client
	uint64_t frames;          //!< frames that came so far
	uint64_t first_packet_ns; //!< when the first packet was queued; 0: none yet
	bool packet;              //!< the decoder holds a packet
	uint64_t poll_ns;         //!< when the client's poll() began
};

//! Whether poll() waits on at @p now, its own time over with no frame.
static inline bool
q1_late_frame_wait(const struct q1_late_frame *w, uint64_t now)
{
	if (!w->frames)
		return w->first_packet_ns && now - w->first_packet_ns < Q1LF_FIRST_NS;
	return w->stream_client && w->packet && now - w->poll_ns < Q1LF_LATE_NS;
}
