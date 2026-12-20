// Quest1-SteamOS: the few Monado types (xrt_defines.h) the constellation tracker vendored from thaytan's Monado branch
// uses (constellation/NOTICE.md). Same layout and meaning as Monado's.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define XRT_MAYBE_UNUSED __attribute__((unused))

struct xrt_vec2
{
	float x, y;
};
struct xrt_vec3
{
	float x, y, z;
};
struct xrt_quat
{
	float x, y, z, w;
};
struct xrt_pose
{
	struct xrt_quat orientation;
	struct xrt_vec3 position;
};
#define XRT_POSE_IDENTITY                                                                                              \
	{                                                                                                              \
		{0.0f, 0.0f, 0.0f, 1.0f}, { 0.0f, 0.0f, 0.0f }                                                         \
	}
