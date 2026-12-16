// quest1_bounds: the lines of SteamVR's play area bounds drawn as narrow bands (vrcompositor; bounds_strip.vert,
// quest1_bounds_strip.h). Part of quest1_compat.c (included by it, in this order: one translation unit).
//
// SteamVR draws them near the bounds during a game, over the room view too: a mesh of quads a few cm wide (position and
// uv of each corner, four corners a quad, six indices), of which its fragment shader discards all but a line of some
// pixels. Their area is the cost: a fragment shader that discards first changed nothing (2026-12-16, 0.69 ms an eye
// before and after for the largest mesh, 270 quads). So each such pipeline has a twin with the layer's vertex shader,
// SteamVR's own fragment shader and one instance a quad: the vertex shader gets the quad's four corners, and covers the
// line's band only.
//
// Known by the two shaders' files (SteamVR 2.19.3) and the vertex layout: anything else is drawn as SteamVR does.
#include "quest1_bounds_spv.h"

#define QB_PIPES 32
static const struct
{
	size_t size;
	uint64_t fnv;
} qb_files[2] = {{2900, 0x2df3915781a4dde3ull},  // distort_geom_hard_bounds_aa_lines_vs.spv
                 {3760, 0x0aeaf7891671867full}}; // distort_geom_hard_bounds_aa_lines_ps.spv
static VkShaderModule qb_modules[2][4];
static struct
{
	VkPipeline pipe, strip;
} qb_pipes[QB_PIPES];
static _Atomic unsigned qb_count;

//! vkCreateShaderModule, with the application's code
static void qb_note_module(const VkShaderModuleCreateInfo *ci, VkShaderModule m)
{
	for (int s = 0; s < 2; s++) {
		if (ci->codeSize != qb_files[s].size || strcmp(program_invocation_short_name, "vrcompositor") != 0 ||
		    fnv1a(ci->pCode, ci->codeSize) != qb_files[s].fnv)
			continue;
		pthread_mutex_lock(&g_lock);
		for (int i = 0; i < 4; i++)
			if (!qb_modules[s][i]) {
				qb_modules[s][i] = m;
				break;
			}
		pthread_mutex_unlock(&g_lock);
	}
}

//! vkDestroyShaderModule. Call with g_lock held.
static void qb_forget_module(VkShaderModule m)
{
	for (int i = 0; i < 8; i++)
		if (qb_modules[i / 4][i % 4] == m)
			qb_modules[i / 4][i % 4] = VK_NULL_HANDLE;
}

//! Whether the pipeline draws the lines' mesh as known: the two shaders, and their vertices (position, uv)
static bool qb_known(const VkGraphicsPipelineCreateInfo *ci)
{
	bool found[2] = {false, false};
	pthread_mutex_lock(&g_lock);
	for (uint32_t k = 0; k < ci->stageCount; k++)
		for (int s = 0; s < 2; s++)
			for (int i = 0; i < 4; i++)
				found[s] |= ci->pStages[k].module && ci->pStages[k].module == qb_modules[s][i];
	pthread_mutex_unlock(&g_lock);
	const VkPipelineVertexInputStateCreateInfo *v = ci->pVertexInputState;
	const VkPipelineInputAssemblyStateCreateInfo *a = ci->pInputAssemblyState;
	if (!found[0] || !found[1] || ci->stageCount != 2 || !v || !a || a->topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST ||
	    v->vertexBindingDescriptionCount != 1 || v->vertexAttributeDescriptionCount != 2)
		return false;
	const VkVertexInputBindingDescription *b = v->pVertexBindingDescriptions;
	bool ok = b->binding == 0 && b->stride == 20 && b->inputRate == VK_VERTEX_INPUT_RATE_VERTEX;
	for (int i = 0; i < 2; i++) {
		const VkVertexInputAttributeDescription *d = &v->pVertexAttributeDescriptions[i];
		ok &= d->binding == 0 && ((d->location == 0 && d->offset == 0 && d->format == VK_FORMAT_R32G32B32_SFLOAT) ||
		                          (d->location == 1 && d->offset == 12 && d->format == VK_FORMAT_R32G32_SFLOAT));
	}
	return ok;
}

//! vkCreateGraphicsPipelines: the twin of one of the lines' pipelines
static void qb_note(VkDevice device, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo *ci,
                    const VkAllocationCallbacks *alloc, VkPipeline p)
{
	if (!p || !qb_known(ci))
		return;
	struct device *d = device_of(device);
	VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	mi.codeSize = sizeof(bounds_strip_vert);
	mi.pCode = bounds_strip_vert;
	VkShaderModule vert;
	if (d->CreateShaderModule(device, &mi, NULL, &vert) != VK_SUCCESS)
		return;
	VkGraphicsPipelineCreateInfo c = *ci;
	VkPipelineShaderStageCreateInfo st[2] = {ci->pStages[0], ci->pStages[1]};
	for (int s = 0; s < 2; s++)
		if (st[s].stage == VK_SHADER_STAGE_VERTEX_BIT) {
			st[s].module = vert;
			st[s].pName = "main";
			st[s].pSpecializationInfo = NULL;
		}
	const VkVertexInputBindingDescription quad = {0, 80, VK_VERTEX_INPUT_RATE_INSTANCE};
	VkVertexInputAttributeDescription corner[8];
	for (uint32_t i = 0; i < 4; i++) {
		corner[i] = (VkVertexInputAttributeDescription){i, 0, VK_FORMAT_R32G32B32_SFLOAT, 20 * i};
		corner[4 + i] = (VkVertexInputAttributeDescription){4 + i, 0, VK_FORMAT_R32G32_SFLOAT, 20 * i + 12};
	}
	VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &quad;
	vi.vertexAttributeDescriptionCount = 8;
	vi.pVertexAttributeDescriptions = corner;
	VkPipelineInputAssemblyStateCreateInfo ia = *ci->pInputAssemblyState;
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
	c.pStages = st;
	c.pVertexInputState = &vi;
	c.pInputAssemblyState = &ia;
	c.flags &= ~VK_PIPELINE_CREATE_DERIVATIVE_BIT;
	c.basePipelineHandle = VK_NULL_HANDLE;
	c.basePipelineIndex = -1;
	VkPipeline strip = VK_NULL_HANDLE;
	VkResult r = create_graphics_pipelines(device, cache, 1, &c, alloc, &strip); // (the layer's own path, as p)
	d->DestroyShaderModule(device, vert, NULL);
	if (r != VK_SUCCESS || !strip) {
		LOG("play area bounds: the lines' narrow twin refused: %d\n", r);
		return;
	}
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < QB_PIPES && strip; i++)
		if (!qb_pipes[i].pipe) {
			qb_pipes[i].pipe = p;
			qb_pipes[i].strip = strip;
			strip = VK_NULL_HANDLE;
			if (atomic_fetch_add(&qb_count, 1) == 0)
				LOG("play area bounds: the lines drawn as bands of some pixels\n");
		}
	pthread_mutex_unlock(&g_lock);
	if (strip) // no room: drawn as SteamVR does
		d->DestroyPipeline(device, strip, alloc);
}

//! vkDestroyPipeline: the twin goes with it
static void qb_forget(VkDevice device, VkPipeline p, const VkAllocationCallbacks *alloc)
{
	VkPipeline strip = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < QB_PIPES && p && !strip; i++)
		if (qb_pipes[i].pipe == p) {
			strip = qb_pipes[i].strip;
			qb_pipes[i].pipe = qb_pipes[i].strip = VK_NULL_HANDLE;
			atomic_fetch_sub(&qb_count, 1);
		}
	pthread_mutex_unlock(&g_lock);
	if (strip)
		device_of(device)->DestroyPipeline(device, strip, alloc);
}

//! The lines' pipeline bound in each command buffer
static struct
{
	VkCommandBuffer cb;
	VkPipeline pipe, strip;
} qb_bound[16];

//! vkCmdBindPipeline (graphics): the pipeline to bind instead of p, one of the lines' twins or p itself
static VkPipeline qb_bind(VkCommandBuffer cb, VkPipeline p)
{
	if (!atomic_load(&qb_count))
		return p;
	VkPipeline strip = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < QB_PIPES && !strip; i++)
		if (qb_pipes[i].pipe == p)
			strip = qb_pipes[i].strip;
	int k = -1;
	for (int i = 0; i < 16; i++)
		if (qb_bound[i].cb == cb || (k < 0 && !qb_bound[i].cb))
			k = i;
	if (k < 0)
		strip = VK_NULL_HANDLE; // more command buffers than tracked: as SteamVR does
	else if (strip || qb_bound[k].cb == cb) {
		qb_bound[k].cb = strip ? cb : VK_NULL_HANDLE;
		qb_bound[k].pipe = p;
		qb_bound[k].strip = strip;
	}
	pthread_mutex_unlock(&g_lock);
	return strip ? strip : p;
}

//! vkCmdDrawIndexed: true when it was one of the lines' meshes and has been drawn
static bool qb_draw(VkCommandBuffer cb, uint32_t n, uint32_t ic, uint32_t fi, int32_t vo, uint32_t fin,
                    PFN_vkCmdDrawIndexed draw_indexed)
{
	if (!atomic_load(&qb_count))
		return false;
	VkPipeline p = VK_NULL_HANDLE, strip = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	for (int i = 0; i < 16 && !strip; i++)
		if (qb_bound[i].cb == cb) {
			p = qb_bound[i].pipe;
			strip = qb_bound[i].strip;
		}
	pthread_mutex_unlock(&g_lock);
	if (!strip)
		return false;
	static PFN_vkCmdDraw draw;
	static PFN_vkCmdBindPipeline bind;
	if (!draw) {
		struct device *d = device_of(cb);
		bind = (PFN_vkCmdBindPipeline)d->gdpa(d->handle, "vkCmdBindPipeline");
		draw = (PFN_vkCmdDraw)d->gdpa(d->handle, "vkCmdDraw");
	}
	if (n % 6 == 0 && ic == 1 && fi == 0 && vo == 0) { // a whole mesh, as they all are
		draw(cb, 4, n / 6, 0, 0);
		return true;
	}
	bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
	draw_indexed(cb, n, ic, fi, vo, fin);
	bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, strip);
	return true;
}
