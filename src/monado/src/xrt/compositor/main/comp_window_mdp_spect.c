// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_spect.c: part of comp_window_mdp.c (included there, not built alone):
// the Remote Play spectator's picture.

/*
 * Remote Play spectator (docs/streaming.md). Remote Play streams Steam's X display :1 from the headset; on the Steam
 * Frame that screen shows what the headset shows. While SPECT_TRIGGER exists (q1apps makes it during a Remote Play
 * session), the left eye's render, cropped to 16:10 around the view's axis and scaled to SPECT_W x SPECT_H, goes to
 * SPECT_FILE every second vsync (36 a second), as NV12 (BT.709 full range) for q1screencast, which hands it to
 * Steam's PipeWire capture as is. Lens mode only (the layer's buffers are the undistorted eye renders). Two small
 * render passes (quest1_spect_spv.h), the luma then the chroma, sample the eye render (crop and bilinear scale, as a
 * blit would), with Steam Link VR's picture under it when the frame carries one (see spect_params), and an image copy
 * moves each into cached host memory: no conversion on the CPU, 1.4 MB read back instead of 3.7. One compute pass did
 * it until 2026-12-16: 3-4 ms of GPU a frame with the stream's picture, ahead of vrcompositor's own work (the tiler
 * shades the same pixels several times faster, and the places read are interpolated). It is a
 * submission of its own after the warp's, never waited for on the vsync thread: a later tick sees its fence and hands
 * the buffer to the "Quest1 spect" thread, which copies it into the file. The file holds two frames after a
 * header that says which one is complete. Nothing of this exists while nobody asks: the objects and the file go 5 s
 * after the last request.
 */
#include "quest1_spect_map.h"

#define SPECT_FILE "/dev/shm/quest1-spectator"
#define SPECT_W 1280
#define SPECT_H 720
// every second vsync at 72 Hz (36 a second), every third at 90 (30): checked once a vsync, 1/30 s took three of them at 72
// (24 a second), and 1/45 s two of them at 90, half more work for the GPU there than at 72
#define SPECT_PERIOD_NS (U_TIME_1S_IN_NS / 40)
#define SPECT_IDLE_NS (5 * (int64_t)U_TIME_1S_IN_NS)
#define SPECT_MAGIC 0x32535051u // "QPS2" (NV12; "QPS1" was B,G,R,X)
#define SPECT_HEADER 4096
#define SPECT_FRAME_BYTES (SPECT_W * SPECT_H * 3 / 2)

//! SPECT_FILE's header; frame i (NV12: Y rows of `stride` bytes, then the U,V rows) at SPECT_HEADER + i * frame_bytes
struct spect_header
{
	uint32_t magic, width, height, stride, frame_bytes;
	uint32_t index; //!< the complete frame
	uint32_t seq;   //!< bumped (release) after each frame
};

/*
 * Steam Link VR's picture in the spectator's frame (2026-12-16, issue #101). Since 2026-12-04 Monado's warp composites
 * the picture under the frame's overlays (quest1_compose_spv.h) and vrcompositor's distortion pass no longer draws it
 * into the frame's buffer, so the spectator's copy of that buffer had no picture: the layer sent the picture back to
 * vrcompositor while a spectator session ran (/tmp/quest1-spectator). That cost the headset its frame rate (VRChat
 * streamed, the dashboard opened and closed: vrcompositor 71.6 -> 69.2-69.8 fps, GPU 43 -> 66 % busy) and the
 * spectator showed black runs of up to 0.6 s as the dashboard opened or closed and its popups came and went, already
 * black in this copy. Now the copy composites the picture as the warp does, from the frame's q1d_stream, half 1 (the
 * left eye), and the layer keeps the picture in Monado's path whatever the spectator does.
 */
//! The shader's uniform buffer (std140): the two maps of quest1_spect_map.h, the head-locked overlays' place, and the
//! picture's half with the frame's colour work (q1d_stream).
struct spect_params
{
	float frame[3][4], stream[3][4];
	float crop[4]; //!< the crop's corner and the size of an output pixel, in the frame's buffer
	float hud[4];  //!< where the head-locked overlays are in their buffer (u1 <= u0: none)
	float inside[4], place[4], tile[4];
	float key[4];   //!< key_lo, key_hi, key_min, key colour
	float scale[4]; //!< w: 0 linear picture, 1 sRGB, 2 sRGB and no colour work (trivial)
	float post[4];  //!< w: the floor
	float size[4];
};

//! the pipelines (quest1_spect_spv.h's specialization constants): the frame alone, then the picture under it by
//! [chroma key] + 2 * [empty frame]
#define SPECT_PIPE(pic, keyed, empty) ((pic) ? 1 + (keyed) + 2 * (empty) : 0)
//! the NV12 planes: luma, then U and V at half the size
static const VkFormat spect_format[2] = {VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM};
#define SPECT_PLANE_W(k) ((uint32_t)SPECT_W >> (k))
#define SPECT_PLANE_H(k) ((uint32_t)SPECT_H >> (k))

static void *
spect_thread(void *arg)
{
	struct direct_spect *S = arg;
	struct sched_param sp = {0};
	pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
	pthread_setname_np(pthread_self(), "Quest1 spect"); // (15 characters at most)
	for (;;) {
		pthread_mutex_lock(&S->mtx);
		while (!S->go) {
			pthread_cond_wait(&S->cond, &S->mtx);
		}
		S->go = false;
		pthread_mutex_unlock(&S->mtx);
		struct spect_header *hd = (struct spect_header *)S->shm;
		uint32_t i = hd->seq == 0 ? 0 : hd->index ^ 1;
		int64_t t0 = os_monotonic_get_ns();
		if (S->noncoherent) {
			VkMappedMemoryRange r = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
			                         .memory = S->buf_mem,
			                         .size = VK_WHOLE_SIZE};
			S->invalidate(S->device, 1, &r);
		}
		memcpy(S->shm + SPECT_HEADER + (size_t)i * hd->frame_bytes, S->map, hd->frame_bytes);
		uint64_t ts[2];
		static double gpu_ms;
		static int64_t since, sum;
		static uint32_t n;
		if (S->get_query(S->device, S->qp, 0, 2, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
			gpu_ms += (double)(ts[1] - ts[0]) * S->ts_period * 1e-6;
		}
		int64_t t1 = os_monotonic_get_ns();
		sum += t1 - t0;
		n++;
		if (t1 - since > 10 * (int64_t)U_TIME_1S_IN_NS) {
			if (since != 0) {
				U_LOG_W("mdp: spectator: %.1f frames/s, gpu %.2f ms, copy %.2f ms each", n * 1e9 / (double)(t1 - since),
				        gpu_ms / n, (double)sum / n / 1e6);
			}
			since = t1;
			sum = 0;
			gpu_ms = 0;
			n = 0;
		}
		__atomic_store_n(&hd->index, i, __ATOMIC_RELAXED);
		__atomic_add_fetch(&hd->seq, 1, __ATOMIC_RELEASE);
		__atomic_store_n(&S->busy, 0, __ATOMIC_RELEASE);
	}
	return NULL;
}

//! Call with D->lock held, no copy in flight (!submitted, !busy).
static void
spect_free(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	if (S->map != NULL) {
		vk->vkUnmapMemory(vk->device, S->buf_mem);
	}
	if (S->fence != VK_NULL_HANDLE) vk->vkDestroyFence(vk->device, S->fence, NULL);
	if (S->cpool != VK_NULL_HANDLE) vk->vkDestroyCommandPool(vk->device, S->cpool, NULL);
	if (S->buf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, S->buf, NULL);
	if (S->buf_mem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, S->buf_mem, NULL);
	if (S->umap != NULL) vk->vkUnmapMemory(vk->device, S->ubuf_mem);
	if (S->ubuf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, S->ubuf, NULL);
	if (S->ubuf_mem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, S->ubuf_mem, NULL);
	for (int k = 0; k < 20; k++) {
		VkPipeline *pp = &S->pipeline[k / 10][k / 5 % 2][k % 5];
		if (*pp != VK_NULL_HANDLE) vk->vkDestroyPipeline(vk->device, *pp, NULL);
		*pp = VK_NULL_HANDLE;
	}
	for (int k = 0; k < 2; k++) {
		if (S->fb[k] != VK_NULL_HANDLE) vk->vkDestroyFramebuffer(vk->device, S->fb[k], NULL);
		if (S->rp[k] != VK_NULL_HANDLE) vk->vkDestroyRenderPass(vk->device, S->rp[k], NULL);
		if (S->plane_view[k] != VK_NULL_HANDLE) vk->vkDestroyImageView(vk->device, S->plane_view[k], NULL);
		if (S->plane[k] != VK_NULL_HANDLE) vk->vkDestroyImage(vk->device, S->plane[k], NULL);
		if (S->plane_mem[k] != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, S->plane_mem[k], NULL);
		S->fb[k] = VK_NULL_HANDLE;
		S->rp[k] = VK_NULL_HANDLE;
		S->plane_view[k] = VK_NULL_HANDLE;
		S->plane[k] = VK_NULL_HANDLE;
		S->plane_mem[k] = VK_NULL_HANDLE;
	}
	if (S->qp != VK_NULL_HANDLE) vk->vkDestroyQueryPool(vk->device, S->qp, NULL);
	S->qp = VK_NULL_HANDLE;
	if (S->playout != VK_NULL_HANDLE) vk->vkDestroyPipelineLayout(vk->device, S->playout, NULL);
	if (S->dpool != VK_NULL_HANDLE) vk->vkDestroyDescriptorPool(vk->device, S->dpool, NULL);
	if (S->dsl != VK_NULL_HANDLE) vk->vkDestroyDescriptorSetLayout(vk->device, S->dsl, NULL);
	if (S->sampler != VK_NULL_HANDLE) vk->vkDestroySampler(vk->device, S->sampler, NULL);
	if (S->shm != NULL) {
		munmap(S->shm, S->shm_size);
		unlink(SPECT_FILE);
	}
	if (S->fd >= 0 && S->ready) {
		close(S->fd);
	}
	S->ready = false;
	S->playout = VK_NULL_HANDLE;
	S->dpool = VK_NULL_HANDLE;
	S->set = VK_NULL_HANDLE;
	S->dsl = VK_NULL_HANDLE;
	S->sampler = VK_NULL_HANDLE;
	S->buf_mem = VK_NULL_HANDLE;
	S->buf = VK_NULL_HANDLE;
	S->ubuf = VK_NULL_HANDLE;
	S->ubuf_mem = VK_NULL_HANDLE;
	S->umap = NULL;
	S->map = S->shm = NULL;
	S->cpool = VK_NULL_HANDLE;
	S->cmd = VK_NULL_HANDLE;
	S->fence = VK_NULL_HANDLE;
	S->fd = -1;
	U_LOG_W("mdp: spectator: stopped");
}

//! One of the NV12 planes: its image, and the render pass into it (left ready to be copied from).
static VkResult
spect_make_plane(struct vk_bundle *vk, struct direct_spect *S, int k)
{
	VkImageCreateInfo ici = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
	    .imageType = VK_IMAGE_TYPE_2D,
	    .format = spect_format[k],
	    .extent = {SPECT_PLANE_W(k), SPECT_PLANE_H(k), 1},
	    .mipLevels = 1,
	    .arrayLayers = 1,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .tiling = VK_IMAGE_TILING_OPTIMAL,
	    .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
	};
	VkResult r = vk->vkCreateImage(vk->device, &ici, NULL, &S->plane[k]);
	if (r != VK_SUCCESS) {
		return r;
	}
	VkMemoryRequirements mr;
	vk->vkGetImageMemoryRequirements(vk->device, S->plane[k], &mr);
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	                            .allocationSize = mr.size,
	                            .memoryTypeIndex =
	                                warp_memory_type(vk, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
	if (mai.memoryTypeIndex == UINT32_MAX) {
		return VK_ERROR_OUT_OF_DEVICE_MEMORY;
	}
	r = vk->vkAllocateMemory(vk->device, &mai, NULL, &S->plane_mem[k]);
	if (r == VK_SUCCESS) r = vk->vkBindImageMemory(vk->device, S->plane[k], S->plane_mem[k], 0);
	VkImageViewCreateInfo ivci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
	                              .image = S->plane[k],
	                              .viewType = VK_IMAGE_VIEW_TYPE_2D,
	                              .format = spect_format[k],
	                              .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	if (r == VK_SUCCESS) r = vk->vkCreateImageView(vk->device, &ivci, NULL, &S->plane_view[k]);
	VkAttachmentDescription ad = {.format = spect_format[k],
	                              .samples = VK_SAMPLE_COUNT_1_BIT,
	                              .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, // every pixel is drawn
	                              .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
	                              .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                              .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
	                              .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	                              .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
	VkAttachmentReference ar = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	VkSubpassDescription sp = {
	    .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ar};
	VkSubpassDependency dep = {.srcSubpass = 0,
	                           .dstSubpass = VK_SUBPASS_EXTERNAL,
	                           .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
	                           .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
	                           .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
	                           .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
	VkRenderPassCreateInfo rpci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
	                               .attachmentCount = 1,
	                               .pAttachments = &ad,
	                               .subpassCount = 1,
	                               .pSubpasses = &sp,
	                               .dependencyCount = 1,
	                               .pDependencies = &dep};
	if (r == VK_SUCCESS) r = vk->vkCreateRenderPass(vk->device, &rpci, NULL, &S->rp[k]);
	VkFramebufferCreateInfo fbci = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
	                                .renderPass = S->rp[k],
	                                .attachmentCount = 1,
	                                .pAttachments = &S->plane_view[k],
	                                .width = SPECT_PLANE_W(k),
	                                .height = SPECT_PLANE_H(k),
	                                .layers = 1};
	if (r == VK_SUCCESS) r = vk->vkCreateFramebuffer(vk->device, &fbci, NULL, &S->fb[k]);
	return r;
}

//! The copy's objects, the shared file and the thread. On a thread of its own (spect_start): it compiles shaders and
//! takes memory, and on the vsync thread it held the panels 87 ms as a session started (worn, 2026-12-16).
static bool
spect_init(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct direct_spect *S = &D->spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	S->failed_ns = os_monotonic_get_ns();
	S->fd = -1;
	// the passes: the eye render (sampled, linear filter) and the rest in, the NV12 planes out
	VkSamplerCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
	                           .magFilter = VK_FILTER_LINEAR,
	                           .minFilter = VK_FILTER_LINEAR,
	                           .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
	                           .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	                           .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	                           .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
	VkDescriptorSetLayoutBinding dslb[4] = {
	    {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	    {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	    {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	    {4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	};
	VkDescriptorSetLayoutCreateInfo dslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	                                         .bindingCount = 4,
	                                         .pBindings = dslb};
	VkDescriptorPoolSize dps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
	VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
	                                   .maxSets = 1,
	                                   .poolSizeCount = 2,
	                                   .pPoolSizes = dps};
	if (vk->vkCreateSampler(vk->device, &sci, NULL, &S->sampler) != VK_SUCCESS ||
	    vk->vkCreateDescriptorSetLayout(vk->device, &dslci, NULL, &S->dsl) != VK_SUCCESS ||
	    vk->vkCreateDescriptorPool(vk->device, &dpci, NULL, &S->dpool) != VK_SUCCESS) {
		goto fail;
	}
	VkDescriptorSetAllocateInfo dsai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
	                                    .descriptorPool = S->dpool,
	                                    .descriptorSetCount = 1,
	                                    .pSetLayouts = &S->dsl};
	VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
	                                   .setLayoutCount = 1,
	                                   .pSetLayouts = &S->dsl};
	VkShaderModuleCreateInfo vsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_spect_vert_spv),
	                                 .pCode = q1_spect_vert_spv};
	VkShaderModuleCreateInfo fsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_spect_frag_spv),
	                                 .pCode = q1_spect_frag_spv};
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	VkResult pr = vk->vkAllocateDescriptorSets(vk->device, &dsai, &S->set);
	if (pr == VK_SUCCESS) pr = vk->vkCreatePipelineLayout(vk->device, &plci, NULL, &S->playout);
	if (pr == VK_SUCCESS) pr = vk->vkCreateShaderModule(vk->device, &vsci, NULL, &vs);
	if (pr == VK_SUCCESS) pr = vk->vkCreateShaderModule(vk->device, &fsci, NULL, &fs);
	for (int k = 0; k < 2 && pr == VK_SUCCESS; k++) {
		pr = spect_make_plane(vk, S, k);
	}
	VkSpecializationMapEntry me[6];
	for (uint32_t k = 0; k < 6; k++) {
		me[k] = (VkSpecializationMapEntry){k, k * (uint32_t)sizeof(VkBool32), sizeof(VkBool32)};
	}
	VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
	                                             .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
	                                             .polygonMode = VK_POLYGON_MODE_FILL,
	                                             .cullMode = VK_CULL_MODE_NONE,
	                                             .lineWidth = 1.0f};
	VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
	                                           .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
	VkPipelineColorBlendAttachmentState cba = {.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
	                                                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};
	VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
	                                          .attachmentCount = 1,
	                                          .pAttachments = &cba};
	VkDynamicState dy[1] = {VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo dsci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
	                                         .dynamicStateCount = 1,
	                                         .pDynamicStates = dy};
	for (int n = 0; n < 20 && pr == VK_SUCCESS; n++) {
		const int plane = n / 10, over = n / 5 % 2, k = n % 5;
		// PIC, KEYED, EMPTY (SPECT_PIPE), SWAP: the view returns red and blue swapped for linear BGRA inputs unless it
		// swizzles them back (warp_import_usage: only when the outputs are UBWC); UBWC inputs are RGBA (bgra 0). HUD,
		// CHROMA
		VkBool32 sv[6] = {k > 0, k > 0 && ((k - 1) & 1), k > 0 && ((k - 1) & 2), D->bgra && !D->out[0][0].ubwc, over, plane};
		VkSpecializationInfo spi = {6, me, sizeof(sv), sv};
		VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &spi},
		};
		VkViewport vp = {0, 0, (float)SPECT_PLANE_W(plane), (float)SPECT_PLANE_H(plane), 0, 1};
		VkPipelineViewportStateCreateInfo vps = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		                                         .viewportCount = 1,
		                                         .pViewports = &vp,
		                                         .scissorCount = 1};
		VkGraphicsPipelineCreateInfo gpci = {
		    .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		    .stageCount = 2,
		    .pStages = st,
		    .pVertexInputState = &vi,
		    .pInputAssemblyState = &ia,
		    .pViewportState = &vps,
		    .pRasterizationState = &rs,
		    .pMultisampleState = &ms,
		    .pColorBlendState = &cb,
		    .pDynamicState = &dsci,
		    .layout = S->playout,
		    .renderPass = S->rp[plane],
		};
		pr = vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &S->pipeline[plane][over][k]);
	}
	if (vs != VK_NULL_HANDLE) vk->vkDestroyShaderModule(vk->device, vs, NULL);
	if (fs != VK_NULL_HANDLE) vk->vkDestroyShaderModule(vk->device, fs, NULL);
	VkQueryPoolCreateInfo qpci = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
	                              .queryCount = 2};
	if (pr != VK_SUCCESS || vk->vkCreateQueryPool(vk->device, &qpci, NULL, &S->qp) != VK_SUCCESS) {
		goto fail;
	}
	S->get_query = vk->vkGetQueryPoolResults;
	S->ts_period = vk->features.timestamp_period;
	VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
	                          .size = SPECT_FRAME_BYTES,
	                          .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
	                          .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	VkMemoryRequirements mr;
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	if (vk->vkCreateBuffer(vk->device, &bci, NULL, &S->buf) != VK_SUCCESS) {
		goto fail;
	}
	vk->vkGetBufferMemoryRequirements(vk->device, S->buf, &mr);
	// the thread reads it: cached memory if there is (uncached reads are several times slower). The Adreno 540
	// blob's HOST_CACHED|HOST_COHERENT type is write-combined in fact (CPU reads ~220 MB/s, 28 ms a frame here); its
	// cached non-coherent one reads at ~4 GB/s (docs/performance.md), so that one first, invalidated before each read.
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = UINT32_MAX;
	S->device = vk->device;
	S->invalidate = (PFN_vkInvalidateMappedMemoryRanges)vk->vkGetDeviceProcAddr(vk->device,
	                                                                           "vkInvalidateMappedMemoryRanges");
	for (uint32_t i = 0; S->invalidate != NULL && i < vk->device_memory_props.memoryTypeCount; i++) {
		VkMemoryPropertyFlags f = vk->device_memory_props.memoryTypes[i].propertyFlags;
		if ((mr.memoryTypeBits & (1u << i)) && (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
		    (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) && !(f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
			mai.memoryTypeIndex = i;
			S->noncoherent = true;
			break;
		}
	}
	if (mai.memoryTypeIndex == UINT32_MAX) {
		S->noncoherent = false;
		mai.memoryTypeIndex = warp_memory_type(vk, mr.memoryTypeBits,
		                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
		                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
		                                           VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
	}
	if (mai.memoryTypeIndex == UINT32_MAX) {
		mai.memoryTypeIndex = warp_memory_type(vk, mr.memoryTypeBits,
		                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	}
	void *map = NULL;
	if (mai.memoryTypeIndex == UINT32_MAX || vk->vkAllocateMemory(vk->device, &mai, NULL, &S->buf_mem) != VK_SUCCESS ||
	    vk->vkBindBufferMemory(vk->device, S->buf, S->buf_mem, 0) != VK_SUCCESS ||
	    vk->vkMapMemory(vk->device, S->buf_mem, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS) {
		goto fail;
	}
	S->map = map;
	// the picture's parameters, written by the vsync thread before each copy (none is in flight then)
	bci.size = sizeof(struct spect_params);
	bci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
	if (vk->vkCreateBuffer(vk->device, &bci, NULL, &S->ubuf) != VK_SUCCESS) {
		goto fail;
	}
	vk->vkGetBufferMemoryRequirements(vk->device, S->ubuf, &mr);
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = warp_memory_type(vk, mr.memoryTypeBits,
	                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	void *umap = NULL;
	if (mai.memoryTypeIndex == UINT32_MAX || vk->vkAllocateMemory(vk->device, &mai, NULL, &S->ubuf_mem) != VK_SUCCESS ||
	    vk->vkBindBufferMemory(vk->device, S->ubuf, S->ubuf_mem, 0) != VK_SUCCESS ||
	    vk->vkMapMemory(vk->device, S->ubuf_mem, 0, VK_WHOLE_SIZE, 0, &umap) != VK_SUCCESS) {
		goto fail;
	}
	S->umap = umap;
	VkCommandPoolCreateInfo cpci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
	                                .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
	                                .queueFamilyIndex = vk->main_queue->family_index};
	VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	if (vk->vkCreateCommandPool(vk->device, &cpci, NULL, &S->cpool) != VK_SUCCESS ||
	    vk->vkCreateFence(vk->device, &fci, NULL, &S->fence) != VK_SUCCESS) {
		goto fail;
	}
	VkCommandBufferAllocateInfo cbai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
	                                    .commandPool = S->cpool,
	                                    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
	                                    .commandBufferCount = 1};
	if (vk->vkAllocateCommandBuffers(vk->device, &cbai, &S->cmd) != VK_SUCCESS) {
		goto fail;
	}
	uint32_t frame_bytes = SPECT_FRAME_BYTES;
	S->shm_size = SPECT_HEADER + 2 * (size_t)frame_bytes;
	S->fd = open(SPECT_FILE, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (S->fd < 0 || fchmod(S->fd, 0644) != 0 || ftruncate(S->fd, (off_t)S->shm_size) != 0) {
		goto fail;
	}
	S->shm = mmap(NULL, S->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, S->fd, 0);
	if (S->shm == MAP_FAILED) {
		S->shm = NULL;
		goto fail;
	}
	struct spect_header *hd = (struct spect_header *)S->shm;
	*hd = (struct spect_header){SPECT_MAGIC, SPECT_W, SPECT_H, SPECT_W, frame_bytes, 0, 0};
	if (!S->thread_running) {
		pthread_mutex_init(&S->mtx, NULL);
		pthread_cond_init(&S->cond, NULL);
		pthread_t th;
		if (pthread_create(&th, NULL, spect_thread, S) != 0) {
			goto fail;
		}
		pthread_detach(th);
		S->thread_running = true;
	}
	S->failed_ns = 0;
	S->ready = true; // seen by the vsync thread once `initing` falls (spect_init_thread)
	U_LOG_W("mdp: spectator: %ux%u NV12 frames of the left eye to %s (%s host memory)", SPECT_W, SPECT_H, SPECT_FILE,
	        S->noncoherent ? "cached" : "coherent");
	return true;
fail:
	U_LOG_E("mdp: spectator: setup failed");
	S->ready = true; // spect_free frees what was made
	spect_free(t);
	S->failed_ns = os_monotonic_get_ns();
	return false;
}

static void *
spect_init_thread(void *arg)
{
	struct mdp_target *t = arg;
	struct sched_param sp = {0};
	pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
	pthread_setname_np(pthread_self(), "Quest1 spect up");
	spect_init(t);
	__atomic_store_n(&t->direct.spect.initing, 0, __ATOMIC_RELEASE);
	return NULL;
}

//! Vsync thread, D->lock held, `initing` 0: true when the copy's objects are there, else has them made.
static bool
spect_start(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	if (S->ready || (S->failed_ns != 0 && os_monotonic_get_ns() - S->failed_ns < MDP_AGAIN_NS)) {
		return S->ready;
	}
	__atomic_store_n(&S->initing, 1, __ATOMIC_RELAXED);
	pthread_t th;
	if (pthread_create(&th, NULL, spect_init_thread, t) != 0) {
		__atomic_store_n(&S->initing, 0, __ATOMIC_RELAXED);
		S->failed_ns = os_monotonic_get_ns();
		return false;
	}
	pthread_detach(th);
	return false;
}

/*!
 * Vsync thread, D->lock held, after a warp's commit: the spectator's copy (see above). Its cost on this thread: a
 * fence status, and every 33 ms the recording and submission of one command buffer.
 */
static void
spect_tick(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct direct_spect *S = &D->spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	int64_t now = os_monotonic_get_ns();
	if (__atomic_load_n(&S->initing, __ATOMIC_ACQUIRE)) {
		return;
	}
	if (S->submitted && vk->vkGetFenceStatus(vk->device, S->fence) == VK_SUCCESS) {
		vk->vkResetFences(vk->device, 1, &S->fence);
		S->submitted = false;
		pthread_mutex_lock(&S->mtx);
		S->go = true;
		pthread_cond_signal(&S->cond);
		pthread_mutex_unlock(&S->mtx);
	}
	bool want = __atomic_load_n(&mdp_files.spect, __ATOMIC_RELAXED) && D->lens && D->latest >= 0;
	bool busy = __atomic_load_n(&S->busy, __ATOMIC_ACQUIRE);
	if (!want) {
		if (S->ready && !S->submitted && !busy && now - S->want_ns > SPECT_IDLE_NS) {
			spect_free(t);
		}
		return;
	}
	S->want_ns = now;
	if (S->submitted || busy || now - S->last_ns < SPECT_PERIOD_NS) {
		return;
	}
	const struct direct_buf *src = &D->buf[D->latest][1]; // half 1: the left eye's view
	if (src->image == VK_NULL_HANDLE || src->view == VK_NULL_HANDLE || !spect_start(t)) {
		return;
	}
	S->last_ns = now;

	// a 16:10 crop around the view's axis (its tangents: half 1 is view 0), as wide as the render allows
	float ax = -D->tan_l[1] / (D->tan_r[1] - D->tan_l[1]);
	float ay = D->tan_u[1] / (D->tan_u[1] - D->tan_d[1]);
	int32_t cw = (int32_t)D->in_w, ch = (int32_t)((int64_t)D->in_w * SPECT_H / SPECT_W);
	if (ch > (int32_t)D->in_h) {
		ch = (int32_t)D->in_h;
		cw = (int32_t)((int64_t)ch * SPECT_W / SPECT_H);
	}
	int32_t cx = (int32_t)(ax * (float)D->in_w) - cw / 2, cy = (int32_t)(ay * (float)D->in_h) - ch / 2;
	cx = cx < 0 ? 0 : cx + cw > (int32_t)D->in_w ? (int32_t)D->in_w - cw : cx;
	cy = cy < 0 ? 0 : cy + ch > (int32_t)D->in_h ? (int32_t)D->in_h - ch : cy;

	vk->vkResetCommandPool(vk->device, S->cpool, 0);
	VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
	                               .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
	VkCommandBuffer cmd = S->cmd;
	// the source as the warp left it (SHADER_READ_ONLY_OPTIMAL, read by shaders): sampled the same way, no barrier.
	// The set is free: the last pass using it has finished (!submitted).
	VkDescriptorImageInfo dii = {S->sampler, src->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	// the frame's head-locked overlays, if the warp drew some for this half (its buffer is imported and readable)
	const struct direct_buf *hud = D->latest_frame.hud >= 0 && (D->latest_frame.hud_halves & 2) ? &D->hud[D->latest_frame.hud][1] : NULL;
	if (hud != NULL && hud->view == VK_NULL_HANDLE) {
		hud = NULL;
	}
	VkDescriptorImageInfo hii = {S->sampler, hud != NULL ? hud->view : src->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	// Steam Link VR's picture under the frame (see spect_params): the stream buffer the warp just read for this frame
	// (lens mode: every commit is a warp, which imported it and left it SHADER_READ_ONLY_OPTIMAL)
	const struct q1d_stream *st = &D->latest_frame.stream;
	const int32_t from = st->half[1].none ? -1 : st->half[1].own_buf != 0 ? (int32_t)st->half[1].own_buf - 1 : st->buf;
	const struct direct_buf *pic = st->buf >= 0 && from >= 0 && from < Q1D_STREAM_BUFS ? &D->stream[from] : NULL;
	if (pic != NULL && pic->view == VK_NULL_HANDLE) {
		pic = NULL;
	}
	struct spect_params u = {
	    .crop = {(float)cx / (float)D->in_w, (float)cy / (float)D->in_h, (float)cw / (float)D->in_w / SPECT_W,
	             (float)ch / (float)D->in_h / SPECT_H},
	    .size = {SPECT_W, SPECT_H},
	};
	if (hud != NULL) {
		memcpy(u.hud, D->latest_frame.hud_rect[1], sizeof(u.hud));
	}
	// the warp's rotation as a matrix (quat_rotate's): the spectator sees the frame where the panels show it, not with
	// its prediction error
	const float *q = D->spect_delta;
	float x = q[0], y = q[1], z = q[2], w = q[3];
	const float rot[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
	                         {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
	                         {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
	const float tan[4] = {D->tan_l[1], D->tan_r[1], D->tan_u[1], D->tan_d[1]};
	struct spect_map fm, sm = {0};
	spect_map_frame(u.crop, u.crop + 2, tan, rot, &fm);
	if (pic != NULL) {
		const struct q1d_stream_half *sh = &st->half[1];
		spect_map_stream(&fm, sh->h, sh->uv, &sm);
		memcpy(u.inside, sh->inside, sizeof(u.inside));
		memcpy(u.place, sh->place, sizeof(u.place));
		memcpy(u.tile, sh->tile, sizeof(u.tile));
		memcpy(u.key, (float[4]){st->key_lo, st->key_hi, st->key_min, (float)st->key}, sizeof(u.key));
		memcpy(u.scale, (float[4]){st->scale[0], st->scale[1], st->scale[2], !st->srgb ? 0.0f : st->trivial ? 2.0f : 1.0f},
		       sizeof(u.scale));
		memcpy(u.post, (float[4]){st->post[0], st->post[1], st->post[2], st->floor_}, sizeof(u.post));
	}
	for (int i = 0; i < 3; i++) {
		memcpy(u.frame[i], fm.m[i], sizeof(fm.m[i]));
		memcpy(u.stream[i], sm.m[i], sizeof(sm.m[i]));
	}
	memcpy(S->umap, &u, sizeof(u));
	const bool keyed = pic != NULL && st->key >= 1 && st->key <= 6;
	const int pipe = SPECT_PIPE(pic != NULL, keyed, st->empty != 0);
	// the pixels the head-locked overlays can touch, out to even ones (chroma), with two around
	int hx0 = 0, hy0 = 0, hx1 = 0, hy1 = 0;
	if (u.hud[2] > u.hud[0] && u.hud[3] > u.hud[1]) {
		hx0 = (int)(fmaxf((u.hud[0] - u.crop[0]) / u.crop[2] - 2, 0)) & ~1;
		hy0 = (int)(fmaxf((u.hud[1] - u.crop[1]) / u.crop[3] - 2, 0)) & ~1;
		hx1 = ((int)(fminf(fmaxf((u.hud[2] - u.crop[0]) / u.crop[2] + 2, 0), SPECT_W)) + 1) & ~1;
		hy1 = ((int)(fminf(fmaxf((u.hud[3] - u.crop[1]) / u.crop[3] + 2, 0), SPECT_H)) + 1) & ~1;
	}
	VkDescriptorImageInfo pii = {S->sampler, pic != NULL ? pic->view : src->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	VkDescriptorBufferInfo ubi = {S->ubuf, 0, VK_WHOLE_SIZE};
	VkWriteDescriptorSet wds[4] = {
	    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	     .dstSet = S->set,
	     .dstBinding = 0,
	     .descriptorCount = 1,
	     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	     .pImageInfo = &dii},
	    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	     .dstSet = S->set,
	     .dstBinding = 2,
	     .descriptorCount = 1,
	     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	     .pImageInfo = &hii},
	    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	     .dstSet = S->set,
	     .dstBinding = 3,
	     .descriptorCount = 1,
	     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	     .pImageInfo = &pii},
	    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	     .dstSet = S->set,
	     .dstBinding = 4,
	     .descriptorCount = 1,
	     .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
	     .pBufferInfo = &ubi},
	};
	vk->vkUpdateDescriptorSets(vk->device, 4, wds, 0, NULL);
	vk->vkBeginCommandBuffer(cmd, &bi);
	vk->vkCmdResetQueryPool(cmd, S->qp, 0, 2);
	vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, S->qp, 0);
	vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S->playout, 0, 1, &S->set, 0, NULL);
	for (int k = 0; k < 2; k++) {
		const VkRect2D all = {{0, 0}, {SPECT_PLANE_W(k), SPECT_PLANE_H(k)}};
		VkRenderPassBeginInfo rpbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		                              .renderPass = S->rp[k],
		                              .framebuffer = S->fb[k],
		                              .renderArea = all};
		vk->vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
		vk->vkCmdSetScissor(cmd, 0, 1, &all);
		vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S->pipeline[k][0][pipe]);
		vk->vkCmdDraw(cmd, 3, 1, 0, 0);
		if (hx1 > hx0 && hy1 > hy0) {
			const VkRect2D over = {{hx0 >> k, hy0 >> k}, {(uint32_t)(hx1 - hx0) >> k, (uint32_t)(hy1 - hy0) >> k}};
			vk->vkCmdSetScissor(cmd, 0, 1, &over);
			vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S->pipeline[k][1][pipe]);
			vk->vkCmdDraw(cmd, 3, 1, 0, 0);
		}
		vk->vkCmdEndRenderPass(cmd);
	}
	// to the cached host buffer, for the thread
	for (int k = 0; k < 2; k++) {
		VkBufferImageCopy bic = {.bufferOffset = k * (VkDeviceSize)SPECT_W * SPECT_H,
		                         .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
		                         .imageExtent = {SPECT_PLANE_W(k), SPECT_PLANE_H(k), 1}};
		vk->vkCmdCopyImageToBuffer(cmd, S->plane[k], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, S->buf, 1, &bic);
	}
	VkBufferMemoryBarrier bb = {
	    .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
	    .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
	    .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
	    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	    .buffer = S->buf,
	    .size = VK_WHOLE_SIZE,
	};
	vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &bb, 0,
	                         NULL);
	vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, S->qp, 1);
	vk->vkEndCommandBuffer(cmd);
	VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
	vk_queue_lock(vk->main_queue);
	VkResult r = vk->vkQueueSubmit(vk->main_queue->queue, 1, &si, S->fence);
	vk_queue_unlock(vk->main_queue);
	if (r != VK_SUCCESS) {
		U_LOG_E("mdp: spectator: vkQueueSubmit: %d", r);
		return;
	}
	S->submitted = true;
	__atomic_store_n(&S->busy, 1, __ATOMIC_RELEASE);
}

//! Call with D->lock held, before the warp's objects go: the spectator's, once no copy is in flight.
static void
spect_stop(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	for (int i = 0; i < 2000 && __atomic_load_n(&S->initing, __ATOMIC_ACQUIRE); i++) {
		os_nanosleep(U_TIME_1MS_IN_NS); // spect_init_thread uses the device
	}
	if (!S->ready) {
		return;
	}
	if (S->submitted) {
		vk->vkWaitForFences(vk->device, 1, &S->fence, VK_TRUE, U_TIME_1S_IN_NS);
		S->submitted = false;
		__atomic_store_n(&S->busy, 0, __ATOMIC_RELEASE); // never handed to the thread
	}
	// The thread is copying it out: until it is done, however long (a normal thread, late when the headset swaps). It reads
	// the mapping that spect_free takes away, and always clears busy.
	while (__atomic_load_n(&S->busy, __ATOMIC_ACQUIRE)) {
		os_nanosleep(U_TIME_1MS_IN_NS);
	}
	spect_free(t);
}
