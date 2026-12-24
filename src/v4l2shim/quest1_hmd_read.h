// quest1_hmd_read.h: driver_quest1's pose of the head, read for vrlink (quest1_vrlink.c, raw_pose). No vrlink in here: test_head_line.c.
//
// The driver's thread writes it 250 times a second and may be put aside in the middle of that, for longer than a reader can wait: the
// reader then has no pose. Until 2026-12-24 vrlink got vrserver's own for a call that read none, which is made for another moment and has no
// speed; the PC drew a picture for it when it happened to take that one. In a bench, where vrserver's head was the still headset's and the others a
// replayed one, 5 pictures in 14 runs of 36 s were 1 to 11 cm from their neighbours; in 97 s worn, one, 4 mm off. The last pose read stands for it
// now, as for one that is late (q1_head_line_keeps). Which of the reasons it was is counted in vrlink's log (quest1_vrlink.c).
#pragma once
#include <stdbool.h>
#include <string.h>

#include "../steamvr-quest1/quest1_hmd_pose.h"

enum q1_hmd_read
{
	Q1_HMD_READ,    //!< a whole pose
	Q1_HMD_WRITTEN, //!< being written, all the time that was looked
	Q1_HMD_NONE,    //!< the driver has none
};

//! The newest pose there is in `last`, or the one read before it when there is none to read; its time tells how old it is.
static inline enum q1_hmd_read q1_hmd_read(const struct q1_hmd_pose *shm, struct q1_hmd_pose *last)
{
	struct q1_hmd_pose p;
	for (int tries = 0; tries < 100; tries++) {
		const uint32_t seq = __atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE);
		memcpy(&p, shm, sizeof(p));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (!(seq & 1) && seq == __atomic_load_n(&shm->seq, __ATOMIC_RELAXED)) {
			if (!p.valid)
				return Q1_HMD_NONE;
			*last = p;
			return Q1_HMD_READ;
		}
	}
	return Q1_HMD_WRITTEN;
}
