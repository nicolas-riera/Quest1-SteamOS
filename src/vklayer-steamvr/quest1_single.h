// What SteamVR's compositor asks for and does not mean (quest1_scanout_cmds.c): a clear with no value, and a resolve of an
// eye's image that the layer made 1-sample (quest1_scanout.c, qs_scene_single_sample). No Vulkan here: test_single.c.
#pragma once

#include <stdbool.h>
#include <stdint.h>

//! Whether a render pass begins with a clear that no value was given for: attachment i clears and only `values` came,
//! which Vulkan does not allow. SteamVR (2.19.3) draws each object of an eye in a pass of its own that goes on from the one
//! before, and gives those no value. On a first start (2026-12-23, worn) the render pass it took for them, out of those it
//! keeps, was one that clears the depth: each object covered what came before it whatever is in front (a controller's
//! trigger and grip over everything, issue #115), and no pass could go on into the next one (quest1_rpmerge.c): 38 passes a
//! frame, 30 ms of GPU instead of 8, 32 fps, pictures 90 ms late. It means to load, so it loads.
static inline bool qs_clear_without_value(const bool *clears, uint32_t n, uint32_t values)
{
	for (uint32_t i = values; i < n; i++)
		if (clears[i])
			return true;
	return false;
}

//! vkCmdResolveImage, which only takes an image of several samples, from an eye's image that has one
enum qs_single_resolve
{
	QS_RESOLVE,      //!< not ours: as asked
	QS_RESOLVE_DROP, //!< the eye was drawn into Monado's buffer: nothing is in that image, and nothing reads the result
	QS_RESOLVE_COPY, //!< it was drawn into SteamVR's own (no buffer was free): copied, and the copy is the eye's image
};
static inline enum qs_single_resolve qs_single_resolve(bool single, bool in_monados_buffer)
{
	return !single ? QS_RESOLVE : in_monados_buffer ? QS_RESOLVE_DROP : QS_RESOLVE_COPY;
}
