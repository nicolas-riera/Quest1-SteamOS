// quest1_wsi_x11_trace.c: part of quest1_wsi_x11.c (included there, not built alone): debug tracing of how the app
// writes to swapchain images (QUEST1_VKSHIM_TRACE=1).

// --- debug tracing (QUEST1_VKSHIM_TRACE=1): how the app writes to swapchain images ----------------

static int is_sc_image(VkImage img)
{
	int r = 0;
	pthread_mutex_lock(&g_lock);
	for (struct swapchain *sc = swapchains; sc && !r; sc = sc->nextsc)
		for (uint32_t i = 0; i < sc->n; i++)
			r |= sc->img[i].image == img;
	pthread_mutex_unlock(&g_lock);
	return r;
}

#define MAX_TRACKED 64
static VkImageView sc_views[MAX_TRACKED];
static VkFramebuffer sc_fbs[MAX_TRACKED];
static unsigned n_views, n_fbs;
static int tracked(void *arr, unsigned n, uint64_t h)
{
	for (unsigned i = 0; i < n; i++)
		if (((uint64_t *)arr)[i] == h)
			return 1;
	return 0;
}

static PFN_vkVoidFunction trace_down(VkDevice dev, const char *name)
{
	struct dev *d = dev ? find_dev(dev) : devices;
	return d ? d->gdpa(d->device, name) : NULL;
}

static VKAPI_ATTR VkResult VKAPI_CALL trace_CreateImageView(VkDevice dev, const VkImageViewCreateInfo *ci,
                                                            const VkAllocationCallbacks *a, VkImageView *out)
{
	VkResult r = ((PFN_vkCreateImageView)trace_down(dev, "vkCreateImageView"))(dev, ci, a, out);
	if (r == VK_SUCCESS && is_sc_image(ci->image) && n_views < MAX_TRACKED) {
		sc_views[n_views++] = *out;
		LOG("trace: view %p of swapchain image %p, format %d\n", (void *)*out, (void *)ci->image, ci->format);
	}
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL trace_CreateFramebuffer(VkDevice dev, const VkFramebufferCreateInfo *ci,
                                                              const VkAllocationCallbacks *a, VkFramebuffer *out)
{
	VkResult r = ((PFN_vkCreateFramebuffer)trace_down(dev, "vkCreateFramebuffer"))(dev, ci, a, out);
	for (uint32_t i = 0; r == VK_SUCCESS && i < ci->attachmentCount; i++)
		if (tracked(sc_views, n_views, (uint64_t)ci->pAttachments[i]) && n_fbs < MAX_TRACKED) {
			sc_fbs[n_fbs++] = *out;
			LOG("trace: framebuffer %p %ux%u, attachment %u/%u is a swapchain view, flags 0x%x\n", (void *)*out,
			    ci->width, ci->height, i, ci->attachmentCount, ci->flags);
		}
	return r;
}

static unsigned long trace_rp, trace_blit, trace_copy, trace_clear, trace_resolve;
static void trace_tick(void)
{
	static unsigned long last;
	unsigned long t = trace_rp + trace_blit + trace_copy + trace_clear + trace_resolve;
	if (t / 200 != last / 200 || t < 5)
		LOG("trace: into swapchain images: %lu render passes, %lu blits, %lu copies, %lu clears, %lu resolves\n",
		    trace_rp, trace_blit, trace_copy, trace_clear, trace_resolve);
	last = t;
}

static VKAPI_ATTR void VKAPI_CALL trace_CmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi,
                                                           VkSubpassContents c)
{
	static PFN_vkCmdBeginRenderPass f;
	if (!f)
		f = (PFN_vkCmdBeginRenderPass)trace_down(NULL, "vkCmdBeginRenderPass");
	if (tracked(sc_fbs, n_fbs, (uint64_t)bi->framebuffer)) {
		trace_rp++;
		trace_tick();
	}
	f(cb, bi, c);
}

static VKAPI_ATTR void VKAPI_CALL trace_CmdBlitImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                                     VkImageLayout dl, uint32_t n, const VkImageBlit *r, VkFilter f)
{
	static PFN_vkCmdBlitImage fn;
	if (!fn)
		fn = (PFN_vkCmdBlitImage)trace_down(NULL, "vkCmdBlitImage");
	if (is_sc_image(d)) {
		trace_blit++;
		trace_tick();
	}
	if (is_sc_image(s))
		LOG("trace: blit FROM swapchain image: src y %d..%d -> dst y %d..%d\n", r->srcOffsets[0].y,
		    r->srcOffsets[1].y, r->dstOffsets[0].y, r->dstOffsets[1].y);
	fn(cb, s, sl, d, dl, n, r, f);
}

static VKAPI_ATTR void VKAPI_CALL trace_CmdCopyImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                                     VkImageLayout dl, uint32_t n, const VkImageCopy *r)
{
	static PFN_vkCmdCopyImage fn;
	if (!fn)
		fn = (PFN_vkCmdCopyImage)trace_down(NULL, "vkCmdCopyImage");
	if (is_sc_image(d)) {
		trace_copy++;
		trace_tick();
	}
	if (is_sc_image(s))
		LOG("trace: copy FROM swapchain image: src (%d,%d) %ux%u -> dst (%d,%d)\n", r->srcOffset.x, r->srcOffset.y,
		    r->extent.width, r->extent.height, r->dstOffset.x, r->dstOffset.y);
	fn(cb, s, sl, d, dl, n, r);
}

static VKAPI_ATTR void VKAPI_CALL trace_CmdResolveImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                                        VkImageLayout dl, uint32_t n, const VkImageResolve *r)
{
	static PFN_vkCmdResolveImage fn;
	if (!fn)
		fn = (PFN_vkCmdResolveImage)trace_down(NULL, "vkCmdResolveImage");
	if (is_sc_image(d)) {
		trace_resolve++;
		trace_tick();
	}
	fn(cb, s, sl, d, dl, n, r);
}

static VKAPI_ATTR void VKAPI_CALL trace_CmdClearColorImage(VkCommandBuffer cb, VkImage img, VkImageLayout l,
                                                           const VkClearColorValue *c, uint32_t n,
                                                           const VkImageSubresourceRange *r)
{
	static PFN_vkCmdClearColorImage fn;
	if (!fn)
		fn = (PFN_vkCmdClearColorImage)trace_down(NULL, "vkCmdClearColorImage");
	if (is_sc_image(img)) {
		trace_clear++;
		trace_tick();
	}
	fn(cb, img, l, c, n, r);
}
