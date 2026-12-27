// quest1_appcopy: the picture of a VR app that runs on the headset, composited by Monado as Steam Link VR's is (quest1_compose.c).
// Part of quest1_modifier.c (included before quest1_compose.c: one translation unit with quest1_compat.c).
//
// vrcompositor drew an app's frame as a stream's before 2026-12-04: the eyes into its own images, cleared and stored whole (3 ms of GPU,
// quest1_eyerect.c), then its distortion pass, which lays them over the app's picture (4 ms), then Monado's warp over that. vrcompositor's
// ring goes before the app's, so an app had what was left: with the first Quest games, 3 ms of each 13.9, and 20 to 30 frames a second
// (2026-12-24, docs/quest-games.md "A frame's time"). A stream has no such rival on the headset, its game runs on the PC.
//
// So the app's picture goes the stream's way: copied into a stream buffer, under the frame, by Monado. What differs is where it comes from:
// - each eye has a texture of its own, one of a ring of three that vrclient fills in the app (bindings 9 to 11 of the pass's descriptor set);
// - vrcompositor writes which one is the newest, and its pose, after it recorded the frame (qsp_submit). So the copy is recorded at the
//   submit, in a command buffer of the layer's, run right after vrcompositor's: before the submission that tells the app that the frame is
//   done with its textures.
// Nothing of it is taken for granted: a few of the app's frames go the old way first, and what the copy needs is looked up in them. An app
// whose frames do not have it stays there ("the old way" in the log).

#include "quest1_app_spv.h"
#include "quest1_appcopy.h"
#include "quest1_walls_draw.c"

#define QAP_FRAMES 8 // copies recorded in turn: twice as many as frames can be on their way

struct qap_tex
{
	VkImageView view; //!< VK_NULL_HANDLE: not known
	VkImageLayout layout;
	uint32_t w, h;
};

static struct
{
	pthread_mutex_t lock;
	struct q1_sizes img, view; //!< of every image, and of the views that a shader reads as a plain picture
	struct q1_app app;
	uint32_t eye[2]; //!< an eye's size in the buffers of now
	struct q1_done_reader reader; //!< which of the game's pictures are finished (the render thread's own, as what follows)
	struct tsem *page;            //!< the semaphore in whose memory the game says so
	struct q1_take take; //!< the picture of the last copy, and whether it has its walls (the render thread's own)
	bool walls;
	// the copy
	VkDevice device;
	bool ok, tried;
	VkSampler sampler;
	VkDescriptorSetLayout dsl;
	VkPipelineLayout pl;
	VkRenderPass rp, rp_more; //!< a buffer whose contents go, and one that holds something already
	VkPipeline pipe[2];       //!< of sRGB values, and of linear light
	VkDescriptorPool dpool;
	VkCommandPool pool;
	VkCommandBuffer cb[QAP_FRAMES];
	VkDescriptorSet dset[QAP_FRAMES][2];
	unsigned next;
	unsigned said;
} qap = {PTHREAD_MUTEX_INITIALIZER};

//! vkCreateImage
static void qap_note_image(VkImage img, const VkImageCreateInfo *ci)
{
	if (!qs_enabled() || ci->imageType != VK_IMAGE_TYPE_2D)
		return;
	pthread_mutex_lock(&qap.lock);
	q1_sizes_put(&qap.img, (uint64_t)img, ci->extent.width, ci->extent.height);
	pthread_mutex_unlock(&qap.lock);
}

//! vkDestroyImage
static void qap_forget_image(VkImage img)
{
	if (!qs_enabled())
		return;
	pthread_mutex_lock(&qap.lock);
	q1_sizes_del(&qap.img, (uint64_t)img);
	pthread_mutex_unlock(&qap.lock);
}

//! vkCreateImageView
static void qap_note_view(VkImageView view, const VkImageViewCreateInfo *ci)
{
	if (!qs_enabled())
		return;
	uint32_t w, h;
	pthread_mutex_lock(&qap.lock);
	if (ci->viewType == VK_IMAGE_VIEW_TYPE_2D && ci->subresourceRange.baseMipLevel == 0 && q1_sizes_get(&qap.img, (uint64_t)ci->image, &w, &h))
		q1_sizes_put(&qap.view, (uint64_t)view, w, h);
	else
		q1_sizes_del(&qap.view, (uint64_t)view); // (a handle used again)
	pthread_mutex_unlock(&qap.lock);
}

//! vkDestroyImageView
static void qap_forget_view(VkImageView view)
{
	if (!qs_enabled())
		return;
	pthread_mutex_lock(&qap.lock);
	q1_sizes_del(&qap.view, (uint64_t)view);
	pthread_mutex_unlock(&qap.lock);
}

//! The picture that a set of the pass has in place `slot` of its three (rm_set's app); no view when it is not known.
static struct qap_tex qap_of_set(VkDescriptorSet set, uint32_t slot)
{
	struct qap_tex t = {0};
	pthread_mutex_lock(&rm_lock);
	const struct rm_set *e = rm_set_find(set);
	if (e && slot < 3) {
		t.view = e->app[slot].imageView;
		t.layout = e->app[slot].imageLayout;
	}
	pthread_mutex_unlock(&rm_lock);
	pthread_mutex_lock(&qap.lock);
	const bool known = q1_sizes_get(&qap.view, (uint64_t)t.view, &t.w, &t.h);
	pthread_mutex_unlock(&qap.lock);
	return known ? t : (struct qap_tex){0};
}

//! What a set has in its three places, for the log
static void qap_told(const char *what, int half, VkDescriptorSet set, uint32_t slot, uint32_t newest, uint32_t own)
{
	VkDescriptorImageInfo a[3] = {{0}};
	uint32_t w[3] = {0}, h[3] = {0};
	pthread_mutex_lock(&rm_lock);
	const struct rm_set *e = rm_set_find(set);
	if (e)
		memcpy(a, e->app, sizeof(a));
	pthread_mutex_unlock(&rm_lock);
	pthread_mutex_lock(&qap.lock);
	bool known[3];
	for (int k = 0; k < 3; k++)
		known[k] = q1_sizes_get(&qap.view, (uint64_t)a[k].imageView, &w[k], &h[k]);
	const uint32_t images = qap.img.n, views = qap.view.n;
	pthread_mutex_unlock(&qap.lock);
	LOG("an app's picture %s: half %d, place %u (newest %u, own %u) of [%llx %ux%u%s, %llx %ux%u%s, %llx %ux%u%s]; %u images, %u views\n", what,
	    half, slot, newest, own, (unsigned long long)a[0].imageView, w[0], h[0], known[0] ? "" : "?", (unsigned long long)a[1].imageView, w[1],
	    h[1], known[1] ? "" : "?", (unsigned long long)a[2].imageView, w[2], h[2], known[2] ? "" : "?", images, views);
}

//! Whether the frames of now show an app of the headset's own.
static bool qap_showing(void) { return atomic_load(&qs_app_ns) && qs_pictured() && !qs_streaming(); }

//! A frame that vrcompositor drew itself, at its submit: whether its two pictures were found as a copy would want them.
static void qap_looked(const struct qap_tex t[2])
{
	const bool found = t[0].view && t[1].view && t[0].w == t[1].w && t[0].h == t[1].h;
	if (t[0].view && t[1].view && (q1_app_placeholder(t[0].w, t[0].h) || q1_app_placeholder(t[1].w, t[1].h)))
		return;
	pthread_mutex_lock(&qap.lock);
	const bool was = q1_app_ready(&qap.app, now_ns());
	q1_app_look(&qap.app, found, t[0].w, t[0].h, now_ns());
	if (!was && q1_app_ready(&qap.app, now_ns()) && qap.said++ < 40)
		LOG("an app's picture, %ux%u an eye: composited by Monado from now on (of %u images, %u views)\n", t[0].w, t[0].h, qap.img.n, qap.view.n);
	pthread_mutex_unlock(&qap.lock);
}

//! Call with qap.lock held: what the copies need, once per device. False when it cannot be made.
static bool qap_init(struct device *d, VkDevice device)
{
	if (qap.tried)
		return qap.ok && qap.device == device;
	qap.tried = true;
	qap.device = device;
#define F(n) ((PFN_vk##n)d->gdpa(device, "vk" #n))
	VkSamplerCreateInfo sc = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	sc.magFilter = sc.minFilter = VK_FILTER_LINEAR;
	sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	VkResult r = F(CreateSampler)(device, &sc, NULL, &qap.sampler);
	VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, &qap.sampler};
	VkDescriptorSetLayoutCreateInfo dc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &b};
	if (r == VK_SUCCESS)
		r = d->CreateDescriptorSetLayout(device, &dc, NULL, &qap.dsl);
	const VkPushConstantRange pr[2] = {{VK_SHADER_STAGE_VERTEX_BIT, 0, 2 * sizeof(float)}, {VK_SHADER_STAGE_FRAGMENT_BIT, 4 * sizeof(float), 4 * sizeof(float)}};
	VkPipelineLayoutCreateInfo plc = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &qap.dsl, 2, pr};
	if (r == VK_SUCCESS)
		r = d->CreatePipelineLayout(device, &plc, NULL, &qap.pl);
	// the same passes as the copy of a stream's picture (qcs_init), whose framebuffers they share
	VkAttachmentDescription att = {0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                               VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                               VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL};
	VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	VkSubpassDescription sub = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &ref};
	VkSubpassDependency dep[2] = {
	    {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
	     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
	     VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, 0},
	    {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
	     VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, 0},
	};
	VkRenderPassCreateInfo rc = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &att, 1, &sub, 2, dep};
	if (r == VK_SUCCESS)
		r = d->CreateRenderPass(device, &rc, NULL, &qap.rp);
	att.initialLayout = VK_IMAGE_LAYOUT_GENERAL;
	if (r == VK_SUCCESS)
		r = d->CreateRenderPass(device, &rc, NULL, &qap.rp_more);
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	VkShaderModuleCreateInfo mv = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(app_copy_vert), app_copy_vert};
	VkShaderModuleCreateInfo mf = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(app_copy_frag), app_copy_frag};
	if (r == VK_SUCCESS)
		r = F(CreateShaderModule)(device, &mv, NULL, &vs);
	if (r == VK_SUCCESS)
		r = F(CreateShaderModule)(device, &mf, NULL, &fs);
	VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0,
	                                             VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1};
	VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineColorBlendAttachmentState ba = {.colorWriteMask = 0xf};
	VkPipelineColorBlendStateCreateInfo bs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	bs.attachmentCount = 1;
	bs.pAttachments = &ba;
	VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
	for (int k = 0; k < 2 && r == VK_SUCCESS; k++) {
		const VkBool32 encode = k == 1;
		const VkSpecializationMapEntry se = {0, 0, sizeof(encode)};
		const VkSpecializationInfo si = {1, &se, sizeof(encode), &encode};
		VkPipelineShaderStageCreateInfo st[2] = {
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
		gp.layout = qap.pl;
		gp.renderPass = qap.rp;
		r = d->CreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, NULL, &qap.pipe[k]);
	}
	if (vs)
		F(DestroyShaderModule)(device, vs, NULL);
	if (fs)
		F(DestroyShaderModule)(device, fs, NULL);
	VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * QAP_FRAMES};
	VkDescriptorPoolCreateInfo pc = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 2 * QAP_FRAMES, 1, &ps};
	if (r == VK_SUCCESS)
		r = F(CreateDescriptorPool)(device, &pc, NULL, &qap.dpool);
	for (int i = 0; i < 2 * QAP_FRAMES && r == VK_SUCCESS; i++) {
		VkDescriptorSetAllocateInfo sa = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, qap.dpool, 1, &qap.dsl};
		r = F(AllocateDescriptorSets)(device, &sa, &qap.dset[i / 2][i % 2]);
	}
	VkCommandPoolCreateInfo cp = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
	if (r == VK_SUCCESS)
		r = F(CreateCommandPool)(device, &cp, NULL, &qap.pool);
	VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, qap.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY,
	                                  QAP_FRAMES};
	if (r == VK_SUCCESS)
		r = d->AllocateCommandBuffers(device, &ca, qap.cb);
	qap.ok = r == VK_SUCCESS;
	if (qap.ok)
		qwd_init(d, device);
	if (!qap.ok) // (what was made stays: not tried again)
		LOG("an app's picture: its copy cannot be made (%d): the old way\n", r);
	return qap.ok;
}

//! The render pass that a stream buffer's framebuffer is made with when there was no stream yet.
static VkRenderPass qap_pass(struct device *d, VkDevice device)
{
	pthread_mutex_lock(&qap.lock);
	const VkRenderPass rp = qap_init(d, device) ? qap.rp : VK_NULL_HANDLE;
	pthread_mutex_unlock(&qap.lock);
	return rp;
}

//! The copy of an app's two eyes (t, by half) into framebuffer fb of w x h, and what `over` draws on them (NULL: nothing): the command buffer
//! to run after vrcompositor's, VK_NULL_HANDLE when it cannot be recorded.
static VkCommandBuffer qap_record(struct device *d, VkFramebuffer fb, uint32_t w, uint32_t h, const uint32_t eye[2],
                                  const struct qap_tex t[2], bool linear, const struct qwd_over *over)
{
	const VkDevice device = d->handle;
	pthread_mutex_lock(&qap.lock);
	const bool ok = qap_init(d, device);
	pthread_mutex_unlock(&qap.lock);
	const unsigned idx = qap.next++ % QAP_FRAMES; // (the render thread's own)
	if (!ok)
		return VK_NULL_HANDLE;
	static PFN_vkBeginCommandBuffer cb_begin;
	static PFN_vkEndCommandBuffer cb_end;
	static PFN_vkUpdateDescriptorSets update;
	static PFN_vkCmdBeginRenderPass begin;
	static PFN_vkCmdEndRenderPass end;
	static PFN_vkCmdBindPipeline bind;
	static PFN_vkCmdBindDescriptorSets sets;
	static PFN_vkCmdSetViewport viewport;
	static PFN_vkCmdSetScissor scissor;
	static PFN_vkCmdPushConstants push;
	static PFN_vkCmdDraw draw;
	if (!draw) {
		cb_begin = F(BeginCommandBuffer);
		cb_end = F(EndCommandBuffer);
		update = F(UpdateDescriptorSets);
		begin = F(CmdBeginRenderPass);
		end = F(CmdEndRenderPass);
		bind = F(CmdBindPipeline);
		sets = F(CmdBindDescriptorSets);
		viewport = F(CmdSetViewport);
		scissor = F(CmdSetScissor);
		push = F(CmdPushConstants);
		draw = F(CmdDraw);
	}
#undef F
	const VkCommandBuffer cb = qap.cb[idx];
	const VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
	if (cb_begin(cb, &bi) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qap.pipe[linear]);
	const struct q1_veil_by veil = q1_veil_by(&qs_veil, now_ns());
	bool first = true;
	for (int k = 0; k < 2; k++) {
		const VkDescriptorImageInfo ii = {VK_NULL_HANDLE, t[k].view, t[k].layout};
		const VkWriteDescriptorSet wr = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, qap.dset[idx][k], 0, 0, 1,
		                                 VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, NULL, NULL};
		update(device, 1, &wr, 0, NULL);
		const uint32_t y0 = q1_app_row(k, eye[1]) - Q1_APP_EDGE, rows = eye[1] + 2 * Q1_APP_EDGE;
		const VkViewport v = {0, (float)y0, (float)w, (float)rows, 0, 1};
		const float grow[2] = {0, (float)Q1_APP_EDGE / (float)eye[1]};
		sets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qap.pl, 0, 1, &qap.dset[idx][k], 0, NULL);
		push(cb, qap.pl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(grow), grow);
		push(cb, qap.pl, VK_SHADER_STAGE_FRAGMENT_BIT, 4 * sizeof(float), sizeof(veil), &veil);
		viewport(cb, 0, 1, &v);
		// (in passes of 512 rows, as a stream's: Monado's warp gets the GPU between two of them, qcp_record)
		for (uint32_t y = y0; y < y0 + rows && y < h; y += 512) {
			const uint32_t left = y0 + rows - y;
			const VkRect2D area = {{0, (int32_t)y}, {w, left < 512 ? left : 512}};
			const VkRenderPassBeginInfo ri = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, first ? qap.rp : qap.rp_more, fb, area, 0, NULL};
			begin(cb, &ri, VK_SUBPASS_CONTENTS_INLINE);
			scissor(cb, 0, 1, &area);
			draw(cb, 3, 1, 0, 0);
			end(cb);
			first = false;
		}
	}
	if (over)
		qwd_record(d, cb, over);
	return cb_end(cb) == VK_SUCCESS ? cb : VK_NULL_HANDLE;
}

//! What `over` draws on a picture that vrcompositor's command buffer copied, a stream's: the command buffer to run after it, VK_NULL_HANDLE when
//! it cannot be recorded.
static VkCommandBuffer qap_over(struct device *d, const struct qwd_over *over)
{
	const VkDevice device = d->handle;
	pthread_mutex_lock(&qap.lock);
	const bool ok = qap_init(d, device);
	pthread_mutex_unlock(&qap.lock);
	const unsigned idx = qap.next++ % QAP_FRAMES;
	if (!ok || !qwd.ok)
		return VK_NULL_HANDLE;
	static PFN_vkBeginCommandBuffer cb_begin;
	static PFN_vkEndCommandBuffer cb_end;
	if (!cb_end) {
		cb_begin = (PFN_vkBeginCommandBuffer)d->gdpa(device, "vkBeginCommandBuffer");
		cb_end = (PFN_vkEndCommandBuffer)d->gdpa(device, "vkEndCommandBuffer");
	}
	const VkCommandBuffer cb = qap.cb[idx];
	const VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
	if (cb_begin(cb, &bi) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	qwd_record(d, cb, over);
	return cb_end(cb) == VK_SUCCESS ? cb : VK_NULL_HANDLE;
}
