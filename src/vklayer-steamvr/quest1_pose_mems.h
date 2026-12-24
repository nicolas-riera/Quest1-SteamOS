// quest1_pose_mems.h: the memories vrcompositor writes the pose of its distortion pass' picture into (quest1_modifier_pose.c).
//
// A stream's frames read one, an app's frames two in turn (2026-12-24). Each is mapped once: with a place for one only, an app made the
// layer map the other again at every frame, and forget where the last frame's snapshot had come from.
// No Vulkan in here: test_pose_mems.c checks it on the PC. The caller holds its own lock.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define Q1_POSE_MEMS 4

struct q1_pose_mems
{
	struct
	{
		uint64_t mem;       //!< 0: free
		const uint8_t *map; //!< NULL when it cannot be mapped
	} m[Q1_POSE_MEMS];
};

//! The place of `mem`, a new one when it is not known (*fresh: its map is to be filled in), -1 when there is none left.
static inline int q1_pose_mem(struct q1_pose_mems *s, uint64_t mem, bool *fresh)
{
	int free_at = -1;
	*fresh = false;
	for (int k = 0; k < Q1_POSE_MEMS; k++) {
		if (s->m[k].mem == mem)
			return k;
		if (!s->m[k].mem && free_at < 0)
			free_at = k;
	}
	if (free_at >= 0) {
		s->m[free_at].mem = mem;
		s->m[free_at].map = NULL;
		*fresh = true;
	}
	return free_at;
}

static inline const uint8_t *q1_pose_mem_map(const struct q1_pose_mems *s, uint64_t mem)
{
	for (int k = 0; mem && k < Q1_POSE_MEMS; k++)
		if (s->m[k].mem == mem)
			return s->m[k].map;
	return NULL;
}

static inline void q1_pose_mem_forget(struct q1_pose_mems *s, uint64_t mem)
{
	for (int k = 0; k < Q1_POSE_MEMS; k++)
		if (s->m[k].mem == mem)
			s->m[k].mem = 0, s->m[k].map = NULL;
}

//! Whether the pass draws a picture under the eyes': its uniforms begin with how many layers it has, three at most.
static inline bool q1_pose_layers(uint32_t layers) { return layers >= 1 && layers <= 3; }
