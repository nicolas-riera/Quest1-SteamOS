// quest1_walls_draw: SteamVR's play area bounds over an app's or a stream's picture, after its copy (quest1_walls.c says why and when).
// Part of quest1_appcopy.c (included by it: one translation unit with quest1_compat.c).
//
// vrcompositor blends them in linear light, over nothing, and Monado puts that over the picture in linear light too. So they are blended here
// into an sRGB view of the buffer, whose copy is written as sRGB values through a plain one: a pass of its own. One for all of a picture's
// parts: a pass costs 0.05 ms of GPU with nothing drawn in it, and with one for every 16 meshes of a part (for Monado's warp to get in
// between two) a stream's picture had twelve, 0.56 ms of the 0.92 that its walls took, 104 times a second (2026-12-25).

#include "quest1_walls.h"
#include "quest1_walls_spv.h"

//! What a picture has drawn over it: an app's two eyes, or a stream's two wide views with their insets
struct qwd_over
{
	const struct q1w_list *l;
	uint32_t n;
	struct q1w_part part[4];
	VkFramebuffer fb; //!< the buffer's sRGB view
};

static struct
{
	bool ok, tried;
	VkRenderPass rp;
	VkPipelineLayout pl;
	VkPipeline pipe[2]; //!< lines, squares
} qwd;

//! Once per device, with the copy's own (qap_init; call with qap.lock held). False: vrcompositor draws them.
static bool qwd_init(struct device *d, VkDevice device)
{
	if (qwd.tried)
		return qwd.ok;
	qwd.tried = true;
#define F(n) ((PFN_vk##n)d->gdpa(device, "vk" #n))
	const VkAttachmentDescription att = {0, VK_FORMAT_R8G8B8A8_SRGB, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE,
	                                     VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_GENERAL,
	                                     VK_IMAGE_LAYOUT_GENERAL};
	const VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	const VkSubpassDescription sub = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &ref};
	const VkAccessFlags blend = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	const VkSubpassDependency dep[2] = {
	    {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
	     VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, blend, 0},
	    {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
	     VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, blend | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, 0},
	};
	const VkRenderPassCreateInfo rc = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &att, 1, &sub, 2, dep};
	VkResult r = d->CreateRenderPass(device, &rc, NULL, &qwd.rp);
	const VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(struct q1w_push)};
	const VkPipelineLayoutCreateInfo plc = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 0, NULL, 1, &pr};
	if (r == VK_SUCCESS)
		r = d->CreatePipelineLayout(device, &plc, NULL, &qwd.pl);
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	const VkShaderModuleCreateInfo mv = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(walls_vert), walls_vert};
	const VkShaderModuleCreateInfo mf = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(walls_frag), walls_frag};
	if (r == VK_SUCCESS)
		r = F(CreateShaderModule)(device, &mv, NULL, &vs);
	if (r == VK_SUCCESS)
		r = F(CreateShaderModule)(device, &mf, NULL, &fs);
	// (a vertex as SteamVR's: its position and its texture coordinates, 20 bytes)
	const VkVertexInputBindingDescription vb = {0, 20, VK_VERTEX_INPUT_RATE_VERTEX};
	const VkVertexInputAttributeDescription va[2] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, 12}};
	const VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, NULL, 0, 1, &vb, 2, va};
	const VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0,
	                                                   VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	const VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1};
	VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; // (seen from both sides)
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	const VkPipelineColorBlendAttachmentState ba = {VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
	                                                VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 0xf};
	VkPipelineColorBlendStateCreateInfo bs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	bs.attachmentCount = 1;
	bs.pAttachments = &ba;
	const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	const VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
	for (int k = 0; k < 2 && r == VK_SUCCESS; k++) {
		const VkBool32 squares = k + 1 == Q1W_SQUARES;
		const VkSpecializationMapEntry se = {0, 0, sizeof(squares)};
		const VkSpecializationInfo si = {1, &se, sizeof(squares), &squares};
		const VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &si},
		};
		VkGraphicsPipelineCreateInfo gp = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
		gp.stageCount = 2;
		gp.pStages = st;
		gp.pVertexInputState = &vi;
		gp.pInputAssemblyState = &ia;
		gp.pViewportState = &vp;
		gp.pRasterizationState = &rs;
		gp.pMultisampleState = &ms;
		gp.pColorBlendState = &bs;
		gp.pDynamicState = &ds;
		gp.layout = qwd.pl;
		gp.renderPass = qwd.rp;
		r = d->CreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, NULL, &qwd.pipe[k]);
	}
	if (vs)
		F(DestroyShaderModule)(device, vs, NULL);
	if (fs)
		F(DestroyShaderModule)(device, fs, NULL);
	qwd.ok = r == VK_SUCCESS;
	if (!qwd.ok)
		LOG("the play area's walls: their pipelines cannot be made (%d): vrcompositor draws them\n", r);
	return qwd.ok;
}

//! The walls of all of o's parts, into an open command buffer that has the picture
static void qwd_record(struct device *d, VkCommandBuffer cb, const struct qwd_over *o)
{
	static PFN_vkCmdBeginRenderPass begin;
	static PFN_vkCmdEndRenderPass end;
	static PFN_vkCmdBindPipeline bind;
	static PFN_vkCmdSetViewport viewport;
	static PFN_vkCmdSetScissor scissor;
	static PFN_vkCmdPushConstants push;
	static PFN_vkCmdBindVertexBuffers vertices;
	static PFN_vkCmdBindIndexBuffer indices;
	static PFN_vkCmdDrawIndexed draw;
	const VkDevice device = d->handle;
	if (!draw) {
		begin = F(CmdBeginRenderPass);
		end = F(CmdEndRenderPass);
		bind = F(CmdBindPipeline);
		viewport = F(CmdSetViewport);
		scissor = F(CmdSetScissor);
		push = F(CmdPushConstants);
		vertices = F(CmdBindVertexBuffers);
		indices = F(CmdBindIndexBuffer);
		draw = F(CmdDrawIndexed);
	}
#undef F
	uint32_t x0 = UINT32_MAX, y0 = UINT32_MAX, x1 = 0, y1 = 0;
	for (uint32_t i = 0; i < o->n; i++) {
		const struct q1w_part *t = &o->part[i];
		x0 = t->x < x0 ? t->x : x0, y0 = t->y < y0 ? t->y : y0;
		x1 = t->x + t->w > x1 ? t->x + t->w : x1, y1 = t->y + t->h > y1 ? t->y + t->h : y1;
	}
	bool in = false;
	int bound = Q1W_NONE;
	for (uint32_t i = 0; i < o->n; i++) {
		const struct q1w_part *t = &o->part[i];
		const int k = t->half;
		bool here = false;
		for (uint32_t j = 0; j < o->l->n[k]; j++) {
			const struct q1w_draw *m = &o->l->d[k][j];
			struct q1w_push p;
			q1w_push_from(&p, &m->m, &t->v);
			if (m->boxed && !q1w_seen(&p, m->lo, m->hi))
				continue;
			if (!in) {
				const VkRenderPassBeginInfo ri = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, qwd.rp, o->fb,
				                                  {{(int32_t)x0, (int32_t)y0}, {x1 - x0, y1 - y0}}, 0, NULL};
				begin(cb, &ri, VK_SUBPASS_CONTENTS_INLINE);
				in = true;
			}
			if (!here) {
				const VkViewport v = {(float)t->x, (float)t->y, (float)t->w, (float)t->h, 0, 1};
				const VkRect2D area = {{(int32_t)t->x, (int32_t)t->y}, {t->w, t->h}};
				viewport(cb, 0, 1, &v);
				scissor(cb, 0, 1, &area);
				here = true;
			}
			if (m->kind != bound)
				bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qwd.pipe[m->kind - 1]);
			bound = m->kind;
			const VkBuffer vb = (VkBuffer)m->vb;
			const VkDeviceSize off = m->vb_off;
			vertices(cb, 0, 1, &vb, &off);
			indices(cb, (VkBuffer)m->ib, m->ib_off, (VkIndexType)m->index_type);
			push(cb, qwd.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(p), &p);
			draw(cb, m->n, 1, m->first, m->base, 0);
		}
	}
	if (in)
		end(cb);
}
