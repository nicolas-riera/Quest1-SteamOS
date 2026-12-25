// quest1_stream_pace: when Steam's 2D stream client waits for SteamVR's next frame, and how long the panels keep each of its pictures
// (quest1_streamovr.c). Logic alone, tested on the PC (test_stream_pace.c).
//
// The client's main thread does one picture after the other: draws it, hands it to SteamVR (SetOverlayTexture, which waits for the GPU twice),
// then waits for SteamVR's next frame (SDL's swap: WaitFrameSync), and takes the newest picture only then. The wait is there to not make more
// pictures than the panels show. After a turn longer than a refresh there is nothing left to hold back: waiting for one more frame then adds up to a
// whole refresh to the picture that is already there, and the ones between are never shown.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define Q1SP_HOLDS 5 //!< pictures kept 1, 2, 3, 4 refreshes, and longer

struct q1_stream_pace
{
	uint64_t period_ns; //!< a refresh of the panels; 0: not known, every wait is done
	uint64_t back_ns;   //!< when the last wait ended, done or not

	// since the last report
	uint64_t since_ns, shown_ns; //!< the report's start; the last picture handed over
	uint32_t pictures, waited, passed, held[Q1SP_HOLDS];
	uint64_t give_ns, give_max_ns, wait_ns; //!< in SetOverlayTexture, in WaitFrameSync
};

//! The panels' rate as SteamVR says it. Out of any panel's range: not known.
static inline void
q1_stream_rate(struct q1_stream_pace *p, float hz)
{
	p->period_ns = hz >= 30 && hz <= 240 ? (uint64_t)(1e9 / hz) : 0;
}

//! Whether to wait for SteamVR's next frame at @p now: no when a refresh or more went by since the last wait.
static inline bool
q1_stream_waits(const struct q1_stream_pace *p, uint64_t now)
{
	return !p->period_ns || !p->back_ns || now - p->back_ns < p->period_ns;
}

//! The wait is over, or was passed over.
static inline void
q1_stream_waited(struct q1_stream_pace *p, bool done, uint64_t from, uint64_t now)
{
	p->back_ns = now;
	p->waited += done;
	p->passed += !done;
	p->wait_ns += now - from;
}

//! A picture was handed over, from @p from to @p now.
static inline void
q1_stream_picture(struct q1_stream_pace *p, uint64_t from, uint64_t now)
{
	const uint64_t took = now - from;
	p->pictures++;
	p->give_ns += took;
	if (took > p->give_max_ns)
		p->give_max_ns = took;
	if (p->shown_ns && p->period_ns) {
		// the refreshes between this picture and the one before: how long that one stayed
		uint64_t n = (now - p->shown_ns + p->period_ns / 2) / p->period_ns;
		p->held[n < 1 ? 0 : n > Q1SP_HOLDS ? Q1SP_HOLDS - 1 : n - 1]++;
	}
	p->shown_ns = now;
}

//! A new report begins at @p now.
static inline void
q1_stream_report_over(struct q1_stream_pace *p, uint64_t now)
{
	p->since_ns = now;
	p->pictures = p->waited = p->passed = 0;
	p->give_ns = p->give_max_ns = p->wait_ns = 0;
	for (int i = 0; i < Q1SP_HOLDS; i++)
		p->held[i] = 0;
}
