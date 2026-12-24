// vk13_rendering.c: vkCmdBeginRendering and imageless framebuffers on ordinary render passes. Part of vk13.c.
//
// Same idea as src/vklayer-steamvr/quest1_facet.c, for any program: a render pass and a framebuffer are made from the
// rendering's description and kept. Also here: colour resolve, separate depth and stencil layouts and operations, suspended
// and resumed renderings, secondary command buffers. Not here: resolving depth or stencil (the driver has no render pass
// that does it; it is reported as absent). On a tiled GPU this costs nothing against a render pass written by hand: it is one.

// --- images and views -------------------------------------------------------------------------------------------------

enum node_kind
{
	N_IMAGE = 1,
	N_VIEW,
	N_FRAMEBUFFER, // imageless
	N_SWAPCHAIN,
};
struct node
{
	struct node *next;
	uint64_t handle;
	enum node_kind kind;
	VkFormat format;
	VkSampleCountFlagBits samples;
	uint32_t w, h, layers;
	uint64_t parent; // of a swapchain's images
	bool in_target;  // views: a framebuffer uses it
};

static uint32_t node_slot(uint64_t h) { return (uint32_t)((h ^ h >> 9 ^ h >> 21) * 0x9e3779b1u) % NODES; }

static struct node *node_find(struct device *d, enum node_kind kind, uint64_t h) // d->lock held
{
	for (struct node *n = d->nodes[node_slot(h)]; n; n = n->next)
		if (n->handle == h && n->kind == kind)
			return n;
	return NULL;
}
static void node_add(struct device *d, const struct node *v)
{
	pthread_mutex_lock(&d->lock);
	struct node *n = node_find(d, v->kind, v->handle); // the same swapchain image asked for twice
	struct node **slot = &d->nodes[node_slot(v->handle)];
	if (n) {
		struct node *next = n->next;
		*n = *v;
		n->next = next;
	} else if ((n = malloc(sizeof(*n)))) {
		*n = *v;
		n->next = *slot;
		*slot = n;
	}
	pthread_mutex_unlock(&d->lock);
}
static bool node_remove(struct device *d, enum node_kind kind, uint64_t h, struct node *was)
{
	bool found = false;
	pthread_mutex_lock(&d->lock);
	for (struct node **p = &d->nodes[node_slot(h)]; *p; p = &(*p)->next)
		if ((*p)->handle == h && (*p)->kind == kind) {
			struct node *n = *p;
			*p = n->next;
			if (was)
				*was = *n;
			free(n);
			found = true;
			break;
		}
	pthread_mutex_unlock(&d->lock);
	return found;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice dev, const VkImageCreateInfo *ci,
                                                  const VkAllocationCallbacks *alloc, VkImage *out)
{
	struct device *d = device_of(dev);
	VkImageCreateInfo c = *ci;
	const VkImageStencilUsageCreateInfo *su = find_struct(ci->pNext, VK_STRUCTURE_TYPE_IMAGE_STENCIL_USAGE_CREATE_INFO);
	if (su && d->stencil_usage)
		c.usage |= su->stencilUsage; // both aspects get what either wants
	VkResult r = d->CreateImage(dev, &c, alloc, out);
	if (r == VK_SUCCESS && d->rendering)
		node_add(d, &(struct node){.handle = (uint64_t)*out, .kind = N_IMAGE, .format = ci->format, .samples = ci->samples,
		                           .w = ci->extent.width, .h = ci->extent.height, .layers = ci->arrayLayers});
	return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice dev, VkImage image, const VkAllocationCallbacks *alloc)
{
	struct device *d = device_of(dev);
	if (image && d->rendering)
		node_remove(d, N_IMAGE, (uint64_t)image, NULL);
	d->DestroyImage(dev, image, alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice dev, const VkImageViewCreateInfo *ci,
                                                      const VkAllocationCallbacks *alloc, VkImageView *out)
{
	struct device *d = device_of(dev);
	VkResult r = d->CreateImageView(dev, ci, alloc, out);
	if (r != VK_SUCCESS || !d->rendering)
		return r;
	struct node v = {.handle = (uint64_t)*out, .kind = N_VIEW, .format = ci->format, .samples = VK_SAMPLE_COUNT_1_BIT};
	pthread_mutex_lock(&d->lock);
	const struct node *im = node_find(d, N_IMAGE, (uint64_t)ci->image);
	if (im) {
		uint32_t mip = ci->subresourceRange.baseMipLevel;
		v.samples = im->samples;
		v.w = im->w >> mip ? im->w >> mip : 1;
		v.h = im->h >> mip ? im->h >> mip : 1;
		if (ci->subresourceRange.aspectMask & (VK_IMAGE_ASPECT_PLANE_1_BIT | VK_IMAGE_ASPECT_PLANE_2_BIT))
			v.w = 0; // smaller than the image by its format: the rendering's area will say
	}
	pthread_mutex_unlock(&d->lock);
	node_add(d, &v);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice dev, const VkSwapchainCreateInfoKHR *ci,
                                                         const VkAllocationCallbacks *alloc, VkSwapchainKHR *out)
{
	struct device *d = device_of(dev);
	VkResult r = d->CreateSwapchainKHR(dev, ci, alloc, out);
	if (r == VK_SUCCESS && d->rendering)
		node_add(d, &(struct node){.handle = (uint64_t)*out, .kind = N_SWAPCHAIN, .format = ci->imageFormat,
		                           .samples = VK_SAMPLE_COUNT_1_BIT, .w = ci->imageExtent.width,
		                           .h = ci->imageExtent.height, .layers = ci->imageArrayLayers});
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImagesKHR(VkDevice dev, VkSwapchainKHR sc, uint32_t *n, VkImage *images)
{
	struct device *d = device_of(dev);
	VkResult r = d->GetSwapchainImagesKHR(dev, sc, n, images);
	if (!images || r < 0 || !d->rendering)
		return r;
	struct node s = {0};
	pthread_mutex_lock(&d->lock);
	const struct node *known = node_find(d, N_SWAPCHAIN, (uint64_t)sc);
	if (known)
		s = *known;
	pthread_mutex_unlock(&d->lock);
	for (uint32_t i = 0; i < *n && s.handle; i++) {
		struct node im = s;
		im.kind = N_IMAGE;
		im.handle = (uint64_t)images[i];
		im.parent = (uint64_t)sc;
		node_add(d, &im);
	}
	return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroySwapchainKHR(VkDevice dev, VkSwapchainKHR sc, const VkAllocationCallbacks *alloc)
{
	struct device *d = device_of(dev);
	if (sc && d->rendering) {
		node_remove(d, N_SWAPCHAIN, (uint64_t)sc, NULL);
		pthread_mutex_lock(&d->lock);
		for (uint32_t i = 0; i < NODES; i++)
			for (struct node **p = &d->nodes[i]; *p;) {
				struct node *n = *p;
				if (n->kind == N_IMAGE && n->parent == (uint64_t)sc) {
					*p = n->next;
					free(n);
				} else {
					p = &n->next;
				}
			}
		pthread_mutex_unlock(&d->lock);
	}
	d->DestroySwapchainKHR(dev, sc, alloc);
}

// --- the framebuffers made here -----------------------------------------------------------------------------------------

#define MAX_VIEWS 18 // 8 colours, 8 resolved, depth
struct target
{
	VkFramebuffer fb;
	VkRenderPass rp;
	uint32_t n, w, h, layers;
	VkImageView views[MAX_VIEWS];
};

static VkFramebuffer target_get(struct device *d, VkRenderPass rp, const VkImageView *views, uint32_t n, uint32_t w,
                                uint32_t h, uint32_t layers)
{
	if (n > MAX_VIEWS)
		return VK_NULL_HANDLE;
	VkFramebuffer fb = VK_NULL_HANDLE;
	pthread_mutex_lock(&d->lock);
	for (uint32_t i = 0; i < d->ntargets && !fb; i++) {
		const struct target *t = d->targets[i];
		if (t->rp == rp && t->n == n && t->w == w && t->h == h && t->layers == layers &&
		    !memcmp(t->views, views, n * sizeof(*views)))
			fb = t->fb;
	}
	if (fb)
		goto out;
	if (d->ntargets == d->ctargets) {
		uint32_t cap = d->ctargets ? 2 * d->ctargets : 32;
		struct target **p = realloc(d->targets, cap * sizeof(*p));
		if (!p)
			goto out;
		d->targets = p;
		d->ctargets = cap;
	}
	struct target *t = calloc(1, sizeof(*t));
	if (!t)
		goto out;
	*t = (struct target){.rp = rp, .n = n, .w = w, .h = h, .layers = layers};
	memcpy(t->views, views, n * sizeof(*views));
	VkFramebufferCreateInfo ci = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, n, views, w, h, layers};
	if (d->CreateFramebuffer(d->handle, &ci, NULL, &t->fb) != VK_SUCCESS) {
		free(t);
		goto out;
	}
	fb = t->fb;
	d->targets[d->ntargets++] = t;
	for (uint32_t i = 0; i < n; i++) {
		struct node *v = node_find(d, N_VIEW, (uint64_t)views[i]);
		if (v)
			v->in_target = true;
	}
out:
	pthread_mutex_unlock(&d->lock);
	return fb;
}

//! The framebuffers of a view or a render pass that goes: no command buffer in flight may use it any more.
static void targets_drop(struct device *d, VkImageView view, VkRenderPass rp)
{
	pthread_mutex_lock(&d->lock);
	for (uint32_t i = 0; i < d->ntargets;) {
		struct target *t = d->targets[i];
		bool uses = rp && t->rp == rp;
		for (uint32_t k = 0; k < t->n && view; k++)
			uses |= t->views[k] == view;
		if (!uses) {
			i++;
			continue;
		}
		d->DestroyFramebuffer(d->handle, t->fb, NULL);
		free(t);
		d->targets[i] = d->targets[--d->ntargets];
	}
	pthread_mutex_unlock(&d->lock);
}

static VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice dev, VkImageView view, const VkAllocationCallbacks *alloc)
{
	struct device *d = device_of(dev);
	struct node was = {.in_target = true}; // (views are not followed for imageless framebuffers alone)
	if (view && (d->rendering || d->imageless)) {
		node_remove(d, N_VIEW, (uint64_t)view, &was);
		if (was.in_target)
			targets_drop(d, view, VK_NULL_HANDLE);
	}
	d->DestroyImageView(dev, view, alloc);
}

// --- render passes ------------------------------------------------------------------------------------------------------

struct attachment
{
	VkFormat format;
	VkSampleCountFlagBits samples;
	VkAttachmentLoadOp load, stencil_load;
	VkAttachmentStoreOp store, stencil_store;
	VkImageLayout layout;
	VkFormat resolve_format; // UNDEFINED: not resolved
	VkImageLayout resolve_layout;
};
struct pass_key
{
	uint32_t n, view_mask;
	struct attachment color[8], depth;
};
struct pass
{
	struct pass *next;
	struct pass_key key;
	VkRenderPass rp;
};

static VkRenderPass pass_get(struct device *d, const struct pass_key *k)
{
	VkRenderPass rp = VK_NULL_HANDLE;
	pthread_mutex_lock(&d->lock);
	for (struct pass *p = d->passes; p && !rp; p = p->next)
		if (!memcmp(&p->key, k, sizeof(*k)))
			rp = p->rp;
	if (rp)
		goto out;
	VkAttachmentDescription desc[MAX_VIEWS];
	VkAttachmentReference color[8], resolve[8], depth = {VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED};
	uint32_t na = 0;
	bool resolves = false;
	for (uint32_t i = 0; i < k->n; i++) {
		const struct attachment *a = &k->color[i];
		color[i] = resolve[i] = (VkAttachmentReference){VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
		if (a->format == VK_FORMAT_UNDEFINED)
			continue;
		color[i] = (VkAttachmentReference){na, a->layout};
		desc[na++] = (VkAttachmentDescription){0, a->format, a->samples, a->load, a->store,
		                                       VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
		                                       a->layout, a->layout};
	}
	if (k->depth.format != VK_FORMAT_UNDEFINED) {
		const struct attachment *a = &k->depth;
		depth = (VkAttachmentReference){na, a->layout};
		desc[na++] = (VkAttachmentDescription){0, a->format, a->samples, a->load, a->store, a->stencil_load,
		                                       a->stencil_store, a->layout, a->layout};
	}
	for (uint32_t i = 0; i < k->n; i++) {
		const struct attachment *a = &k->color[i];
		if (a->format == VK_FORMAT_UNDEFINED || a->resolve_format == VK_FORMAT_UNDEFINED)
			continue;
		resolves = true;
		resolve[i] = (VkAttachmentReference){na, a->resolve_layout};
		// outside of the rendering's area the image keeps what it had
		desc[na++] = (VkAttachmentDescription){0, a->resolve_format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
		                                       VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
		                                       VK_ATTACHMENT_STORE_OP_DONT_CARE, a->resolve_layout, a->resolve_layout};
	}
	VkSubpassDescription sp = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
	                           .colorAttachmentCount = k->n,
	                           .pColorAttachments = color,
	                           .pResolveAttachments = resolves ? resolve : NULL,
	                           .pDepthStencilAttachment = depth.attachment != VK_ATTACHMENT_UNUSED ? &depth : NULL};
	VkRenderPassMultiviewCreateInfo mv = {VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO};
	mv.subpassCount = 1;
	mv.pViewMasks = &k->view_mask;
	VkRenderPassCreateInfo ci = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, k->view_mask ? &mv : NULL, 0, na, desc, 1, &sp, 0,
	                             NULL};
	struct pass *p = malloc(sizeof(*p));
	if (!p || d->CreateRenderPass(d->handle, &ci, NULL, &rp) != VK_SUCCESS) {
		free(p);
		rp = VK_NULL_HANDLE;
		goto out;
	}
	p->key = *k;
	p->rp = rp;
	p->next = d->passes;
	d->passes = p;
out:
	pthread_mutex_unlock(&d->lock);
	return rp;
}

//! The layouts of synchronization2 that name no aspect, on an attachment.
static VkImageLayout color_layout(VkImageLayout l)
{
	return l == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL  ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
	       : l == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
	                                                : l;
}
static bool reads_only(VkImageLayout l)
{
	return l == VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL || l == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL ||
	       l == VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL || l == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
}
//! One layout for both aspects (an attachment of Vulkan 1.1 has one). UNDEFINED: that aspect is not attached.
static VkImageLayout depth_layout(VkImageLayout dl, VkImageLayout sl)
{
	if (dl == VK_IMAGE_LAYOUT_UNDEFINED)
		dl = sl;
	if (sl == VK_IMAGE_LAYOUT_UNDEFINED)
		sl = dl;
	if (dl == sl && dl != VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL && dl != VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL &&
	    (dl < VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL || dl > VK_IMAGE_LAYOUT_STENCIL_READ_ONLY_OPTIMAL))
		return dl;
	// the two mixed ones, which Vulkan 1.1 has, say what each aspect is
	bool dr = reads_only(dl) || dl == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL;
	bool sr = reads_only(sl) || sl == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_STENCIL_READ_ONLY_OPTIMAL;
	return dr && sr ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
	       : dr     ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL
	       : sr     ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_STENCIL_READ_ONLY_OPTIMAL
	                : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
}

//! NONE keeps the contents: loading and storing them does as well, for a little bandwidth.
static VkAttachmentLoadOp load_op(VkAttachmentLoadOp op, bool resumed)
{
	return resumed || op == VK_ATTACHMENT_LOAD_OP_NONE_KHR ? VK_ATTACHMENT_LOAD_OP_LOAD : op;
}
static VkAttachmentStoreOp store_op(VkAttachmentStoreOp op, bool suspended)
{
	return suspended || op == VK_ATTACHMENT_STORE_OP_NONE ? VK_ATTACHMENT_STORE_OP_STORE : op;
}

//! The format and the size behind a view. false: a view this layer has not seen made.
static bool view_info(struct device *d, VkImageView view, struct node *out)
{
	pthread_mutex_lock(&d->lock);
	const struct node *v = node_find(d, N_VIEW, (uint64_t)view);
	if (v)
		*out = *v;
	pthread_mutex_unlock(&d->lock);
	return v != NULL;
}

static VKAPI_ATTR void VKAPI_CALL CmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo *ri)
{
	struct device *d = device_of(cb);
	if (!d->rendering) {
		d->CmdBeginRendering(cb, ri);
		return;
	}
	const bool resumed = ri->flags & VK_RENDERING_RESUMING_BIT, suspended = ri->flags & VK_RENDERING_SUSPENDING_BIT;
	struct pass_key k;
	memset(&k, 0, sizeof(k)); // compared with memcmp
	VkImageView views[MAX_VIEWS];
	VkClearValue clears[MAX_VIEWS];
	memset(clears, 0, sizeof(clears));
	uint32_t n = 0, w = UINT32_MAX, h = UINT32_MAX;
	struct node v = {0};
#define SEEN(view)                                                                                                     \
	do {                                                                                                           \
		if (!view_info(d, view, &v)) {                                                                         \
			SAY_ONCE("vkCmdBeginRendering: a view this layer has not seen made, nothing is drawn");        \
			return;                                                                                        \
		}                                                                                                      \
		if (v.w) {                                                                                             \
			w = v.w < w ? v.w : w;                                                                         \
			h = v.h < h ? v.h : h;                                                                         \
		}                                                                                                      \
	} while (0)
	k.n = ri->colorAttachmentCount < 8 ? ri->colorAttachmentCount : 8;
	k.view_mask = ri->viewMask;
	for (uint32_t i = 0; i < k.n; i++) {
		const VkRenderingAttachmentInfo *a = &ri->pColorAttachments[i];
		if (!a->imageView)
			continue;
		SEEN(a->imageView);
		k.color[i].format = v.format;
		k.color[i].samples = v.samples;
		k.color[i].load = load_op(a->loadOp, resumed);
		k.color[i].store = store_op(a->storeOp, suspended);
		k.color[i].layout = color_layout(a->imageLayout);
		clears[n] = a->clearValue;
		views[n++] = a->imageView;
	}
	const VkRenderingAttachmentInfo *da = ri->pDepthAttachment, *sa = ri->pStencilAttachment;
	if (da && !da->imageView)
		da = NULL;
	if (sa && !sa->imageView)
		sa = NULL;
	if (da || sa) {
		SEEN((da ? da : sa)->imageView);
		// the aspect that is not attached keeps its contents
		k.depth.format = v.format;
		k.depth.samples = v.samples;
		k.depth.load = da ? load_op(da->loadOp, resumed) : VK_ATTACHMENT_LOAD_OP_LOAD;
		k.depth.store = da ? store_op(da->storeOp, suspended) : VK_ATTACHMENT_STORE_OP_STORE;
		k.depth.stencil_load = !has_stencil(v.format) ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
		                       : sa                   ? load_op(sa->loadOp, resumed)
		                                              : VK_ATTACHMENT_LOAD_OP_LOAD;
		k.depth.stencil_store = !has_stencil(v.format) ? VK_ATTACHMENT_STORE_OP_DONT_CARE
		                        : sa                   ? store_op(sa->storeOp, suspended)
		                                               : VK_ATTACHMENT_STORE_OP_STORE;
		k.depth.layout = depth_layout(da ? da->imageLayout : VK_IMAGE_LAYOUT_UNDEFINED,
		                              sa ? sa->imageLayout : VK_IMAGE_LAYOUT_UNDEFINED);
		if (da)
			clears[n].depthStencil.depth = da->clearValue.depthStencil.depth;
		if (sa)
			clears[n].depthStencil.stencil = sa->clearValue.depthStencil.stencil;
		views[n++] = (da ? da : sa)->imageView;
		if ((da && da->resolveMode && da->resolveImageView) || (sa && sa->resolveMode && sa->resolveImageView))
			SAY_ONCE("vkCmdBeginRendering: depth or stencil resolve asked for, which is reported as absent: not done");
	}
	for (uint32_t i = 0; i < k.n; i++) { // the resolved images come last, as in pass_get
		const VkRenderingAttachmentInfo *a = &ri->pColorAttachments[i];
		if (!a->imageView || !a->resolveMode || !a->resolveImageView || suspended)
			continue; // (a suspended rendering is resolved at its end)
		SEEN(a->resolveImageView);
		k.color[i].resolve_format = v.format;
		k.color[i].resolve_layout = color_layout(a->resolveImageLayout);
		views[n++] = a->resolveImageView;
	}
#undef SEEN
	if (w == UINT32_MAX) {
		w = ri->renderArea.offset.x + ri->renderArea.extent.width;
		h = ri->renderArea.offset.y + ri->renderArea.extent.height;
	}
	VkRenderPass rp = pass_get(d, &k);
	VkFramebuffer fb = rp ? target_get(d, rp, views, n, w, h, ri->viewMask ? 1 : ri->layerCount) : VK_NULL_HANDLE;
	if (!fb) {
		SAY_ONCE("vkCmdBeginRendering: no render pass or framebuffer for it, nothing is drawn");
		return;
	}
	VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, rp, fb, ri->renderArea, n, clears};
	const VkDeviceGroupRenderPassBeginInfo *dg = find_struct(ri->pNext, VK_STRUCTURE_TYPE_DEVICE_GROUP_RENDER_PASS_BEGIN_INFO);
	VkDeviceGroupRenderPassBeginInfo dgc;
	if (dg) {
		dgc = *dg;
		dgc.pNext = NULL;
		bi.pNext = &dgc;
	}
	d->CmdBeginRenderPass(cb, &bi,
	                      ri->flags & VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT
	                          ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS
	                          : VK_SUBPASS_CONTENTS_INLINE);
}

static VKAPI_ATTR void VKAPI_CALL CmdEndRendering(VkCommandBuffer cb)
{
	struct device *d = device_of(cb);
	if (d->rendering)
		d->CmdEndRenderPass(cb);
	else
		d->CmdEndRendering(cb);
}

//! A render pass that a pipeline or a secondary command buffer can be made with: compatible means the same formats and
//! sample counts; operations, layouts and (with one subpass) resolved images do not count.
static VkRenderPass pass_compatible(struct device *d, uint32_t n, const VkFormat *colors, VkFormat depth, VkFormat stencil,
                                    uint32_t view_mask, VkSampleCountFlagBits samples)
{
	struct pass_key k;
	memset(&k, 0, sizeof(k));
	k.n = n < 8 ? n : 8;
	k.view_mask = view_mask;
	for (uint32_t i = 0; i < k.n; i++)
		if (colors[i] != VK_FORMAT_UNDEFINED) {
			k.color[i].format = colors[i];
			k.color[i].samples = samples;
			k.color[i].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		}
	k.depth.format = depth != VK_FORMAT_UNDEFINED ? depth : stencil;
	if (k.depth.format != VK_FORMAT_UNDEFINED) {
		k.depth.samples = samples;
		k.depth.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	}
	return pass_get(d, &k);
}

static VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *bi)
{
	struct device *d = device_of(cb);
	if (!bi->pInheritanceInfo || !(bi->flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT))
		return d->BeginCommandBuffer(cb, bi);
	VkCommandBufferBeginInfo b = *bi;
	VkCommandBufferInheritanceInfo inh = *bi->pInheritanceInfo;
	const VkCommandBufferInheritanceRenderingInfo *r =
	    find_struct(inh.pNext, VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO);
	if (r && d->rendering && !inh.renderPass) {
		inh.renderPass = pass_compatible(d, r->colorAttachmentCount, r->pColorAttachmentFormats, r->depthAttachmentFormat,
		                                 r->stencilAttachmentFormat, r->viewMask, r->rasterizationSamples);
		inh.subpass = 0;
		inh.framebuffer = VK_NULL_HANDLE;
		if (inh.pNext == r)
			inh.pNext = r->pNext;
	}
	if (inh.framebuffer && d->imageless) {
		pthread_mutex_lock(&d->lock);
		if (node_find(d, N_FRAMEBUFFER, (uint64_t)inh.framebuffer))
			inh.framebuffer = VK_NULL_HANDLE; // only a hint, and there is no such framebuffer below
		pthread_mutex_unlock(&d->lock);
	}
	b.pInheritanceInfo = &inh;
	return d->BeginCommandBuffer(cb, &b);
}

// --- imageless framebuffers ---------------------------------------------------------------------------------------------
// The handle is a number of ours; the framebuffer is made when the images are known, at vkCmdBeginRenderPass.

static VKAPI_ATTR VkResult VKAPI_CALL CreateFramebuffer(VkDevice dev, const VkFramebufferCreateInfo *ci,
                                                        const VkAllocationCallbacks *alloc, VkFramebuffer *out)
{
	struct device *d = device_of(dev);
	if (!d->imageless || !(ci->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT))
		return d->CreateFramebuffer(dev, ci, alloc, out);
	void *unique = malloc(16); // an address nobody else has: the driver's handles are addresses of its own objects
	if (!unique)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	*out = (VkFramebuffer)(uintptr_t)unique;
	node_add(d, &(struct node){.handle = (uint64_t)*out, .kind = N_FRAMEBUFFER, .w = ci->width, .h = ci->height,
	                           .layers = ci->layers});
	return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL DestroyFramebuffer(VkDevice dev, VkFramebuffer fb, const VkAllocationCallbacks *alloc)
{
	struct device *d = device_of(dev);
	if (fb && d->imageless && node_remove(d, N_FRAMEBUFFER, (uint64_t)fb, NULL))
		free((void *)(uintptr_t)fb);
	else
		d->DestroyFramebuffer(dev, fb, alloc);
}
static VKAPI_ATTR void VKAPI_CALL DestroyRenderPass(VkDevice dev, VkRenderPass rp, const VkAllocationCallbacks *alloc)
{
	struct device *d = device_of(dev);
	if (rp && d->imageless)
		targets_drop(d, VK_NULL_HANDLE, rp);
	d->DestroyRenderPass(dev, rp, alloc);
}

//! *bi with a framebuffer of the images named at begin time, when it is an imageless one.
static bool with_images(struct device *d, const VkRenderPassBeginInfo *bi, VkRenderPassBeginInfo *out)
{
	*out = *bi;
	if (!d->imageless)
		return true;
	struct node f = {0};
	pthread_mutex_lock(&d->lock);
	const struct node *n = node_find(d, N_FRAMEBUFFER, (uint64_t)bi->framebuffer);
	if (n)
		f = *n;
	pthread_mutex_unlock(&d->lock);
	if (!f.handle)
		return true;
	const VkRenderPassAttachmentBeginInfo *a = find_struct(bi->pNext, VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO);
	out->framebuffer =
	    target_get(d, bi->renderPass, a ? a->pAttachments : NULL, a ? a->attachmentCount : 0, f.w, f.h, f.layers);
	if (a && out->pNext == a)
		out->pNext = a->pNext;
	if (!out->framebuffer)
		SAY_ONCE("vkCmdBeginRenderPass: no framebuffer for these images, nothing is drawn");
	return out->framebuffer != VK_NULL_HANDLE;
}
static VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi, VkSubpassContents c)
{
	struct device *d = device_of(cb);
	VkRenderPassBeginInfo b;
	if (with_images(d, bi, &b))
		d->CmdBeginRenderPass(cb, &b, c);
}
static VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass2(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi,
                                                      const VkSubpassBeginInfo *s)
{
	struct device *d = device_of(cb);
	VkRenderPassBeginInfo b;
	if (with_images(d, bi, &b))
		d->CmdBeginRenderPass2(cb, &b, s);
}

static void rendering_done(struct device *d)
{
	for (uint32_t i = 0; i < d->ntargets; i++) {
		d->DestroyFramebuffer(d->handle, d->targets[i]->fb, NULL);
		free(d->targets[i]);
	}
	free(d->targets);
	while (d->passes) {
		struct pass *p = d->passes;
		d->passes = p->next;
		d->DestroyRenderPass(d->handle, p->rp, NULL);
		free(p);
	}
	for (uint32_t i = 0; i < NODES; i++)
		while (d->nodes[i]) {
			struct node *n = d->nodes[i];
			d->nodes[i] = n->next;
			free(n);
		}
}
