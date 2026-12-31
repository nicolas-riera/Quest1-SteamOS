// quest1_wsi_x11_swapchains.c: part of quest1_wsi_x11.c (included there, not built alone): the present thread,
// swapchain creation and destruction, acquire and present.

// The memory for the first image of Steam's windows that have shown nothing yet: one for all of a size. Most of them never show anything
// (unused_let_go), and the image that each has acquired cannot be freed. At its first present a window is one that shows something: that frame
// goes out, then the swapchain is out of date, and the next one of that window has memory of its own.
static struct parked {
	struct dev *d;
	VkDeviceSize size;
	uint32_t type;
	VkDeviceMemory mem;
	unsigned users;
	struct parked *next;
} *parkeds; // under g_lock

//! Gives sc's first image a part in that memory.
static VkResult park(struct swapchain *sc, const VkMemoryAllocateInfo *mai, VkDeviceMemory *out)
{
	VkResult r = VK_SUCCESS;
	pthread_mutex_lock(&g_lock);
	struct parked *p = parkeds;
	while (p && (p->d != sc->d || p->size != mai->allocationSize || p->type != mai->memoryTypeIndex))
		p = p->next;
	if (!p) {
		p = calloc(1, sizeof(*p));
		r = p ? sc->d->AllocateMemory(sc->d->device, mai, NULL, &p->mem) : VK_ERROR_OUT_OF_HOST_MEMORY;
		if (r == VK_SUCCESS) {
			p->d = sc->d;
			p->size = mai->allocationSize;
			p->type = mai->memoryTypeIndex;
			p->next = parkeds;
			parkeds = p;
		} else {
			free(p);
		}
	}
	if (r == VK_SUCCESS) {
		p->users++;
		sc->parked = p;
		*out = p->mem;
	}
	pthread_mutex_unlock(&g_lock);
	return r;
}

//! Frees the memory of image i, or this swapchain's part in the shared one.
static void free_image_memory(struct swapchain *sc, uint32_t i)
{
	struct img *im = &sc->img[i];
	struct parked *p = i == 0 ? sc->parked : NULL;
	if (p) {
		sc->parked = NULL;
		pthread_mutex_lock(&g_lock);
		const int last = --p->users == 0;
		for (struct parked **pp = &parkeds; last && *pp; pp = &(*pp)->next)
			if (*pp == p) {
				*pp = p->next;
				break;
			}
		pthread_mutex_unlock(&g_lock);
		if (last) {
			sc->d->FreeMemory(sc->d->device, p->mem, NULL);
			free(p);
		}
	} else if (im->mem) {
		sc->d->FreeMemory(sc->d->device, im->mem, NULL);
	}
	im->mem = VK_NULL_HANDLE;
}

// A swapchain that never presented, and whose window is gone: nothing can show its images any more. Steam's browser process makes three of
// 1280x800 at each restart of SteamVR, acquires one image of each, presents none and keeps them: 35 MB of GPU memory each time, which
// no swap takes (27 images, 106 MB, on 2026-12-27). The images that the app has not acquired give their memory back: it may not touch
// them, and gets no other, since an acquire says out of date from here on. One that it did acquire stays, as it may still draw into
// it. The VkImages stay too: the app has their handles. Called and returns with sc->m held.
static void unused_let_go(struct swapchain *sc)
{
	pthread_mutex_unlock(&sc->m);
	const int gone = window_exists(sc->win) == 0;
	pthread_mutex_lock(&sc->m);
	if (!gone || sc->tail || !sc->given || sc->quit)
		return;
	sc->out_of_date = 1;
	sc->let_go = 1;
	sc->watched = 0;
	uint32_t freed = 0;
	for (uint32_t i = 0; i < sc->n; i++) {
		if (sc->img[i].state != IMG_FREE)
			continue;
		free_image_memory(sc, i);
		freed++;
	}
	LOG("swapchain %ux%u: nothing presented and window 0x%x is gone, the memory of %u of its %u images is given back\n",
	    sc->extent.width, sc->extent.height, sc->win, freed, sc->n);
}

static void *present_thread(void *arg)
{
	struct swapchain *sc = arg;
	struct dev *d = sc->d;
	wsi_thread_alloc_init();
	pthread_mutex_lock(&sc->m);
	for (;;) {
		while (sc->head == sc->tail && !sc->quit) {
			if (!sc->watched || sc->tail) {
				pthread_cond_wait(&sc->cv, &sc->m);
				continue;
			}
			struct timespec t;
			clock_gettime(CLOCK_MONOTONIC, &t);
			t.tv_sec += WATCH_S;
			if (pthread_cond_timedwait(&sc->cv, &sc->m, &t) == ETIMEDOUT)
				unused_let_go(sc);
		}
		if (sc->head == sc->tail)
			break;
		uint32_t i = sc->fifo[sc->head % MAX_IMAGES];
		sc->head++;
		pthread_mutex_unlock(&sc->m);

		struct img *im = &sc->img[i];
		wait_fence_steps(d, im->fence, 0);
		if (sc->exportable && !sc->direct && !sc->out_of_date)
			direct_try(sc);
		if (sc->direct && !sc->out_of_date && im->wrote_x) {
			// q1apps takes it from the buffer; the window is not drawn in X (its size is still checked). Held before it
			// is sent: q1apps' DONE can come back before send() returns. (Until 2026-12-12 it was marked held after the
			// size check's X round trip: a DONE in between was ignored and the image stayed held for good; a few of
			// those and acquire waited for ever.) From the send on, the image is the reader's (DONE or direct off).
			pthread_mutex_lock(&sc->m);
			int held = sc->direct;
			if (held)
				im->state = IMG_HELD;
			pthread_mutex_unlock(&sc->m);
			struct q1f_msg m = {Q1F_FRAME, i};
			int sent = held && send(sc->dsock, &m, sizeof(m), MSG_NOSIGNAL) == (ssize_t)sizeof(m);
			if (held) {
				if (sent) {
					uint32_t ww, wh;
					if (!geometry(sc->s, &ww, &wh, NULL))
						sc->out_of_date = 1;
					else if (ww != sc->extent.width || wh != sc->extent.height)
						sc->suboptimal = 1;
				} else {
					shutdown(sc->dsock, SHUT_RDWR); // the reader ends and turns direct off
				}
				pthread_mutex_lock(&sc->m);
				if (!sent && im->state == IMG_HELD)
					im->state = IMG_FREE; // that frame is lost; the next ones go through X
				sc->x_stale = 1;          // the window did not get it
				sc->frames++;
				pthread_cond_broadcast(&sc->cv);
				continue; // with sc->m held, as the loop expects
			}
		}
		struct q1_rect box = frame_box(sc, im);
		if (!sc->coherent && im->bufmem && box.w && box.h) { // (an image that only ever went to q1apps has none)
			// only the rows the box spans, in whole pages (a multiple of any nonCoherentAtomSize, at most 256)
			VkDeviceSize stride = (VkDeviceSize)sc->extent.width * 4;
			VkDeviceSize a = (box.y * stride) & ~(VkDeviceSize)4095, e = (box.y + box.h) * stride;
			VkMappedMemoryRange r = {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, NULL, im->bufmem, a, VK_WHOLE_SIZE};
			if (((e + 4095) & ~(VkDeviceSize)4095) < sc->bufsize)
				r.size = ((e + 4095) & ~(VkDeviceSize)4095) - a;
			d->InvalidateMappedMemoryRanges(d->device, 1, &r);
		}
		if (!sc->out_of_date && !im->wrote_x) // (a frame for q1apps that came back: X misses that one)
			put_frame(sc, im, box);
		else
			sc->x_stale = 1;

		if (im->map && getenv("QUEST1_VKSHIM_DEBUG") && (sc->frames < 10 || sc->frames % 300 == 0)) {
			const uint32_t *px = im->map;
			uint32_t nz = 0, ns = 0;
			for (uint32_t y = 0; y < sc->extent.height; y += 16)
				for (uint32_t x = 0; x < sc->extent.width; x += 16, ns++)
					nz += px[y * sc->extent.width + x] != 0;
			LOG("window 0x%x frame %llu (image %u): pixel(center) 0x%08x, %u/%u samples non-zero%s%s; copied %.1f %% of "
			    "the pixels of %llu frames\n",
			    sc->s->win, (unsigned long long)sc->frames, i,
			    px[(sc->extent.height / 2) * sc->extent.width + sc->extent.width / 2], nz, ns,
			    sc->out_of_date ? " out-of-date" : "", sc->suboptimal ? " suboptimal" : "",
			    sc->dmg_frames ? 100.0 * (double)sc->dmg_pixels /
			                         ((double)sc->dmg_frames * sc->extent.width * sc->extent.height)
			                   : 0.0,
			    (unsigned long long)sc->dmg_frames);
		}
		pthread_mutex_lock(&sc->m);
		im->state = IMG_FREE;
		sc->frames++;
		if (sc->parked)
			sc->out_of_date = 1; // this window shows something: its next swapchain is all its own
		pthread_cond_broadcast(&sc->cv);
	}
	pthread_mutex_unlock(&sc->m);
	return NULL;
}

static void destroy_sc(struct swapchain *sc)
{
	struct dev *d = sc->d;
	if (sc->thread_started) {
		pthread_mutex_lock(&sc->m);
		sc->quit = 1;
		pthread_cond_broadcast(&sc->cv);
		pthread_mutex_unlock(&sc->m);
		pthread_join(sc->thread, NULL);
	}
	if (sc->dsock >= 0)
		shutdown(sc->dsock, SHUT_RDWR); // q1apps gives up the buffers; the reader ends
	if (sc->reader_started)
		pthread_join(sc->reader, NULL);
	if (sc->dsock >= 0)
		close(sc->dsock);
	for (uint32_t i = 0; i < sc->n; i++) {
		struct img *im = &sc->img[i];
		if (im->fence) {
			wait_fence_steps(d, im->fence, 50); // 5 s at most: a swapchain going away never hangs its app
			d->DestroyFence(d->device, im->fence, NULL);
		}
		if (im->image)
			d->DestroyImage(d->device, im->image, NULL);
		free_image_memory(sc, i);
		if (im->buf)
			d->DestroyBuffer(d->device, im->buf, NULL);
		if (im->bufmem)
			d->FreeMemory(d->device, im->bufmem, NULL);
	}
	if (sc->pool)
		d->DestroyCommandPool(d->device, sc->pool, NULL);
	if (sc->shmaddr) {
		xcb_shm_detach(sc->s->conn, sc->shmseg);
		shmdt(sc->shmaddr);
	}
	if (sc->gc)
		xcb_free_gc(sc->s->conn, sc->gc);
	xcb_flush(sc->s->conn);
	pthread_mutex_destroy(&sc->m);
	pthread_cond_destroy(&sc->cv);
	free(sc);
}

static void setup_shm(struct swapchain *sc)
{
	xcb_connection_t *c = sc->s->conn;
	if (getenv("QUEST1_WSI_NO_SHM"))
		return;
	const xcb_query_extension_reply_t *ext = xcb_get_extension_data(c, &xcb_shm_id);
	if (!ext || !ext->present)
		return;
	size_t size = (size_t)sc->extent.width * sc->extent.height * 4;
	int id = shmget(IPC_PRIVATE, size, IPC_CREAT | 0600);
	if (id < 0)
		return;
	void *addr = shmat(id, NULL, 0);
	if (addr == (void *)-1) {
		shmctl(id, IPC_RMID, NULL);
		return;
	}
	xcb_shm_seg_t seg = xcb_generate_id(c);
	xcb_generic_error_t *err = xcb_request_check(c, xcb_shm_attach_checked(c, seg, id, 0));
	shmctl(id, IPC_RMID, NULL); // freed once both sides detach
	if (err) {
		free(err);
		shmdt(addr);
		return;
	}
	sc->shmseg = seg;
	sc->shmaddr = addr;
}

//! A command buffer that moves image between two layouts (direct frames: for q1apps and back).
static void record_layout(struct dev *d, VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to)
{
	VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	d->BeginCommandBuffer(cmd, &bi);
	VkImageMemoryBarrier ib = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
	                           NULL,
	                           VK_ACCESS_MEMORY_WRITE_BIT,
	                           VK_ACCESS_MEMORY_READ_BIT,
	                           from,
	                           to,
	                           VK_QUEUE_FAMILY_IGNORED,
	                           VK_QUEUE_FAMILY_IGNORED,
	                           image,
	                           {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	d->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0,
	                      NULL, 1, &ib);
	d->EndCommandBuffer(cmd);
}

/*
 * The host buffer an image is copied into for X, and the recorded copy, made at the image's first present instead of
 * with the swapchain. 2026-12-15: Steam's browser process on ANGLE makes a window surface for each of its SDL windows,
 * most of which never present in VR (hidden), and each of their 3 images held its 4 MB buffer plus a 4 MB buffer the
 * Adreno blob allocates when the copy out of the compressed (UBWC) image is recorded: 45 images of 1280x800,
 * 352 MB of KGSL memory that nothing used.
 */
static VkResult img_ready(struct swapchain *sc, struct img *im)
{
	struct dev *d = sc->d;
	VkResult r;
	VkMemoryRequirements mr;
	int t;
	VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, sc->bufsize,
	                          VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE};
	if ((r = d->CreateBuffer(d->device, &bci, NULL, &im->buf)) != VK_SUCCESS)
		goto fail;
	d->GetBufferMemoryRequirements(d->device, im->buf, &mr);
	VkMemoryPropertyFlags got = 0;
	t = mem_type(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
	             &got);
	if (t < 0)
		t = mem_type(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &got);
	r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
	if (t < 0)
		goto fail;
	if (!(got & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
		sc->coherent = 0;
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = (uint32_t)t;
	if ((r = d->AllocateMemory(d->device, &mai, NULL, &im->bufmem)) != VK_SUCCESS)
		goto fail;
	if ((r = d->BindBufferMemory(d->device, im->buf, im->bufmem, 0)) != VK_SUCCESS)
		goto fail;
	if ((r = d->MapMemory(d->device, im->bufmem, 0, VK_WHOLE_SIZE, 0, &im->map)) != VK_SUCCESS)
		goto fail;

	// copy the presented image into the buffer, give it back in PRESENT_SRC layout
	VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	d->BeginCommandBuffer(im->cmd, &bi);
	VkImageMemoryBarrier ib = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
	                           NULL,
	                           VK_ACCESS_MEMORY_WRITE_BIT,
	                           VK_ACCESS_TRANSFER_READ_BIT,
	                           VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
	                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
	                           VK_QUEUE_FAMILY_IGNORED,
	                           VK_QUEUE_FAMILY_IGNORED,
	                           im->image,
	                           {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	d->CmdPipelineBarrier(im->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
	                      NULL, 0, NULL, 1, &ib);
	VkBufferImageCopy reg = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0},
	                         {sc->extent.width, sc->extent.height, 1}};
	d->CmdCopyImageToBuffer(im->cmd, im->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, im->buf, 1, &reg);
	ib.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	ib.dstAccessMask = 0;
	ib.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	ib.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	VkBufferMemoryBarrier bb = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
	                            NULL,
	                            VK_ACCESS_TRANSFER_WRITE_BIT,
	                            VK_ACCESS_HOST_READ_BIT,
	                            VK_QUEUE_FAMILY_IGNORED,
	                            VK_QUEUE_FAMILY_IGNORED,
	                            im->buf,
	                            0,
	                            VK_WHOLE_SIZE};
	d->CmdPipelineBarrier(im->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
	                      VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 1, &bb, 1,
	                      &ib);
	if ((r = d->EndCommandBuffer(im->cmd)) != VK_SUCCESS)
		goto fail;
	im->ready = 1;
	return VK_SUCCESS;
fail:
	// tried again at the next present
	LOG("swapchain %ux%u: the image's copy buffer failed (%d)\n", sc->extent.width, sc->extent.height, r);
	if (im->bufmem)
		d->FreeMemory(d->device, im->bufmem, NULL); // unmaps it
	if (im->buf)
		d->DestroyBuffer(d->device, im->buf, NULL);
	im->bufmem = VK_NULL_HANDLE;
	im->buf = VK_NULL_HANDLE;
	im->map = NULL;
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR *ci,
                                                             const VkAllocationCallbacks *alloc, VkSwapchainKHR *out)
{
	struct dev *d = find_dev(device);
	struct surf *s = find_surf(ci->surface);
	if (!s || !d) {
		PFN_vkCreateSwapchainKHR f =
		    d ? (PFN_vkCreateSwapchainKHR)d->gdpa(device, "vkCreateSwapchainKHR") : NULL;
		return f ? f(device, ci, alloc, out) : VK_ERROR_INITIALIZATION_FAILED;
	}
	struct swapchain *old = ci->oldSwapchain ? find_sc(ci->oldSwapchain) : NULL;
	if (old) {
		pthread_mutex_lock(&old->m);
		old->out_of_date = 1; // retired: no more acquires
		pthread_mutex_unlock(&old->m);
	}

	struct swapchain *sc = calloc(1, sizeof(*sc));
	if (!sc)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	sc->magic = SC_MAGIC;
	sc->x_stale = 1; // its first frame goes to the window whole
	sc->dsock = -1;
	sc->d = d;
	sc->s = s;
	sc->win = s->win;
	sc->extent = ci->imageExtent;
	pthread_mutex_init(&sc->m, NULL);
	pthread_condattr_t ca;
	pthread_condattr_init(&ca);
	pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
	pthread_cond_init(&sc->cv, &ca);
	pthread_condattr_destroy(&ca);

	uint32_t ww = 0, wh = 0;
	if (!geometry(s, &ww, &wh, &sc->depth)) {
		destroy_sc(sc);
		return VK_ERROR_SURFACE_LOST_KHR;
	}
	sc->exportable = direct_wanted() && d->GetMemoryFdKHR &&
	                 (ci->imageFormat == VK_FORMAT_B8G8R8A8_UNORM || ci->imageFormat == VK_FORMAT_B8G8R8A8_SRGB);
	sc->n = ci->minImageCount < 2 ? 2 : ci->minImageCount;
	if (sc->n > MAX_IMAGES)
		sc->n = MAX_IMAGES;

	const int watched = window_exists(sc->win) == 1;
	const int parks = watched && !sc->exportable && !s->shows && !strcmp(program_invocation_short_name, "steamwebhelper");
	VkResult r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
	VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, 0, d->qfam};
	if (d->CreateCommandPool(device, &pci, NULL, &sc->pool) != VK_SUCCESS)
		goto fail;
	VkCommandBuffer cmds[3 * MAX_IMAGES];
	VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, sc->pool,
	                                   VK_COMMAND_BUFFER_LEVEL_PRIMARY, sc->exportable ? 3 * sc->n : sc->n};
	if (d->AllocateCommandBuffers(device, &cai, cmds) != VK_SUCCESS)
		goto fail;

	sc->bufsize = (VkDeviceSize)sc->extent.width * sc->extent.height * 4;
	sc->coherent = 1;
	sc->format = ci->imageFormat;
	for (uint32_t i = 0; i < sc->n; i++) {
		struct img *im = &sc->img[i];
		im->cmd = cmds[i];
		VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		if (ci->flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR) {
			ici.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
			for (const VkBaseInStructure *p = ci->pNext; p; p = p->pNext)
				if (p->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO)
					ici.pNext = p; // single struct, its pNext is not followed by us
		}
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = ci->imageFormat;
		ici.extent = (VkExtent3D){sc->extent.width, sc->extent.height, 1};
		ici.mipLevels = 1;
		ici.arrayLayers = ci->imageArrayLayers ? ci->imageArrayLayers : 1;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = ci->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		ici.sharingMode = ci->imageSharingMode;
		ici.queueFamilyIndexCount = ci->queueFamilyIndexCount;
		ici.pQueueFamilyIndices = ci->pQueueFamilyIndices;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		VkImageFormatListCreateInfo fl;
		if (ici.pNext) { // copy without its own chain
			fl = *(const VkImageFormatListCreateInfo *)ici.pNext;
			fl.pNext = NULL;
			ici.pNext = &fl;
		}
		// Direct frames: the image itself goes to q1apps (exportable, in a dedicated allocation, which the blob wants
		// for external objects), mutable-format without a format list (q1apps makes the same image) so that the blob
		// does not compress it: SteamVR's vrclient copies it at each SetOverlayTexture, and a copy out of a compressed
		// image costs a staging buffer each time (src/q1desktop/q1overlay.h).
		VkExternalMemoryImageCreateInfo xii = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, NULL,
		                                       VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		if (sc->exportable) {
			ici.pNext = &xii;
			ici.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
			sc->usage = ici.usage;
			sc->cflags = ici.flags;
		}
		if ((r = d->CreateImage(device, &ici, NULL, &im->image)) != VK_SUCCESS)
			goto fail;
		VkMemoryRequirements mr;
		d->GetImageMemoryRequirements(device, im->image, &mr);
		int t = mem_type(d, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, NULL);
		if (t < 0)
			t = mem_type(d, mr.memoryTypeBits, 0, NULL);
		VkMemoryDedicatedAllocateInfo idai = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, im->image,
		                                      VK_NULL_HANDLE};
		VkExportMemoryAllocateInfo ixai = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &idai,
		                                   VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, sc->exportable ? &ixai : NULL, mr.size,
		                            (uint32_t)t};
		r = i == 0 && parks ? park(sc, &mai, &im->mem) : d->AllocateMemory(device, &mai, NULL, &im->mem);
		if (r != VK_SUCCESS) {
			LOG("swapchain image memory refused (%d%s)\n", r, sc->exportable ? ", exportable" : "");
			goto fail;
		}
		sc->memtype = (uint32_t)t;
		sc->memsize = mr.size;
		if ((r = d->BindImageMemory(device, im->image, im->mem, 0)) != VK_SUCCESS)
			goto fail;

		VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT};
		if ((r = d->CreateFence(device, &fci, NULL, &im->fence)) != VK_SUCCESS)
			goto fail;
		if (sc->exportable) {
			im->xcmd = cmds[sc->n + i];
			im->bcmd = cmds[2 * sc->n + i];
			record_layout(d, im->xcmd, im->image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
			record_layout(d, im->bcmd, im->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
		}
		im->state = IMG_FREE;
	}

	xcb_connection_t *c = s->conn;
	sc->gc = xcb_generate_id(c);
	xcb_create_gc(c, sc->gc, s->win, 0, NULL);
	setup_shm(sc);
	xcb_flush(c);
	sc->watched = watched;
	if (pthread_create(&sc->thread, NULL, present_thread, sc) != 0) {
		r = VK_ERROR_INITIALIZATION_FAILED;
		goto fail;
	}
	sc->thread_started = 1;
	if (ww != sc->extent.width || wh != sc->extent.height)
		sc->suboptimal = 1;

	pthread_mutex_lock(&g_lock);
	sc->nextsc = swapchains;
	swapchains = sc;
	pthread_mutex_unlock(&g_lock);
	*out = (VkSwapchainKHR)(uintptr_t)sc;
	LOG("swapchain %ux%u on window 0x%x, %u images, format %d, present mode %d, depth %u, %s\n", sc->extent.width,
	    sc->extent.height, s->win, sc->n, ci->imageFormat, ci->presentMode, sc->depth,
	    sc->shmaddr ? "MIT-SHM" : "PutImage");
	return VK_SUCCESS;
fail:
	LOG("swapchain creation failed (%d)\n", r);
	destroy_sc(sc);
	return r;
}

static VKAPI_ATTR void VKAPI_CALL hook_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR h,
                                                           const VkAllocationCallbacks *alloc)
{
	if (!h)
		return;
	pthread_mutex_lock(&g_lock);
	struct swapchain **pp = &swapchains;
	while (*pp && (VkSwapchainKHR)(uintptr_t)*pp != h)
		pp = &(*pp)->nextsc;
	struct swapchain *sc = *pp;
	if (sc)
		*pp = sc->nextsc;
	pthread_mutex_unlock(&g_lock);
	if (sc) {
		destroy_sc(sc);
		return;
	}
	struct dev *d = find_dev(device);
	PFN_vkDestroySwapchainKHR f = d ? (PFN_vkDestroySwapchainKHR)d->gdpa(device, "vkDestroySwapchainKHR") : NULL;
	if (f)
		f(device, h, alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_GetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR h, uint32_t *count,
                                                                VkImage *images)
{
	struct swapchain *sc = find_sc(h);
	if (!sc) {
		struct dev *d = find_dev(device);
		PFN_vkGetSwapchainImagesKHR f =
		    d ? (PFN_vkGetSwapchainImagesKHR)d->gdpa(device, "vkGetSwapchainImagesKHR") : NULL;
		return f ? f(device, h, count, images) : VK_ERROR_INITIALIZATION_FAILED;
	}
	if (!images) {
		*count = sc->n;
		return VK_SUCCESS;
	}
	pthread_mutex_lock(&sc->m);
	const int gone = sc->let_go;
	sc->given = 1;
	pthread_mutex_unlock(&sc->m);
	if (gone)
		return VK_ERROR_OUT_OF_DATE_KHR;
	uint32_t n = *count < sc->n ? *count : sc->n;
	for (uint32_t i = 0; i < n; i++)
		images[i] = sc->img[i].image;
	*count = n;
	return n < sc->n ? VK_INCOMPLETE : VK_SUCCESS;
}

static VkResult acquire(struct swapchain *sc, uint64_t timeout, VkSemaphore sem, VkFence fence, uint32_t *index)
{
	struct timespec dl;
	clock_gettime(CLOCK_MONOTONIC, &dl);
	if (timeout != UINT64_MAX) {
		uint64_t ns = (uint64_t)dl.tv_nsec + timeout % 1000000000ull;
		dl.tv_sec += timeout / 1000000000ull + ns / 1000000000ull;
		dl.tv_nsec = ns % 1000000000ull;
	}
	pthread_mutex_lock(&sc->m);
	int found = -1;
	for (;;) {
		if (sc->out_of_date) {
			pthread_mutex_unlock(&sc->m);
			return VK_ERROR_OUT_OF_DATE_KHR;
		}
		for (uint32_t k = 0; k < sc->n; k++) {
			uint32_t i = (sc->next_acquire + k) % sc->n;
			if (sc->img[i].state == IMG_FREE) {
				found = (int)i;
				break;
			}
		}
		if (found >= 0)
			break;
		if (timeout == 0) {
			pthread_mutex_unlock(&sc->m);
			return VK_NOT_READY;
		}
		if (timeout == UINT64_MAX)
			pthread_cond_wait(&sc->cv, &sc->m);
		else if (pthread_cond_timedwait(&sc->cv, &sc->m, &dl) == ETIMEDOUT) {
			pthread_mutex_unlock(&sc->m);
			return VK_TIMEOUT;
		}
	}
	sc->img[found].state = IMG_ACQUIRED;
	sc->next_acquire = (uint32_t)found + 1;
	pthread_mutex_unlock(&sc->m);

	// the image is idle (its copy finished before it became free): just signal, after giving it back the layout the
	// app left it in if q1apps had it
	struct img *im = &sc->img[found];
	int back = im->in_xfer;
	im->in_xfer = 0;
	if (sem || fence || back) {
		VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
		si.signalSemaphoreCount = sem ? 1 : 0;
		si.pSignalSemaphores = &sem;
		si.commandBufferCount = back ? 1 : 0;
		si.pCommandBuffers = &im->bcmd;
		pthread_mutex_lock(&q_lock);
		VkResult r = sc->d->QueueSubmit(sc->d->queue, 1, &si, fence);
		pthread_mutex_unlock(&q_lock);
		if (r != VK_SUCCESS) {
			// given back: the app never got it (2026-12-12 review: it stayed acquired for the swapchain's life, and a
			// few of those left acquire waiting for ever)
			pthread_mutex_lock(&sc->m);
			im->in_xfer = back;
			im->state = IMG_FREE;
			pthread_cond_broadcast(&sc->cv);
			pthread_mutex_unlock(&sc->m);
			return r;
		}
	}
	*index = (uint32_t)found;
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_AcquireNextImageKHR(VkDevice device, VkSwapchainKHR h, uint64_t timeout,
                                                              VkSemaphore sem, VkFence fence, uint32_t *index)
{
	struct swapchain *sc = find_sc(h);
	if (!sc) {
		struct dev *d = find_dev(device);
		PFN_vkAcquireNextImageKHR f = d ? (PFN_vkAcquireNextImageKHR)d->gdpa(device, "vkAcquireNextImageKHR") : NULL;
		return f ? f(device, h, timeout, sem, fence, index) : VK_ERROR_INITIALIZATION_FAILED;
	}
	return acquire(sc, timeout, sem, fence, index);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_AcquireNextImage2KHR(VkDevice device, const VkAcquireNextImageInfoKHR *ai,
                                                               uint32_t *index)
{
	struct swapchain *sc = find_sc(ai->swapchain);
	if (!sc) {
		struct dev *d = find_dev(device);
		PFN_vkAcquireNextImage2KHR f =
		    d ? (PFN_vkAcquireNextImage2KHR)d->gdpa(device, "vkAcquireNextImage2KHR") : NULL;
		return f ? f(device, ai, index) : VK_ERROR_INITIALIZATION_FAILED;
	}
	return acquire(sc, ai->timeout, ai->semaphore, ai->fence, index);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pi)
{
	uint32_t ours = 0;
	for (uint32_t i = 0; i < pi->swapchainCount; i++)
		if (find_sc(pi->pSwapchains[i]))
			ours++;
	if (!ours) {
		pthread_mutex_lock(&q_lock);
		VkResult r = down_QueuePresentKHR(queue, pi);
		pthread_mutex_unlock(&q_lock);
		return r;
	}

	VkPipelineStageFlags stages[16];
	uint32_t nwait = pi->waitSemaphoreCount < 16 ? pi->waitSemaphoreCount : 16;
	for (uint32_t i = 0; i < nwait; i++)
		stages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	int waited = 0;
	VkResult worst = VK_SUCCESS;
	// what changed in each image, when the app says (VK_KHR_incremental_present, offered by Android's loader)
	const VkPresentRegionsKHR *regions = NULL;
	for (const VkBaseInStructure *p = pi->pNext; p; p = p->pNext)
		if (p->sType == VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR)
			regions = (const VkPresentRegionsKHR *)p;
	for (uint32_t i = 0; i < pi->swapchainCount; i++) {
		struct swapchain *sc = find_sc(pi->pSwapchains[i]);
		VkResult r;
		if (!sc) {
			r = VK_ERROR_SURFACE_LOST_KHR; // mixing with driver swapchains is not supported
		} else {
			struct dev *d = sc->d;
			sc->s->shows = 1;
			uint32_t idx = pi->pImageIndices[i];
			struct img *im = &sc->img[idx];
			VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
			if (!waited) {
				// later copies are ordered after this one by their ALL_COMMANDS barrier
				si.waitSemaphoreCount = nwait;
				si.pWaitSemaphores = pi->pWaitSemaphores;
				si.pWaitDstStageMask = stages;
			}
			si.commandBufferCount = 1;
			im->wrote_x = sc->direct && sc->exportable; // the image to q1apps as is, or copied for X
			si.pCommandBuffers = im->wrote_x ? &im->xcmd : &im->cmd;
			d->ResetFences(d->device, 1, &im->fence);
			r = im->wrote_x || im->ready ? VK_SUCCESS : img_ready(sc, im);
			if (r == VK_SUCCESS) {
				pthread_mutex_lock(&q_lock);
				r = d->QueueSubmit(d->queue, 1, &si, im->fence);
				pthread_mutex_unlock(&q_lock);
			}
			int submitted = r == VK_SUCCESS;
			if (submitted)
				waited = 1; // the app's semaphores are waited for by this submission
			pthread_mutex_lock(&sc->m);
			if (submitted) {
				struct q1_rect_in rs[64];
				uint32_t nr = 0;
				if (regions && i < regions->swapchainCount && regions->pRegions &&
				    regions->pRegions[i].pRectangles && regions->pRegions[i].rectangleCount <= 64) {
					nr = regions->pRegions[i].rectangleCount;
					for (uint32_t k = 0; k < nr; k++) {
						const VkRectLayerKHR *q = &regions->pRegions[i].pRectangles[k];
						rs[k] = (struct q1_rect_in){q->offset.x, q->offset.y, q->extent.width, q->extent.height};
					}
				}
				if (sc->dmg_lost)
					nr = 0; // all of it: what the lost present changed is in no later one's rectangles
				sc->dmg_lost = 0;
				im->dmg = q1_damage_box(nr ? rs : NULL, nr, sc->extent.width, sc->extent.height);
				im->in_xfer = im->wrote_x;
				im->state = IMG_QUEUED;
				sc->fifo[sc->tail % MAX_IMAGES] = idx;
				sc->tail++;
				pthread_cond_broadcast(&sc->cv);
				r = sc->out_of_date ? VK_ERROR_OUT_OF_DATE_KHR : sc->suboptimal ? VK_SUBOPTIMAL_KHR : VK_SUCCESS;
			} else {
				im->state = IMG_FREE;
				sc->dmg_lost = 1;
			}
			pthread_mutex_unlock(&sc->m);
			if (!submitted) {
				// reset above and never submitted: a fence that would never signal, which the present thread and
				// destroy_sc wait for until it does; replaced by a signalled one. (Until 2026-12-15 this tested r, which
				// is VK_SUBOPTIMAL_KHR after a good submission when the window's size differs from the swapchain's: the
				// fence of a copy still running was destroyed, and the present thread read the buffer without waiting.)
				VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT};
				VkFence nf;
				if (d->CreateFence(d->device, &fci, NULL, &nf) == VK_SUCCESS) {
					d->DestroyFence(d->device, im->fence, NULL);
					im->fence = nf;
				}
			}
		}
		if (pi->pResults)
			pi->pResults[i] = r;
		if (r < 0 && worst >= 0)
			worst = r;
		else if (r > 0 && worst == VK_SUCCESS)
			worst = r;
	}
	return worst;
}
