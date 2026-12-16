// quest1_pose_lead.h: vrserver's lead on the head poses driver_quest1 gives it, for quest1_vrlink.c's raw_pose (the pose
// vrlink sends the PC). Plain C with no SteamVR type, so that test_pose_lead.c builds it anywhere.
//
// vrserver's time of the pose it gave last minus when driver_quest1 gave it. A pose given a moment ago that vrserver
// has not taken yet reads a frame short: such readings are left out. Whatever its size: it was 35-39 ms on 2026-11-12
// and 1.005 s on 2026-12-16 (SteamVR 2.19.3, panels on or off), when a 100 ms bound here left every pose out and the PC
// got vrserver's own again, which moves in steps at the headset's frames with no velocity: the PC's view shook with the
// headset still on a table (0.03 deg rms from one picture to the next, 0.0065 once fixed).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define Q1_POSE_LEAD_MAX_NS 5000000000ll // a reading over 5 s is not a lead
#define Q1_POSE_LEAD_JITTER_NS 2000000ll // readings within 2 ms of the estimate refine it

struct q1_pose_lead
{
	int64_t est;  //!< the lead, ns; 0 until a first reading
	unsigned off; //!< readings in a row away from it: after 50, the next one starts over
};

//! Takes a reading (sample, ns) and gives the lead to use; false while there is none yet.
static inline bool q1_pose_lead(struct q1_pose_lead *s, int64_t sample, int64_t *lead)
{
	if (sample <= 0 || sample > Q1_POSE_LEAD_MAX_NS) {
		*lead = s->est;
		return s->est != 0;
	}
	if (!s->est || s->off > 50) {
		s->est = sample;
		s->off = 0;
	} else if (sample > s->est - Q1_POSE_LEAD_JITTER_NS && sample < s->est + Q1_POSE_LEAD_JITTER_NS) {
		s->est += (sample - s->est) / 16;
		s->off = 0;
	} else {
		s->off++;
	}
	*lead = s->est;
	return true;
}
