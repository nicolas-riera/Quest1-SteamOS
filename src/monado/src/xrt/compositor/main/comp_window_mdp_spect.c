// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_spect.c: part of comp_window_mdp.c (included there, not built alone):
// the Remote Play spectator's picture.

/*
 * Remote Play spectator (docs/streaming.md). Remote Play streams Steam's X display :1 from the headset; on the Steam
 * Frame that screen shows what the headset shows. While SPECT_TRIGGER exists (q1apps makes it during a Remote Play
 * session), the left eye's render, cropped to 16:10 around the view's axis and scaled to SPECT_W x SPECT_H, goes to
 * SPECT_FILE every second vsync (36 a second), as NV12 (BT.709 full range) for q1screencast, which hands it to
 * Steam's PipeWire capture as is. Lens mode only (the layer's buffers are the undistorted eye renders). One compute
 * pass (quest1_spect_spv.h) samples the eye render (crop and bilinear scale, as a blit would), with Steam Link VR's
 * picture under it when the frame carries one (see spect_stream), and writes NV12, which
 * a buffer copy moves into cached host memory (the blob allows no cached memory for storage buffers): no
 * intermediate image, no conversion on the CPU, 1.4 MB read back instead of 3.7. It is a
 * submission of its own after the warp's, never waited for on the vsync thread: a later tick sees its fence and hands
 * the buffer to the "Quest1 spectator" thread, which copies it into the file. The file holds two frames after a
 * header that says which one is complete. Nothing of this exists while nobody asks: the objects and the file go 5 s
 * after the last request.
 */
#define SPECT_FILE "/dev/shm/quest1-spectator"
#define SPECT_W 1280
#define SPECT_H 720
// every second vsync at 72 Hz (36 a second): checked once a vsync, 1/30 s took three of them (24 a second)
#define SPECT_PERIOD_NS (U_TIME_1S_IN_NS / 45)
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

//! quest1_spect_spv.h's push constants: the crop's origin and the size of an output pixel, in source texture
//! coordinates; the output's size; red and blue swapped in what the source's view returns
struct spect_push
{
	float origin[2], scale[2];
	uint32_t w, h, swap_rb;
	uint32_t flags;  //!< SPECT_HUD, SPECT_PIC, SPECT_EMPTY
	float tan[4];    //!< the eye render's tangents: left, right, up, down
	float rot[3][4]; //!< rows: the warp's rotation, from the head of the display time into the head of the render
};
#define SPECT_HUD 1u   //!< blend the head-locked overlays (binding 2)
#define SPECT_PIC 2u   //!< Steam Link VR's picture (binding 3) under the frame, with spect_stream (binding 4)
#define SPECT_EMPTY 4u //!< the frame's buffer holds nothing (Q1D_FRAME's stream.empty): not read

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
//! the shader's uniform buffer (std140): the half's q1d_stream_half and the frame's colour work
struct spect_stream
{
	float h[3][4]; //!< rows of q1d_stream_half's h
	float uv[4], inside[4], place[4], tile[4];
	float key[4];   //!< key_lo, key_hi, key_min, key colour
	float scale[4]; //!< w: 0 linear picture, 1 sRGB, 2 sRGB and no colour work (trivial)
	float post[4];  //!< w: the floor
};

static void *
spect_thread(void *arg)
{
	struct direct_spect *S = arg;
	struct sched_param sp = {0};
	pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
	pthread_setname_np(pthread_self(), "Quest1 spectator");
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
		static int64_t since, sum;
		static uint32_t n;
		int64_t t1 = os_monotonic_get_ns();
		sum += t1 - t0;
		n++;
		if (t1 - since > 10 * (int64_t)U_TIME_1S_IN_NS) {
			if (since != 0) {
				U_LOG_W("mdp: spectator: %.1f frames/s, copy %.2f ms each", n * 1e9 / (double)(t1 - since),
				        (double)sum / n / 1e6);
			}
			since = t1;
			sum = 0;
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
	if (S->gbuf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, S->gbuf, NULL);
	if (S->gbuf_mem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, S->gbuf_mem, NULL);
	if (S->buf_mem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, S->buf_mem, NULL);
	if (S->umap != NULL) vk->vkUnmapMemory(vk->device, S->ubuf_mem);
	if (S->ubuf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, S->ubuf, NULL);
	if (S->ubuf_mem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, S->ubuf_mem, NULL);
	if (S->pipeline != VK_NULL_HANDLE) vk->vkDestroyPipeline(vk->device, S->pipeline, NULL);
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
	S->pipeline = VK_NULL_HANDLE;
	S->playout = VK_NULL_HANDLE;
	S->dpool = VK_NULL_HANDLE;
	S->set = VK_NULL_HANDLE;
	S->dsl = VK_NULL_HANDLE;
	S->sampler = VK_NULL_HANDLE;
	S->buf_mem = VK_NULL_HANDLE;
	S->buf = S->gbuf = VK_NULL_HANDLE;
	S->ubuf = VK_NULL_HANDLE;
	S->ubuf_mem = VK_NULL_HANDLE;
	S->umap = NULL;
	S->gbuf_mem = VK_NULL_HANDLE;
	S->map = S->shm = NULL;
	S->cpool = VK_NULL_HANDLE;
	S->cmd = VK_NULL_HANDLE;
	S->fence = VK_NULL_HANDLE;
	S->fd = -1;
	U_LOG_W("mdp: spectator: stopped");
}

//! Call with D->lock held: the copy's objects, the shared file and the thread. False (once) on failure.
static bool
spect_init(struct mdp_target *t, const struct direct_buf *src)
{
	struct mdp_direct *D = &t->direct;
	struct direct_spect *S = &D->spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	if (S->ready) {
		return true;
	}
	if (S->failed) {
		return false;
	}
	S->failed = true;
	S->fd = -1;
	(void)src;
	// the compute pass: the eye render (sampled, linear filter) in, the NV12 buffer out
	VkSamplerCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
	                           .magFilter = VK_FILTER_LINEAR,
	                           .minFilter = VK_FILTER_LINEAR,
	                           .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
	                           .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	                           .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	                           .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
	VkDescriptorSetLayoutBinding dslb[5] = {
	    {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
	    {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
	    {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
	    {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
	    {4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
	};
	VkDescriptorSetLayoutCreateInfo dslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	                                         .bindingCount = 5,
	                                         .pBindings = dslb};
	VkDescriptorPoolSize dps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3},
	                               {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
	                               {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
	VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
	                                   .maxSets = 1,
	                                   .poolSizeCount = 3,
	                                   .pPoolSizes = dps};
	VkPushConstantRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(struct spect_push)};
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
	                                   .pSetLayouts = &S->dsl,
	                                   .pushConstantRangeCount = 1,
	                                   .pPushConstantRanges = &pcr};
	VkShaderModuleCreateInfo smci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_spect_nv12_comp_spv),
	                                 .pCode = q1_spect_nv12_comp_spv};
	VkShaderModule sm = VK_NULL_HANDLE;
	if (vk->vkAllocateDescriptorSets(vk->device, &dsai, &S->set) != VK_SUCCESS ||
	    vk->vkCreatePipelineLayout(vk->device, &plci, NULL, &S->playout) != VK_SUCCESS ||
	    vk->vkCreateShaderModule(vk->device, &smci, NULL, &sm) != VK_SUCCESS) {
		goto fail;
	}
	VkComputePipelineCreateInfo cppci = {
	    .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
	    .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
	              .stage = VK_SHADER_STAGE_COMPUTE_BIT,
	              .module = sm,
	              .pName = "main"},
	    .layout = S->playout,
	};
	VkResult pr = vk->vkCreateComputePipelines(vk->device, VK_NULL_HANDLE, 1, &cppci, NULL, &S->pipeline);
	vk->vkDestroyShaderModule(vk->device, sm, NULL);
	if (pr != VK_SUCCESS) {
		goto fail;
	}
	VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
	                          .size = SPECT_FRAME_BYTES,
	                          .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
	                          .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	VkMemoryRequirements mr;
	if (vk->vkCreateBuffer(vk->device, &bci, NULL, &S->gbuf) != VK_SUCCESS) {
		goto fail;
	}
	vk->vkGetBufferMemoryRequirements(vk->device, S->gbuf, &mr);
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	                            .allocationSize = mr.size,
	                            .memoryTypeIndex =
	                                warp_memory_type(vk, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
	if (mai.memoryTypeIndex == UINT32_MAX || vk->vkAllocateMemory(vk->device, &mai, NULL, &S->gbuf_mem) != VK_SUCCESS ||
	    vk->vkBindBufferMemory(vk->device, S->gbuf, S->gbuf_mem, 0) != VK_SUCCESS) {
		goto fail;
	}
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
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
	bci.size = sizeof(struct spect_stream);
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
	S->failed = false;
	S->ready = true;
	U_LOG_W("mdp: spectator: %ux%u NV12 frames of the left eye to %s (%s host memory)", SPECT_W, SPECT_H, SPECT_FILE,
	        S->noncoherent ? "cached" : "coherent");
	return true;
fail:
	U_LOG_E("mdp: spectator: setup failed");
	S->ready = true; // spect_free frees what was made
	spect_free(t);
	S->failed = true;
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
	if (src->image == VK_NULL_HANDLE || src->view == VK_NULL_HANDLE || !spect_init(t, src)) {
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
	VkDescriptorBufferInfo dbi = {S->gbuf, 0, VK_WHOLE_SIZE};
	// the frame's head-locked overlays, if the warp drew some for this half (its buffer is imported and readable)
	const struct direct_buf *hud = D->latest_frame.hud >= 0 && (D->latest_frame.hud_halves & 2) ? &D->hud[D->latest_frame.hud][1] : NULL;
	if (hud != NULL && hud->view == VK_NULL_HANDLE) {
		hud = NULL;
	}
	VkDescriptorImageInfo hii = {S->sampler, hud != NULL ? hud->view : src->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	// Steam Link VR's picture under the frame (see spect_stream): the stream buffer the warp just read for this frame
	// (lens mode: every commit is a warp, which imported it and left it SHADER_READ_ONLY_OPTIMAL)
	const struct q1d_stream *st = &D->latest_frame.stream;
	const struct direct_buf *pic = st->buf >= 0 && st->buf < Q1D_STREAM_BUFS ? &D->stream[st->buf] : NULL;
	if (pic != NULL && pic->view == VK_NULL_HANDLE) {
		pic = NULL;
	}
	if (pic != NULL) {
		const struct q1d_stream_half *sh = &st->half[1];
		struct spect_stream u = {
		    .h = {{sh->h[0], sh->h[1], sh->h[2], 0}, {sh->h[3], sh->h[4], sh->h[5], 0}, {sh->h[6], sh->h[7], sh->h[8], 0}},
		    .key = {st->key_lo, st->key_hi, st->key_min, (float)st->key},
		    .scale = {st->scale[0], st->scale[1], st->scale[2], !st->srgb ? 0.0f : st->trivial ? 2.0f : 1.0f},
		    .post = {st->post[0], st->post[1], st->post[2], st->floor_},
		};
		memcpy(u.uv, sh->uv, sizeof(u.uv));
		memcpy(u.inside, sh->inside, sizeof(u.inside));
		memcpy(u.place, sh->place, sizeof(u.place));
		memcpy(u.tile, sh->tile, sizeof(u.tile));
		memcpy(S->umap, &u, sizeof(u));
	}
	VkDescriptorImageInfo pii = {S->sampler, pic != NULL ? pic->view : src->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	VkDescriptorBufferInfo ubi = {S->ubuf, 0, VK_WHOLE_SIZE};
	VkWriteDescriptorSet wds[5] = {
	    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	     .dstSet = S->set,
	     .dstBinding = 0,
	     .descriptorCount = 1,
	     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	     .pImageInfo = &dii},
	    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	     .dstSet = S->set,
	     .dstBinding = 1,
	     .descriptorCount = 1,
	     .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
	     .pBufferInfo = &dbi},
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
	vk->vkUpdateDescriptorSets(vk->device, 5, wds, 0, NULL);
	// The view returns red and blue swapped for linear BGRA inputs unless it swizzles them back (warp_import_usage:
	// only when the outputs are UBWC); UBWC inputs are RGBA (bgra 0).
	struct spect_push pc = {
	    .origin = {(float)cx / (float)D->in_w, (float)cy / (float)D->in_h},
	    .scale = {(float)cw / (float)D->in_w / SPECT_W, (float)ch / (float)D->in_h / SPECT_H},
	    .w = SPECT_W,
	    .h = SPECT_H,
	    .swap_rb = D->bgra && !D->out[0][0].ubwc,
	    .flags = (hud != NULL ? SPECT_HUD : 0) | (pic != NULL ? SPECT_PIC | (st->empty ? SPECT_EMPTY : 0) : 0),
	    .tan = {D->tan_l[1], D->tan_r[1], D->tan_u[1], D->tan_d[1]},
	};
	// the warp's rotation as a matrix (quat_rotate's): the spectator sees the frame where the panels show it, not with
	// its prediction error
	const float *q = D->spect_delta;
	float x = q[0], y = q[1], z = q[2], w = q[3];
	const float rot[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
	                         {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
	                         {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			pc.rot[i][j] = rot[i][j];
		}
	}
	vk->vkBeginCommandBuffer(cmd, &bi);
	vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S->pipeline);
	vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S->playout, 0, 1, &S->set, 0, NULL);
	vk->vkCmdPushConstants(cmd, S->playout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
	// 8x8 invocations of 4x2 pixels each
	vk->vkCmdDispatch(cmd, (SPECT_W / 4 + 7) / 8, (SPECT_H / 2 + 7) / 8, 1);
	// then to the cached host buffer, for the thread
	VkBufferMemoryBarrier bb = {
	    .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
	    .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
	    .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
	    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	    .buffer = S->gbuf,
	    .size = VK_WHOLE_SIZE,
	};
	vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 1,
	                         &bb, 0, NULL);
	VkBufferCopy bc = {0, 0, SPECT_FRAME_BYTES};
	vk->vkCmdCopyBuffer(cmd, S->gbuf, S->buf, 1, &bc);
	bb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	bb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	bb.buffer = S->buf;
	vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &bb, 0,
	                         NULL);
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
	if (!S->ready) {
		return;
	}
	if (S->submitted) {
		vk->vkWaitForFences(vk->device, 1, &S->fence, VK_TRUE, 100 * U_TIME_1MS_IN_NS);
		S->submitted = false;
		__atomic_store_n(&S->busy, 0, __ATOMIC_RELEASE); // never handed to the thread
	}
	for (int i = 0; i < 100 && __atomic_load_n(&S->busy, __ATOMIC_ACQUIRE); i++) {
		os_nanosleep(U_TIME_1MS_IN_NS); // the thread is copying it out
	}
	spect_free(t);
}
