// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_spect.c: part of comp_window_mdp.c (included there, not built alone):
// the Remote Play spectator's picture.

/*
 * Remote Play spectator (docs/streaming.md, "The spectator's picture drawn into the encoder's memory"). A Remote Play stream from the headset
 * shows what its wearer sees. While SPECT_TRIGGER exists, the left eye's picture, cropped to 16:9 around the view's axis and scaled to
 * SPECT_W x SPECT_H, is drawn as NV12 (BT.709 full range) about 30 times a second (quest1_spect_pace.h), from what the warp has just shown: the
 * frame, re-projected as on the panels, with Steam Link VR's or an app's picture under it, a panel left out of it, and the head-locked
 * overlays.
 *
 * - The vsync thread only notes what to draw (spect_tick, after the warp's commit): a copy of the frame's description and a reference on
 *   each buffer. Vulkan and everything else is the "Quest1 spect" thread's, on a device of its own (quest1_spect_gpu.h).
 * - vrcompositor's image that is read stays Monado's until the GPU is done with it (direct_spect::hold): the pass no longer runs before all
 *   of vrcompositor's work, so nothing else keeps the next frame out of it.
 * - The picture goes straight into a buffer that the video encoder reads (quest1_spect_proto.h): no copy at all. Until 2026-12-24 it was drawn
 *   as two planes on the warp's own queue, before everybody's work, copied by the GPU, copied into a file here and out of it in Steam.
 * - Without that client (another capture, q1screencast's; Monado restarted in the middle of a session) it goes to SPECT_FILE as before,
 *   two frames after a header that says which one is complete.
 *
 * Nothing of this exists while nobody asks: the thread sleeps, and what it made goes SPECT_IDLE_NS after the last request. But for the shaders:
 * they are compiled ahead, once for each version of them and of the driver (SPECT_CACHE_FILE).
 */

#define SPECT_FILE "/dev/shm/quest1-spectator"
#define SPECT_IDLE_NS (5 * (int64_t)U_TIME_1S_IN_NS)
//! The encoder's connection comes just after the first request: SPECT_FILE only when there is none by then
#define SPECT_FILE_AFTER_NS ((int64_t)U_TIME_1S_IN_NS)
//! The shaders as compiled (quest1_spect_cache.h). Without them they are compiled that long after Monado's start, nobody asking: a session
//! that has to do it shows nothing until then
#define SPECT_CACHE_DIR "/var/cache/quest1-monado"
#define SPECT_CACHE_FILE SPECT_CACHE_DIR "/spectator.pcache"
#define SPECT_AHEAD_MS 60000
#define SPECT_MAGIC 0x32535051u // "QPS2" (NV12; "QPS1" was B,G,R,X)
#define SPECT_HEADER 4096
#define SPECT_FRAME_BYTES (SPECT_W * SPECT_H * 3 / 2)
#define SPECT_USAGE                                                                                                            \
	(AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY)
//! gralloc's flag of a buffer in the GPU's own tiles
#define PRIV_FLAGS_TILE_RENDERED 0x02000000

//! SPECT_FILE's header; frame i (NV12: Y rows of `stride` bytes, then the U,V rows) at SPECT_HEADER + i * frame_bytes
struct spect_header
{
	uint32_t magic, width, height, stride, frame_bytes;
	uint32_t index; //!< the complete frame
	uint32_t seq;   //!< bumped (release) after each frame
};

/*
 * The thread's buffers.
 */

//! An AHardwareBuffer as an image of the spectator's device: one that is sampled, or with `rows` one to draw into
static bool
spect_import(struct direct_spect *S, AHardwareBuffer *ahb, uint32_t w, uint32_t h, bool swap_rb, uint32_t rows, struct spect_image *m)
{
	struct spect_gpu *G = &S->gpu;
	const struct spect_vk *vk = &G->vk;
	PFN_vkGetAndroidHardwareBufferPropertiesANDROID get_props =
	    (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vk->GetDeviceProcAddr(G->dev, "vkGetAndroidHardwareBufferPropertiesANDROID");
	VkAndroidHardwareBufferPropertiesANDROID props = {.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
	*m = (struct spect_image){0};
	if (get_props == NULL || get_props(G->dev, ahb, &props) != VK_SUCCESS || props.memoryTypeBits == 0) {
		return false;
	}
	const VkExternalMemoryImageCreateInfo ext = {
	    .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
	    .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
	};
	VkImageCreateInfo ici = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
	    .pNext = &ext,
	    .imageType = VK_IMAGE_TYPE_2D,
	    .format = VK_FORMAT_R8G8B8A8_UNORM,
	    .extent = {w, h, 1},
	    .mipLevels = 1,
	    .arrayLayers = 1,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .tiling = VK_IMAGE_TILING_OPTIMAL,
	    // (the sources as the warp takes them, warp_import)
	    .usage = rows > 0 ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
	};
	VkResult r = vk->CreateImage(G->dev, &ici, NULL, &m->image);
	if (r != VK_SUCCESS && rows == 0) {
		ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
		r = vk->CreateImage(G->dev, &ici, NULL, &m->image);
	}
	if (r != VK_SUCCESS) {
		m->image = VK_NULL_HANDLE;
		return false;
	}
	const VkImportAndroidHardwareBufferInfoANDROID imp = {
	    .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, .buffer = ahb};
	const VkMemoryDedicatedAllocateInfo ded = {
	    .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .pNext = &imp, .image = m->image};
	const VkMemoryAllocateInfo mai = {
	    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	    .pNext = &ded,
	    .allocationSize = props.allocationSize,
	    .memoryTypeIndex = (uint32_t)__builtin_ctz(props.memoryTypeBits),
	};
	if (vk->AllocateMemory(G->dev, &mai, NULL, &m->mem) != VK_SUCCESS) {
		m->mem = VK_NULL_HANDLE;
	}
	if (m->mem == VK_NULL_HANDLE || vk->BindImageMemory(G->dev, m->image, m->mem, 0) != VK_SUCCESS ||
	    !spect_image_view(G, m, VK_FORMAT_R8G8B8A8_UNORM, swap_rb, w, rows)) {
		spect_image_free(G, m);
		return false;
	}
	return true;
}

//! A panel's texture (as warp_import_page): `fd` is the driver's when this is true, else still the caller's
static bool
spect_import_page(struct direct_spect *S, const struct q1d_tex *tex, uint32_t w, uint32_t h, int fd, struct spect_image *m)
{
	struct spect_gpu *G = &S->gpu;
	const struct spect_vk *vk = &G->vk;
	const VkFormat format = tex->format == VK_FORMAT_R8G8B8A8_SRGB   ? VK_FORMAT_R8G8B8A8_UNORM
	                        : tex->format == VK_FORMAT_B8G8R8A8_SRGB ? VK_FORMAT_B8G8R8A8_UNORM
	                                                                 : VK_FORMAT_UNDEFINED;
	*m = (struct spect_image){0};
	const VkExternalMemoryImageCreateInfo ext = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
	                                             .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	const VkImageCreateInfo ici = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
	    .pNext = &ext,
	    .flags = tex->flags,
	    .imageType = VK_IMAGE_TYPE_2D,
	    .format = format,
	    .extent = {w, h, 1},
	    .mipLevels = tex->mips,
	    .arrayLayers = 1,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .tiling = VK_IMAGE_TILING_OPTIMAL,
	    .usage = tex->usage,
	};
	if (format == VK_FORMAT_UNDEFINED || fd < 0 || vk->CreateImage(G->dev, &ici, NULL, &m->image) != VK_SUCCESS) {
		m->image = VK_NULL_HANDLE;
		return false;
	}
	VkMemoryRequirements mr;
	vk->GetImageMemoryRequirements(G->dev, m->image, &mr);
	const VkImportMemoryFdInfoKHR imp = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
	                                     .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, .fd = fd};
	const VkMemoryDedicatedAllocateInfo ded = {
	    .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .pNext = &imp, .image = m->image};
	const VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &ded, .allocationSize = mr.size,
	                                  .memoryTypeIndex = tex->memory_type};
	if (mr.size != tex->memory_size || vk->AllocateMemory(G->dev, &mai, NULL, &m->mem) != VK_SUCCESS) {
		m->mem = VK_NULL_HANDLE;
		spect_image_free(G, m);
		return false;
	}
	// (the descriptor is the driver's from here on: a page that fails now is not asked for again)
	if (vk->BindImageMemory(G->dev, m->image, m->mem, 0) != VK_SUCCESS || !spect_image_view(G, m, format, false, w, 0)) {
		spect_image_free(G, m);
	}
	return true;
}

static void
spect_forget(struct direct_spect *S, struct spect_cached *c)
{
	spect_image_free(&S->gpu, &c->img);
	if (c->ahb != NULL) {
		AHardwareBuffer_release(c->ahb);
	}
	*c = (struct spect_cached){0};
}

//! The sources not read for a while go: the layer has others now, and these hold their memory.
static void
spect_forget_old(struct direct_spect *S, int64_t now)
{
	for (int k = 0; k < SPECT_CACHED; k++) {
		if ((S->cache[k].ahb != NULL || S->cache[k].page != 0) && now - S->cache[k].used_ns > 2 * (int64_t)U_TIME_1S_IN_NS) {
			spect_forget(S, &S->cache[k]);
		}
	}
}

//! A free place of the cache, else the one read longest ago
static struct spect_cached *
spect_place(struct direct_spect *S)
{
	struct spect_cached *old = &S->cache[0];
	for (int k = 0; k < SPECT_CACHED; k++) {
		if (S->cache[k].ahb == NULL && S->cache[k].page == 0) {
			return &S->cache[k];
		}
		old = S->cache[k].used_ns < old->used_ns ? &S->cache[k] : old;
	}
	spect_forget(S, old);
	return old;
}

//! The image of one of the request's buffers. The cache holds a reference on each, so none's address becomes another's.
static const struct spect_image *
spect_source(struct direct_spect *S, const struct spect_ref *b, int64_t now)
{
	if (b->ahb == NULL) {
		return NULL;
	}
	for (int k = 0; k < SPECT_CACHED; k++) {
		if (S->cache[k].ahb == b->ahb) {
			S->cache[k].used_ns = now;
			return &S->cache[k].img;
		}
	}
	struct spect_cached *c = spect_place(S);
	if (!spect_import(S, b->ahb, b->w, b->h, S->req.swap_rb, 0, &c->img)) {
		return NULL;
	}
	AHardwareBuffer_acquire(b->ahb);
	c->ahb = b->ahb;
	c->used_ns = now;
	return &c->img;
}

static const struct spect_image *
spect_page_source(struct direct_spect *S, int64_t now)
{
	struct spect_request *q = &S->req;
	if (q->page_tex.id == 0) {
		return NULL;
	}
	for (int k = 0; k < SPECT_CACHED; k++) {
		if (S->cache[k].page == q->page_tex.id) {
			S->cache[k].used_ns = now;
			return S->cache[k].img.view != VK_NULL_HANDLE ? &S->cache[k].img : NULL;
		}
	}
	if (q->page_fd < 0) {
		return NULL; // (forgotten since it was asked for: the next request brings it)
	}
	struct spect_cached *c = spect_place(S);
	if (spect_import_page(S, &q->page_tex, q->page_w, q->page_h, q->page_fd, &c->img)) {
		q->page_fd = -1;
	}
	c->page = q->page_tex.id; // (one that cannot be read is remembered too)
	c->used_ns = now;
	if (c->img.view == VK_NULL_HANDLE) {
		U_LOG_E("mdp: spectator: cannot read a panel's texture: vrcompositor draws the panels while it runs");
		__atomic_store_n(&S->page_failed, 1, __ATOMIC_RELAXED);
		return NULL;
	}
	return &c->img;
}

/*
 * Where the pictures go.
 */

static void
spect_file_close(struct direct_spect *S);

//! The client is gone, and its buffers with it (the encoder's own references on them stay until it closes)
static void
spect_client_drop(struct direct_spect *S)
{
	for (int k = 0; k < SPECT_POOL; k++) {
		spect_image_free(&S->gpu, &S->given[k].img);
		if (S->given[k].ahb != NULL) {
			AHardwareBuffer_release(S->given[k].ahb);
		}
		S->given[k] = (struct spect_given){0};
	}
	spect_pool_drop(&S->pool);
}

//! The client said how it wants its frames: buffers of that shape for it
static void
spect_client_serve(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	const struct spect_msg *m = &S->pool.shape;
	const uint32_t rows = m->stride > 0 ? (m->bytes + m->stride - 1) / m->stride : 0;
	int fds[SPECT_POOL];
	bool ok = spect_shape_ok(m, SPECT_W, SPECT_H);
	for (int k = 0; k < SPECT_POOL && ok; k++) {
		AHardwareBuffer_Desc d = {.width = SPECT_TW, .height = rows, .layers = 1, .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
		                          .usage = SPECT_USAGE};
		if (AHardwareBuffer_allocate(&d, &S->given[k].ahb) != 0) {
			S->given[k].ahb = NULL;
			ok = false;
			break;
		}
		AHardwareBuffer_describe(S->given[k].ahb, &d);
		const mdp_native_handle *nh = t->get_native_handle(S->given[k].ahb);
		fds[k] = nh->data[0];
		// rows one after the other, as the encoder reads them: not in the GPU's own order
		ok = d.stride == SPECT_TW && ((uint32_t)nh->data[3] & (PRIV_FLAGS_UBWC_ALIGNED | PRIV_FLAGS_TILE_RENDERED)) == 0;
	}
	if (spect_pool_give(&S->pool, ok ? fds : NULL)) {
		U_LOG_W("mdp: spectator: %ux%u NV12 straight into the encoder's memory (%d buffers of %u rows, U and V from row %u)", m->width,
		        m->height, SPECT_POOL, rows, m->uv_row);
		spect_file_close(S);
	} else {
		U_LOG_E("mdp: spectator: no buffers for the encoder (%ux%u, stride %u, U and V from row %u, %u bytes): through %s", m->width,
		        m->height, m->stride, m->uv_row, m->bytes, SPECT_FILE);
		spect_client_drop(S);
	}
}

static void
spect_file_close(struct direct_spect *S)
{
	struct spect_file *F = &S->file;
	if (F->map != NULL) {
		S->gpu.vk.DestroyBuffer(S->gpu.dev, F->buf, NULL);
		S->gpu.vk.FreeMemory(S->gpu.dev, F->mem, NULL);
	}
	spect_image_free(&S->gpu, &F->target);
	if (F->shm != NULL) {
		munmap(F->shm, F->size);
		unlink(SPECT_FILE);
	}
	*F = (struct spect_file){0};
}

static bool
spect_file_open(struct direct_spect *S)
{
	struct spect_file *F = &S->file;
	if (F->shm != NULL) {
		return true;
	}
	if (!spect_target_make(&S->gpu, SPECT_TW, SPECT_H * 3 / 2, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &F->target) ||
	    !spect_buffer_make(&S->gpu, SPECT_FRAME_BYTES, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, &F->buf, &F->mem, &F->map, &F->invalidate)) {
		spect_file_close(S);
		return false;
	}
	F->size = SPECT_HEADER + 2 * (size_t)SPECT_FRAME_BYTES;
	int fd = open(SPECT_FILE, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	void *p = MAP_FAILED;
	if (fd >= 0 && fchmod(fd, 0644) == 0 && ftruncate(fd, (off_t)F->size) == 0) {
		p = mmap(NULL, F->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	}
	close_fd(&fd);
	if (p == MAP_FAILED) {
		spect_file_close(S);
		return false;
	}
	F->shm = p;
	*(struct spect_header *)p = (struct spect_header){SPECT_MAGIC, SPECT_W, SPECT_H, SPECT_W, SPECT_FRAME_BYTES, 0, 0};
	U_LOG_W("mdp: spectator: %ux%u NV12 frames of the left eye to %s (%s host memory)", SPECT_W, SPECT_H, SPECT_FILE,
	        F->invalidate ? "cached" : "coherent");
	return true;
}

//! The picture the GPU has copied to F->buf into the file
static void
spect_file_publish(struct direct_spect *S)
{
	struct spect_file *F = &S->file;
	struct spect_header *hd = (struct spect_header *)F->shm;
	const uint32_t i = hd->seq == 0 ? 0 : hd->index ^ 1;
	if (F->invalidate) {
		const VkMappedMemoryRange r = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = F->mem, .size = VK_WHOLE_SIZE};
		S->gpu.vk.InvalidateMappedMemoryRanges(S->gpu.dev, 1, &r);
	}
	memcpy(F->shm + SPECT_HEADER + (size_t)i * hd->frame_bytes, F->map, hd->frame_bytes);
	__atomic_store_n(&hd->index, i, __ATOMIC_RELAXED);
	__atomic_add_fetch(&hd->seq, 1, __ATOMIC_RELEASE);
}

/*
 * The thread.
 */

//! The device and all that is on it. The client's buffers stay its own: imported again when the pictures go on.
static void
spect_close(struct direct_spect *S)
{
	if (S->gpu.dev == VK_NULL_HANDLE) {
		return;
	}
	for (int k = 0; k < SPECT_CACHED; k++) {
		spect_forget(S, &S->cache[k]);
	}
	for (int k = 0; k < SPECT_POOL; k++) {
		spect_image_free(&S->gpu, &S->given[k].img);
	}
	spect_file_close(S);
	spect_gpu_close(&S->gpu);
	U_LOG_W("mdp: spectator: stopped");
}

//! What the compiled shaders depend on
static uint64_t
spect_cache_key(struct vk_bundle *vk)
{
	VkPhysicalDeviceProperties p;
	vk->vkGetPhysicalDeviceProperties(vk->physical_device, &p);
	uint64_t h = spect_cache_hash(0, p.pipelineCacheUUID, sizeof(p.pipelineCacheUUID));
	h = spect_cache_hash(h, &p.driverVersion, sizeof(p.driverVersion));
	h = spect_cache_hash(h, q1_spect_vert_spv, sizeof(q1_spect_vert_spv));
	h = spect_cache_hash(h, q1_spect_ctrls_frag_spv, sizeof(q1_spect_ctrls_frag_spv));
	return spect_cache_hash(h, q1_spect_frag_spv, sizeof(q1_spect_frag_spv));
}

static bool
spect_compiled(struct mdp_target *t)
{
	size_t size;
	void *data = spect_cache_read(SPECT_CACHE_FILE, spect_cache_key(&t->base.c->base.vk), &size);
	free(data);
	return data != NULL;
}

static void
spect_open(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	const int64_t t0 = os_monotonic_get_ns();
	const uint64_t key = spect_cache_key(vk);
	size_t size = 0, size_now = 0;
	void *compiled = spect_cache_read(SPECT_CACHE_FILE, key, &size);
	struct sched_param sp = {0};
	if (compiled == NULL) {
		pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp); // (compiles shaders)
	}
	const bool ok = spect_gpu_open(&S->gpu, vk->vkGetInstanceProcAddr, vk->instance, vk->physical_device, compiled, size);
	if (ok && compiled == NULL) {
		void *data = spect_gpu_compiled(&S->gpu, &size_now);
		if (!spect_cache_write(SPECT_CACHE_DIR, SPECT_CACHE_FILE, key, data, size_now)) {
			U_LOG_W("mdp: spectator: its compiled shaders are not kept (%zu bytes): %s", size_now, strerror(errno));
		}
		free(data);
	}
	free(compiled);
	sp.sched_priority = MDP_SPECT_RT_PRIO;
	pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
	S->failed_ns = ok ? 0 : os_monotonic_get_ns();
	__atomic_store_n(&S->page_failed, 0, __ATOMIC_RELAXED);
	if (ok) {
		U_LOG_W("mdp: spectator: ready in %.0f ms (%s), on the GPU %s", (double)(os_monotonic_get_ns() - t0) / 1e6,
		        size_now != 0 ? "shaders compiled" : "shaders kept", S->gpu.high ? "beside vrcompositor" : "below vrcompositor");
	} else {
		U_LOG_E("mdp: spectator: setup failed");
	}
}

static void
spect_count(struct direct_spect *S, double gpu_ms, int64_t took, bool direct)
{
	struct spect_stats *s = &S->stats;
	const int64_t now = os_monotonic_get_ns();
	s->n++;
	s->gpu_ms += gpu_ms;
	s->took += took;
	if (now - s->since > 10 * (int64_t)U_TIME_1S_IN_NS) {
		if (s->since != 0) {
			U_LOG_W("mdp: spectator: %.1f frames/s, gpu %.2f ms, copy %.2f ms each (%s)", s->n * 1e9 / (double)(now - s->since),
			        s->gpu_ms / s->n, (double)s->took / s->n / 1e6, direct ? "the encoder's memory" : "file");
		}
		*s = (struct spect_stats){.since = now};
	}
}

//! Draws what the vsync thread asked for. The image it reads is given back as soon as the GPU is done with it.
static void
spect_run(struct direct_spect *S)
{
	const struct spect_request *q = &S->req;
	const int64_t now = os_monotonic_get_ns();
	struct spect_draw d = {.params = q->params, .keyed = q->keyed, .baked = q->baked, .empty = q->empty};
	memcpy(d.hud, q->hud_rect, sizeof(d.hud));
	d.src[SPECT_FRAME] = spect_source(S, &q->src[SPECT_FRAME], now);
	d.src[SPECT_HUD] = spect_source(S, &q->src[SPECT_HUD], now);
	d.src[SPECT_PIC] = spect_source(S, &q->src[SPECT_PIC], now);
	d.src[SPECT_ROOM] = spect_source(S, &q->src[SPECT_ROOM], now);
	if (d.src[SPECT_ROOM] == NULL && ((unsigned)d.params.key[3] & 8u)) {
		d.params.key[3] -= 8.0f; // (its buffer could not be opened: no room behind the picture)
	}
	d.src[SPECT_PAGE] = spect_page_source(S, now);
	d.ctrls = spect_source(S, &q->ctrls, now);
	memcpy(d.ctrls_map, q->ctrls_map, sizeof(d.ctrls_map));
	memcpy(d.ctrls_rows, q->ctrls_rows, sizeof(d.ctrls_rows));
	memcpy(d.ctrls_rect, q->ctrls_rect, sizeof(d.ctrls_rect));
	d.page = &q->page;
	if (d.src[SPECT_FRAME] == NULL || (q->src[SPECT_PIC].ahb != NULL && d.src[SPECT_PIC] == NULL)) {
		static int logged;
		if (logged++ < 4) {
			U_LOG_E("mdp: spectator: cannot read a buffer of the layer's");
		}
		return;
	}
	const int k = spect_pool_take(&S->pool);
	const bool direct = S->pool.given;
	const struct spect_image *to = NULL;
	if (direct && k >= 0) {
		struct spect_given *g = &S->given[k];
		const uint32_t rows = (S->pool.shape.bytes + S->pool.shape.stride - 1) / S->pool.shape.stride;
		if (g->img.image == VK_NULL_HANDLE && !spect_import(S, g->ahb, SPECT_TW, rows, false, rows, &g->img)) {
			U_LOG_E("mdp: spectator: cannot draw into the encoder's memory: through %s", SPECT_FILE);
			spect_client_drop(S);
			return;
		}
		to = &g->img;
	} else if (!direct && spect_file_open(S)) {
		to = &S->file.target;
	}
	if (to == NULL) {
		return;
	}
	double ms = 0;
	VkResult r = spect_gpu_draw(&S->gpu, &d, to, direct ? S->pool.shape.uv_row : SPECT_H, direct ? VK_NULL_HANDLE : S->file.buf);
	if (r == VK_SUCCESS) {
		do { // (however long: it reads vrcompositor's image, which nobody may have meanwhile)
			r = spect_gpu_wait(&S->gpu, U_TIME_1S_IN_NS, &ms);
		} while (r == VK_TIMEOUT);
	}
	__atomic_store_n(&S->hold, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&S->hold_pic, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&S->hold_ctrls, 0, __ATOMIC_RELEASE);
	const int64_t t0 = os_monotonic_get_ns();
	if (direct) {
		spect_pool_done(&S->pool, k, r == VK_SUCCESS);
	} else if (r == VK_SUCCESS) {
		spect_file_publish(S);
	}
	if (r != VK_SUCCESS) { // (the context is gone, or the memory: made anew after MDP_AGAIN_NS)
		U_LOG_E("mdp: spectator: the GPU: %d", r);
		spect_close(S);
		S->failed_ns = os_monotonic_get_ns();
		return;
	}
	spect_count(S, ms, os_monotonic_get_ns() - t0, direct);
}

//! The request's references go, whatever became of it.
static void
spect_request_end(struct direct_spect *S)
{
	for (int k = 0; k < SPECT_SOURCES; k++) {
		if (S->req.src[k].ahb != NULL) {
			AHardwareBuffer_release(S->req.src[k].ahb);
		}
		S->req.src[k].ahb = NULL;
	}
	if (S->req.ctrls.ahb != NULL) {
		AHardwareBuffer_release(S->req.ctrls.ahb);
	}
	S->req.ctrls.ahb = NULL;
	close_fd(&S->req.page_fd);
	__atomic_store_n(&S->hold, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&S->hold_pic, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&S->hold_ctrls, 0, __ATOMIC_RELEASE);
}

//! The client's packets, a new client. One at a time: Steam has one encoder, and the newer one is the one in use.
static void
spect_client(struct mdp_target *t, bool new_one)
{
	struct direct_spect *S = &t->direct.spect;
	if (new_one) {
		const int fd = accept4(S->listen_fd, NULL, NULL, SOCK_CLOEXEC);
		if (fd >= 0) {
			spect_client_drop(S);
			S->pool.sock = fd;
		}
	}
	if (S->pool.sock < 0) {
		return;
	}
	switch (spect_pool_read(&S->pool)) {
	case SPECT_POOL_HELLO: spect_client_serve(t); break;
	case SPECT_POOL_GONE:
		U_LOG_W("mdp: spectator: the encoder left");
		spect_client_drop(S);
		break;
	default: break;
	}
}

static void *
spect_thread(void *arg)
{
	struct mdp_target *t = arg;
	struct direct_spect *S = &t->direct.spect;
	// Its 0.3 ms of CPU a picture come after every other real-time thread's and before the rest: a picture that starts late keeps
	// vrcompositor's image longer. Not on the Wi-Fi's CPU (device/holo-cpuset.sh).
	const struct sched_param sp = {.sched_priority = MDP_SPECT_RT_PRIO};
	pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
	pthread_setname_np(pthread_self(), "Quest1 spect"); // (15 characters at most)
	cpu_set_t big;
	CPU_ZERO(&big);
	for (int c = 4; c < 7; c++) {
		CPU_SET(c, &big);
	}
	pthread_setaffinity_np(pthread_self(), sizeof(big), &big);
	bool ahead = true; // see to it that the shaders are compiled before somebody waits for them
	while (!__atomic_load_n(&S->quit, __ATOMIC_ACQUIRE)) {
		bool asked = false;
		struct pollfd p[3] = {{S->wake_fd, POLLIN, 0}, {S->listen_fd, POLLIN, 0}, {S->pool.sock, POLLIN, 0}};
		const int n = poll(p, 3, S->gpu.dev != VK_NULL_HANDLE ? 1000 : ahead ? SPECT_AHEAD_MS : -1);
		// (Monado's own device is made after this thread has started: not looked at before this)
		if (ahead && (n == 0 || S->gpu.dev != VK_NULL_HANDLE)) {
			ahead = false;
			if (S->gpu.dev == VK_NULL_HANDLE && t->base.c->base.vk.physical_device != VK_NULL_HANDLE && !spect_compiled(t)) {
				spect_open(t); // (closed again below: nobody wants pictures)
			}
		}
		if (p[0].revents != 0) {
			uint64_t n;
			(void)!read(S->wake_fd, &n, sizeof(n));
		}
		if (p[1].revents != 0 || p[2].revents != 0) {
			spect_client(t, p[1].revents != 0);
		}
		if (__atomic_load_n(&S->state, __ATOMIC_ACQUIRE) == SPECT_ASKED) {
			asked = true;
			if (S->gpu.dev != VK_NULL_HANDLE) {
				spect_run(S);
				spect_forget_old(S, os_monotonic_get_ns());
			}
			spect_request_end(S);
		}
		if (__atomic_exchange_n(&S->forget, 0, __ATOMIC_ACQUIRE)) {
			for (int k = 0; k < SPECT_CACHED; k++) {
				spect_forget(S, &S->cache[k]);
			}
		}
		const int64_t now = os_monotonic_get_ns(), want = __atomic_load_n(&S->want_ns, __ATOMIC_RELAXED);
		if (want == 0 || now - want > SPECT_IDLE_NS) {
			spect_close(S);
			S->first_ns = 0;
		} else {
			S->first_ns = S->first_ns != 0 ? S->first_ns : now;
			if (S->gpu.dev == VK_NULL_HANDLE && (S->failed_ns == 0 || now - S->failed_ns > MDP_AGAIN_NS)) {
				spect_open(t);
			}
		}
		// what the vsync thread may ask for
		bool room = S->pool.sock < 0 && S->first_ns != 0 && now - S->first_ns > SPECT_FILE_AFTER_NS;
		for (int k = 0; S->pool.given && k < SPECT_POOL; k++) {
			room |= S->pool.owner[k] == SPECT_OURS;
		}
		__atomic_store_n(&S->ready, S->gpu.dev != VK_NULL_HANDLE && room, __ATOMIC_RELAXED);
		if (asked) { // (never otherwise: a request may have come since it was looked at)
			__atomic_store_n(&S->state, SPECT_IDLE, __ATOMIC_RELEASE);
		}
	}
	spect_client_drop(S);
	spect_close(S);
	return NULL;
}

//! As the target is made: the socket and the thread, which sleeps until somebody asks.
static void
spect_start(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	spect_pool_init(&S->pool);
	S->req.page_fd = -1;
	S->wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	S->listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	const struct sockaddr_un a = {AF_UNIX, SPECT_SOCKET};
	unlink(SPECT_SOCKET);
	if (S->listen_fd >= 0 && (bind(S->listen_fd, (const struct sockaddr *)&a, sizeof(a)) != 0 || listen(S->listen_fd, 1) != 0)) {
		U_LOG_W("mdp: spectator: cannot listen on %s: %s", SPECT_SOCKET, strerror(errno));
		close_fd(&S->listen_fd);
	}
	chmod(SPECT_SOCKET, 0777); // Steam runs as another user
	S->running = S->wake_fd >= 0 && pthread_create(&S->thread, NULL, spect_thread, t) == 0;
	if (!S->running) {
		U_LOG_E("mdp: spectator: no thread: Remote Play shows no picture");
	}
}

static void
spect_wake(struct direct_spect *S)
{
	const uint64_t one = 1;
	(void)!write(S->wake_fd, &one, sizeof(one));
}

//! Call with D->lock held. vrcompositor is gone, with 100 MB of buffers that the cache would keep until the next ones: at a time when
//! SteamVR starts anew, which needs them.
static void
spect_layer_gone(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	if (S->running) {
		__atomic_store_n(&S->forget, 1, __ATOMIC_RELEASE);
		spect_wake(S);
	}
}

static void
spect_quit(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	if (S->running) {
		__atomic_store_n(&S->quit, 1, __ATOMIC_RELEASE);
		spect_wake(S);
		pthread_join(S->thread, NULL);
		S->running = false;
	}
	close_fd(&S->wake_fd);
	if (S->listen_fd >= 0) {
		close_fd(&S->listen_fd);
		unlink(SPECT_SOCKET);
	}
}

/*
 * The vsync thread.
 */

static void
spect_ref(struct direct_spect *S, enum spect_source s, const struct direct_buf *b, uint32_t w, uint32_t h)
{
	AHardwareBuffer_acquire(b->ahb);
	S->req.src[s] = (struct spect_ref){b->ahb, w, h};
}

//! What the warp has just shown, as a request (`state` is SPECT_IDLE: it is this thread's). Call with D->lock held.
static bool
spect_ask(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct direct_spect *S = &D->spect;
	struct spect_request *q = &S->req;
	const struct direct_frame *f = &D->latest_frame;
	const struct direct_buf *src = &D->buf[D->latest][1]; // half 1: the left eye's view
	if (src->ahb == NULL || D->in_w == 0 || D->in_h == 0) {
		return false;
	}
	// a 16:9 crop around the view's axis (its tangents: half 1 is view 0), as wide as the render allows
	const float ax = -D->tan_l[1] / (D->tan_r[1] - D->tan_l[1]);
	const float ay = D->tan_u[1] / (D->tan_u[1] - D->tan_d[1]);
	int32_t cw = (int32_t)D->in_w, ch = (int32_t)((int64_t)D->in_w * SPECT_H / SPECT_W);
	if (ch > (int32_t)D->in_h) {
		ch = (int32_t)D->in_h;
		cw = (int32_t)((int64_t)ch * SPECT_W / SPECT_H);
	}
	int32_t cx = (int32_t)(ax * (float)D->in_w) - cw / 2, cy = (int32_t)(ay * (float)D->in_h) - ch / 2;
	cx = cx < 0 ? 0 : cx + cw > (int32_t)D->in_w ? (int32_t)D->in_w - cw : cx;
	cy = cy < 0 ? 0 : cy + ch > (int32_t)D->in_h ? (int32_t)D->in_h - ch : cy;
	q->params = (struct spect_params){
	    .crop = {(float)cx / (float)D->in_w, (float)cy / (float)D->in_h, (float)cw / (float)D->in_w / SPECT_W,
	             (float)ch / (float)D->in_h / SPECT_H},
	};
	q->swap_rb = D->bgra;
	q->keyed = q->empty = false;
	spect_ref(S, SPECT_FRAME, src, D->in_w, D->in_h);

	// the frame's head-locked overlays, if the warp drew some for this half
	memset(q->hud_rect, 0, sizeof(q->hud_rect));
	if (f->hud >= 0 && (f->hud_halves & 2) && D->hud[f->hud][1].ahb != NULL) {
		spect_hud_rect(f->hud_rect[1], q->params.crop, q->hud_rect);
		spect_ref(S, SPECT_HUD, &D->hud[f->hud][1], D->in_w, D->in_h);
	}
	// the warp's rotation as a matrix (quat_rotate's): the spectator sees the frame where the panels show it, not with
	// its prediction error
	const float *r = D->spect_delta;
	const float x = r[0], y = r[1], z = r[2], w = r[3];
	const float rot[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
	                         {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
	                         {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
	const float tan[4] = {D->tan_l[1], D->tan_r[1], D->tan_u[1], D->tan_d[1]};
	struct spect_map fm, sm = {0};
	spect_map_frame(q->params.crop, q->params.crop + 2, tan, rot, &fm);
	// Steam Link VR's picture under the frame, an app's, or the surroundings of SteamVR's home: as the warp composites it
	const struct q1d_stream *st = &f->stream;
	const struct q1d_stream_half *sh = &st->half[1];
	const int32_t from = st->buf < 0 || sh->none ? -1 : sh->own_buf != 0 ? (int32_t)sh->own_buf - 1 : st->buf;
	if (from >= 0 && from < Q1D_STREAM_BUFS && D->stream[from].ahb != NULL) {
		spect_ref(S, SPECT_PIC, &D->stream[from], D->stream[from].w, D->stream[from].h);
		spect_map_stream(&fm, sh->h, sh->uv, &sm);
		memcpy(q->params.inside, sh->inside, sizeof(q->params.inside));
		memcpy(q->params.place, sh->place, sizeof(q->params.place));
		memcpy(q->params.tile, sh->tile, sizeof(q->params.tile));
		memcpy(q->params.key, (float[4]){st->key_lo, st->key_hi, st->key_min, (float)st->key}, sizeof(q->params.key));
		memcpy(q->params.scale,
		       (float[4]){st->scale[0], st->scale[1], st->scale[2], !st->srgb ? 0.0f : st->trivial ? 2.0f : 1.0f},
		       sizeof(q->params.scale));
		memcpy(q->params.post, (float[4]){st->post[0], st->post[1], st->post[2], st->floor_}, sizeof(q->params.post));
		q->keyed = st->key >= 1 && st->key <= 6;
		q->baked = q->keyed && st->baked;
		q->empty = st->empty != 0;
		const uint32_t room = sh->room; // behind the keyed picture, when the layer drew it apart
		if (q->keyed && room >= 1 && room <= Q1D_STREAM_BUFS && D->stream[room - 1].ahb != NULL) {
			spect_ref(S, SPECT_ROOM, &D->stream[room - 1], D->stream[room - 1].w, D->stream[room - 1].h);
			q->params.key[3] += 8.0f;
		}
	}
	for (int i = 0; i < 3; i++) {
		memcpy(q->params.frame[i], fm.m[i], sizeof(fm.m[i]));
		memcpy(q->params.stream[i], sm.m[i], sizeof(sm.m[i]));
	}
	// the controllers, left out of it (quest1_ctrls.h)
	if (D->ctrls_show && D->stream[D->ctrls.buf].ahb != NULL) {
		const struct direct_buf *b = &D->stream[D->ctrls.buf];
		const float to[4] = {0, 0.5f, 1, 1}; // (half 1's part)
		float h[9], used[4];
		struct spect_map cm;
		q1_ctrls_h(f->q, D->ctrls.q, tan, h);
		spect_map_stream(&fm, h, to, &cm);
		for (int i = 0; i < 3; i++) {
			memcpy(q->ctrls_map[i], cm.m[i], sizeof(cm.m[i]));
		}
		q->ctrls_rows[0] = 0.5f + 0.5f / (float)b->h;
		q->ctrls_rows[1] = 1.0f - 0.5f / (float)b->h;
		if (q1_ctrls_bounds(D->ctrls.cells[1], (float)D->in_w, (float)D->in_h, used)) {
			spect_hud_rect(used, q->params.crop, q->ctrls_rect); // (drawn for the head of this very picture, or nearly)
			AHardwareBuffer_acquire(b->ahb);
			q->ctrls = (struct spect_ref){b->ahb, b->w, b->h};
		}
	}
	// a panel left out of the frame (quest1_page.h)
	q->page_tex.id = 0;
	const uint32_t place = f->page.place;
	if (place >= 1 && place <= Q1D_PAGES && D->page[place - 1].tex.id != 0 && f->page.half[1].rect[2] > f->page.half[1].rect[0]) {
		const struct direct_page *p = &D->page[place - 1];
		q->page = f->page.half[1];
		q->page_tex = p->tex;
		q->page_w = p->w;
		q->page_h = p->h;
		bool known = false; // (the thread's cache is this one's to read while it is idle)
		for (int k = 0; k < SPECT_CACHED; k++) {
			known |= S->cache[k].page == p->tex.id;
		}
		q->page_fd = known ? -1 : fcntl(p->spect_fd, F_DUPFD_CLOEXEC, 0);
	}
	return true;
}

/*!
 * Vsync thread, D->lock held, after a warp's commit: a picture for the spectator, when one is due (see above).
 */
static void
spect_tick(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct direct_spect *S = &D->spect;
	if (!S->running || !__atomic_load_n(&mdp_files.spect, __ATOMIC_RELAXED) || !D->lens || D->latest < 0) {
		return;
	}
	const int64_t now = os_monotonic_get_ns();
	__atomic_store_n(&S->want_ns, now, __ATOMIC_RELAXED);
	// (a stream's pictures that come by themselves: each vsync has a new one, and vrcompositor's frames are every other or third as meant)
	const bool live = D->latest_frame.stream.buf >= 0 && D->latest_frame.stream.live;
	const bool due = spect_due(&S->pace, __atomic_load_n(&mdp_refresh.hz, __ATOMIC_RELAXED), D->fresh || live);
	if (__atomic_load_n(&S->state, __ATOMIC_ACQUIRE) != SPECT_IDLE) {
		return; // the last one is still drawn
	}
	if (!__atomic_load_n(&S->ready, __ATOMIC_RELAXED)) {
		if (now - S->woken_ns > 100 * (int64_t)U_TIME_1MS_IN_NS) { // (it has things to make, or waits for the encoder)
			S->woken_ns = now;
			spect_wake(S);
		}
		return;
	}
	if (!due || !spect_ask(t)) {
		return;
	}
	spect_made(&S->pace);
	__atomic_store_n(&S->hold, D->latest + 1, __ATOMIC_RELAXED);
	__atomic_store_n(&S->hold_pic, live ? D->latest_frame.stream.buf + 1 : 0, __ATOMIC_RELAXED);
	__atomic_store_n(&S->hold_ctrls, S->req.ctrls.ahb != NULL ? (int)D->ctrls.buf + 1 : 0, __ATOMIC_RELAXED);
	__atomic_store_n(&S->state, SPECT_ASKED, __ATOMIC_RELEASE);
	spect_wake(S);
}
