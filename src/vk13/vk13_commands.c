// vk13_commands.c: shaders, pipelines, host query reset, copy_commands2, maintenance4. Part of vk13.c (included by it).

// --- shaders ----------------------------------------------------------------------------------------------------------

static VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice dev, const VkShaderModuleCreateInfo *ci,
                                                         const VkAllocationCallbacks *alloc, VkShaderModule *out)
{
	struct device *d = device_of(dev);
	uint32_t *code = NULL, words = 0;
	const char *error = NULL;
	const bool demote = d->caps->f[F_shaderDemoteToHelperInvocation];
	int r = q1spv_lower(ci->pCode, (uint32_t)(ci->codeSize / 4), demote, &code, &words, &error);
	if (r < 0) {
		say("a shader needs what SPIR-V 1.3 lacks: %s", error);
		return VK_ERROR_UNKNOWN; // the driver would take it and draw anything, or crash
	}
	if (r == 0)
		return d->CreateShaderModule(dev, ci, alloc, out);
	VkShaderModuleCreateInfo c = *ci;
	c.pCode = code;
	c.codeSize = words * 4ul;
	VkResult res = d->CreateShaderModule(dev, &c, alloc, out);
	free(code);
	return res;
}

// --- pipelines --------------------------------------------------------------------------------------------------------

//! The stage without what subgroup_size_control added: with one size, "may vary" and "full size asked" change nothing.
static void plain_stage(struct device *d, VkPipelineShaderStageCreateInfo *s)
{
	if (ours(d->caps, "VK_EXT_subgroup_size_control"))
		s->flags &= ~(VkPipelineShaderStageCreateFlags)(VK_PIPELINE_SHADER_STAGE_CREATE_ALLOW_VARYING_SUBGROUP_SIZE_BIT |
		                                                VK_PIPELINE_SHADER_STAGE_CREATE_REQUIRE_FULL_SUBGROUPS_BIT);
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateComputePipelines(VkDevice dev, VkPipelineCache cache, uint32_t n,
                                                             const VkComputePipelineCreateInfo *ci,
                                                             const VkAllocationCallbacks *alloc, VkPipeline *out)
{
	struct device *d = device_of(dev);
	bool flags = false;
	for (uint32_t i = 0; i < n; i++)
		flags |= ci[i].stage.flags != 0;
	VkComputePipelineCreateInfo *c = flags ? malloc(n * sizeof(*c)) : NULL;
	if (!c)
		return d->CreateComputePipelines(dev, cache, n, ci, alloc, out);
	memcpy(c, ci, n * sizeof(*c));
	for (uint32_t i = 0; i < n; i++)
		plain_stage(d, &c[i].stage);
	VkResult r = d->CreateComputePipelines(dev, cache, n, c, alloc, out);
	free(c);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice dev, VkPipelineCache cache, uint32_t n,
                                                              const VkGraphicsPipelineCreateInfo *ci,
                                                              const VkAllocationCallbacks *alloc, VkPipeline *out)
{
	struct device *d = device_of(dev);
	uint32_t stages = 0;
	bool change = false;
	for (uint32_t i = 0; i < n; i++) {
		stages += ci[i].stageCount;
		change |= d->rendering && !ci[i].renderPass;
		for (uint32_t k = 0; k < ci[i].stageCount; k++)
			change |= ci[i].pStages[k].flags != 0;
	}
	if (!change)
		return d->CreateGraphicsPipelines(dev, cache, n, ci, alloc, out);
	VkGraphicsPipelineCreateInfo *c = malloc(n * sizeof(*c));
	VkPipelineShaderStageCreateInfo *st = malloc((stages + 1) * sizeof(*st));
	VkResult r = VK_ERROR_OUT_OF_HOST_MEMORY;
	if (!c || !st)
		goto out;
	memcpy(c, ci, n * sizeof(*c));
	uint32_t at = 0;
	for (uint32_t i = 0; i < n; i++) {
		memcpy(st + at, ci[i].pStages, ci[i].stageCount * sizeof(*st));
		c[i].pStages = st + at;
		for (uint32_t k = 0; k < ci[i].stageCount; k++)
			plain_stage(d, &st[at + k]);
		at += ci[i].stageCount;
		if (!d->rendering || ci[i].renderPass)
			continue;
		const VkPipelineRenderingCreateInfo *pr = find_struct(ci[i].pNext, VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
		c[i].renderPass = pass_compatible(
		    d, pr ? pr->colorAttachmentCount : 0, pr ? pr->pColorAttachmentFormats : NULL,
		    pr ? pr->depthAttachmentFormat : VK_FORMAT_UNDEFINED, pr ? pr->stencilAttachmentFormat : VK_FORMAT_UNDEFINED,
		    pr ? pr->viewMask : 0,
		    ci[i].pMultisampleState && !(ci[i].pRasterizationState && ci[i].pRasterizationState->rasterizerDiscardEnable)
		        ? ci[i].pMultisampleState->rasterizationSamples
		        : VK_SAMPLE_COUNT_1_BIT);
		c[i].subpass = 0;
		if (pr && c[i].pNext == pr)
			c[i].pNext = pr->pNext;
		if (!c[i].renderPass)
			goto out;
	}
	r = d->CreateGraphicsPipelines(dev, cache, n, c, alloc, out);
out:
	free(c);
	free(st);
	return r;
}

// --- host query reset ---------------------------------------------------------------------------------------------------
// vkResetQueryPool notes the queries; the next submission takes the reset with it, in front of the application's work. Until
// then vkGetQueryPoolResults answers what a reset query answers, without asking the driver. No thread, no wait, except
// for a program that uses several queues: there the next submission may not be the one that uses the queries, so the reset
// is waited for.

static struct queue *queue_get(struct device *d, VkQueue q)
{
	for (uint32_t i = 0; i < __atomic_load_n(&d->nqueues, __ATOMIC_ACQUIRE); i++)
		if (d->queues[i]->handle == q)
			return d->queues[i];
	return NULL;
}
static void queue_seen(struct device *d, VkQueue q, uint32_t family)
{
	if (!q || !d->query_reset || queue_get(d, q))
		return;
	struct queue *n = calloc(1, sizeof(*n));
	pthread_mutex_lock(&d->lock);
	if (n && d->nqueues < COUNT(d->queues) && !queue_get(d, q)) {
		n->handle = q;
		n->family = family;
		pthread_mutex_init(&n->lock, NULL);
		d->queues[d->nqueues] = n;
		__atomic_store_n(&d->nqueues, d->nqueues + 1, __ATOMIC_RELEASE);
		n = NULL;
	}
	pthread_mutex_unlock(&d->lock);
	free(n);
}
static VKAPI_ATTR void VKAPI_CALL GetDeviceQueue(VkDevice dev, uint32_t family, uint32_t index, VkQueue *out)
{
	struct device *d = device_of(dev);
	d->GetDeviceQueue(dev, family, index, out);
	queue_seen(d, *out, family);
}
static VKAPI_ATTR void VKAPI_CALL GetDeviceQueue2(VkDevice dev, const VkDeviceQueueInfo2 *info, VkQueue *out)
{
	struct device *d = device_of(dev);
	d->GetDeviceQueue2(dev, info, out);
	queue_seen(d, *out, info->queueFamilyIndex);
}

//! A command buffer of ours on this queue that the GPU is done with.
static struct reset_slot *slot_get(struct device *d, struct queue *q) // q->lock held
{
	struct reset_slot *s = &q->slots[q->next_slot];
	if (!q->pool) {
		VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL,
		                              VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, q->family};
		if (d->CreateCommandPool(d->handle, &pi, NULL, &q->pool) != VK_SUCCESS)
			return NULL;
	}
	if (!s->cb) {
		VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, q->pool,
		                                  VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
		VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		VkCommandBuffer cb;
		if (d->AllocateCommandBuffers(d->handle, &ai, &cb) != VK_SUCCESS)
			return NULL;
		if (d->set_loader_data)
			d->set_loader_data(d->handle, cb);
		if (d->CreateFence(d->handle, &fi, NULL, &s->fence) != VK_SUCCESS)
			return NULL; // (the command buffer goes with its pool)
		s->cb = cb;
	}
	if (s->used) {
		if (d->WaitForFences(d->handle, 1, &s->fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS ||
		    d->ResetFences(d->handle, 1, &s->fence) != VK_SUCCESS)
			return NULL;
		s->used = false;
	}
	q->next_slot = (q->next_slot + 1) % COUNT(q->slots);
	return s;
}

static VkResult resets_flush(struct device *d, struct queue *q) // q->lock held
{
	pthread_mutex_lock(&d->lock);
	struct query_reset *r = d->resets;
	uint32_t n = d->nresets;
	d->resets = NULL;
	d->nresets = d->cresets = 0;
	pthread_mutex_unlock(&d->lock);
	if (!n) {
		free(r);
		return VK_SUCCESS;
	}
	VkResult res = VK_ERROR_OUT_OF_HOST_MEMORY;
	struct reset_slot *s = slot_get(d, q);
	if (!s)
		goto out;
	VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL,
	                               VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
	if ((res = d->BeginCommandBuffer(s->cb, &bi)) != VK_SUCCESS)
		goto out;
	for (uint32_t i = 0; i < n; i++)
		if (r[i].count)
			d->CmdResetQueryPool(s->cb, r[i].pool, r[i].first, r[i].count);
	if ((res = d->EndCommandBuffer(s->cb)) != VK_SUCCESS)
		goto out;
	VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &s->cb, 0, NULL};
	res = d->QueueSubmit(q->handle, 1, &si, s->fence);
	s->used = res == VK_SUCCESS;
	if (s->used && d->nqueues > 1)
		res = d->WaitForFences(d->handle, 1, &s->fence, VK_TRUE, UINT64_MAX);
out:
	if (res != VK_SUCCESS)
		say("vkResetQueryPool: the reset could not be submitted (%d)", res);
	free(r);
	return res;
}

static VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit(VkQueue h, uint32_t n, const VkSubmitInfo *si, VkFence fence)
{
	struct device *d = device_of(h);
	struct queue *q = d->query_reset ? queue_get(d, h) : NULL;
	if (!q)
		return d->QueueSubmit(h, n, si, fence);
	pthread_mutex_lock(&q->lock);
	VkResult r = n ? resets_flush(d, q) : VK_SUCCESS;
	if (r == VK_SUCCESS)
		r = d->QueueSubmit(h, n, si, fence);
	pthread_mutex_unlock(&q->lock);
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit2(VkQueue h, uint32_t n, const VkSubmitInfo2 *si, VkFence fence)
{
	struct device *d = device_of(h);
	struct queue *q = d->query_reset ? queue_get(d, h) : NULL;
	if (!q)
		return d->QueueSubmit2(h, n, si, fence);
	pthread_mutex_lock(&q->lock);
	VkResult r = n ? resets_flush(d, q) : VK_SUCCESS;
	if (r == VK_SUCCESS)
		r = d->QueueSubmit2(h, n, si, fence);
	pthread_mutex_unlock(&q->lock);
	return r;
}

static VKAPI_ATTR void VKAPI_CALL ResetQueryPool(VkDevice dev, VkQueryPool pool, uint32_t first, uint32_t count)
{
	struct device *d = device_of(dev);
	if (!d->query_reset) {
		d->ResetQueryPool(dev, pool, first, count);
		return;
	}
	pthread_mutex_lock(&d->lock);
	for (uint32_t i = 0; i < d->nresets; i++) { // most programs reset their pool one query after the other
		struct query_reset *r = &d->resets[i];
		if (r->pool == pool && first >= r->first && first <= r->first + r->count) {
			uint32_t end = first + count > r->first + r->count ? first + count : r->first + r->count;
			r->count = end - r->first;
			goto out;
		}
	}
	if (d->nresets == d->cresets) {
		uint32_t cap = d->cresets ? 2 * d->cresets : 16;
		struct query_reset *p = realloc(d->resets, cap * sizeof(*p));
		if (!p) {
			say("vkResetQueryPool: out of memory");
			goto out;
		}
		d->resets = p;
		d->cresets = cap;
	}
	d->resets[d->nresets++] = (struct query_reset){pool, first, count};
out:
	pthread_mutex_unlock(&d->lock);
}

static bool is_reset(struct device *d, VkQueryPool pool, uint32_t query) // d->lock held
{
	for (uint32_t i = 0; i < d->nresets; i++)
		if (d->resets[i].pool == pool && query >= d->resets[i].first && query - d->resets[i].first < d->resets[i].count)
			return true;
	return false;
}

static VKAPI_ATTR VkResult VKAPI_CALL GetQueryPoolResults(VkDevice dev, VkQueryPool pool, uint32_t first, uint32_t count,
                                                          size_t size, void *data, VkDeviceSize stride,
                                                          VkQueryResultFlags flags)
{
	struct device *d = device_of(dev);
	bool any = false;
	if (d->query_reset) {
		pthread_mutex_lock(&d->lock);
		for (uint32_t i = 0; i < d->nresets; i++)
			any |= d->resets[i].pool == pool;
		pthread_mutex_unlock(&d->lock);
	}
	if (!any)
		return d->GetQueryPoolResults(dev, pool, first, count, size, data, stride, flags);
	VkResult res = VK_SUCCESS;
	const size_t word = flags & VK_QUERY_RESULT_64_BIT ? 8 : 4;
	for (uint32_t i = 0; i < count; i++) {
		char *at = (char *)data + i * stride;
		size_t left = size - i * (size_t)stride;
		pthread_mutex_lock(&d->lock);
		bool reset = is_reset(d, pool, first + i);
		pthread_mutex_unlock(&d->lock);
		if (!reset) {
			VkResult r = d->GetQueryPoolResults(dev, pool, first + i, 1, left, at, stride, flags);
			if (r != VK_SUCCESS)
				res = r;
			if (r < 0)
				return r;
			continue;
		}
		// Not available. One value per query and its availability: the driver has no pipeline statistics.
		if (flags & VK_QUERY_RESULT_PARTIAL_BIT)
			memset(at, 0, word);
		if (flags & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT)
			memset(at + word, 0, word);
		else if (!(flags & VK_QUERY_RESULT_PARTIAL_BIT))
			res = VK_NOT_READY;
		if (!(flags & VK_QUERY_RESULT_PARTIAL_BIT))
			res = VK_NOT_READY;
	}
	return res;
}

static VKAPI_ATTR void VKAPI_CALL DestroyQueryPool(VkDevice dev, VkQueryPool pool, const VkAllocationCallbacks *alloc)
{
	struct device *d = device_of(dev);
	if (d->query_reset) {
		pthread_mutex_lock(&d->lock);
		for (uint32_t i = 0; i < d->nresets; i++)
			if (d->resets[i].pool == pool)
				d->resets[i].count = 0;
		uint32_t n = 0;
		for (uint32_t i = 0; i < d->nresets; i++)
			if (d->resets[i].count)
				d->resets[n++] = d->resets[i];
		d->nresets = n;
		pthread_mutex_unlock(&d->lock);
	}
	d->DestroyQueryPool(dev, pool, alloc);
}

// --- copy_commands2 -------------------------------------------------------------------------------------------------------
// The same commands with room for more: each region's structure without its sType and pNext.

#define COPY2(Name, Info, Region2, Region, first, nregions, regions, CALL)                                             \
	static VKAPI_ATTR void VKAPI_CALL Name##2(VkCommandBuffer cb, const Info *i)                                   \
	{                                                                                                              \
		struct device *d = device_of(cb);                                                                      \
		if (!d->copy2) {                                                                                       \
			d->Name##2(cb, i);                                                                             \
			return;                                                                                        \
		}                                                                                                      \
		_Static_assert(sizeof(Region2) - offsetof(Region2, first) >= sizeof(Region), "same fields");           \
		if (!i->nregions)                                                                                      \
			return;                                                                                        \
		Region few[16], *r = i->nregions <= 16 ? few : malloc(i->nregions * sizeof(*r));                       \
		if (!r)                                                                                                \
			return;                                                                                        \
		for (uint32_t k = 0; k < i->nregions; k++)                                                             \
			memcpy(&r[k], &i->regions[k].first, sizeof(*r));                                               \
		CALL;                                                                                                  \
		if (r != few)                                                                                          \
			free(r);                                                                                       \
	}
COPY2(CmdCopyBuffer, VkCopyBufferInfo2, VkBufferCopy2, VkBufferCopy, srcOffset, regionCount, pRegions,
      d->CmdCopyBuffer(cb, i->srcBuffer, i->dstBuffer, i->regionCount, r))
COPY2(CmdCopyImage, VkCopyImageInfo2, VkImageCopy2, VkImageCopy, srcSubresource, regionCount, pRegions,
      d->CmdCopyImage(cb, i->srcImage, i->srcImageLayout, i->dstImage, i->dstImageLayout, i->regionCount, r))
COPY2(CmdBlitImage, VkBlitImageInfo2, VkImageBlit2, VkImageBlit, srcSubresource, regionCount, pRegions,
      d->CmdBlitImage(cb, i->srcImage, i->srcImageLayout, i->dstImage, i->dstImageLayout, i->regionCount, r, i->filter))
COPY2(CmdCopyBufferToImage, VkCopyBufferToImageInfo2, VkBufferImageCopy2, VkBufferImageCopy, bufferOffset, regionCount,
      pRegions, d->CmdCopyBufferToImage(cb, i->srcBuffer, i->dstImage, i->dstImageLayout, i->regionCount, r))
COPY2(CmdCopyImageToBuffer, VkCopyImageToBufferInfo2, VkBufferImageCopy2, VkBufferImageCopy, bufferOffset, regionCount,
      pRegions, d->CmdCopyImageToBuffer(cb, i->srcImage, i->srcImageLayout, i->dstBuffer, i->regionCount, r))
COPY2(CmdResolveImage, VkResolveImageInfo2, VkImageResolve2, VkImageResolve, srcSubresource, regionCount, pRegions,
      d->CmdResolveImage(cb, i->srcImage, i->srcImageLayout, i->dstImage, i->dstImageLayout, i->regionCount, r))

// --- maintenance4 -----------------------------------------------------------------------------------------------------------
// The requirements of an object that does not exist: it is made, asked, and destroyed.

static VKAPI_ATTR void VKAPI_CALL GetDeviceBufferMemoryRequirements(VkDevice dev, const VkDeviceBufferMemoryRequirements *info,
                                                                    VkMemoryRequirements2 *out)
{
	struct device *d = device_of(dev);
	if (!d->maintenance4) {
		d->GetDeviceBufferMemoryRequirements(dev, info, out);
		return;
	}
	VkBuffer b;
	if (d->CreateBuffer(dev, info->pCreateInfo, NULL, &b) != VK_SUCCESS)
		return;
	VkBufferMemoryRequirementsInfo2 i = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, NULL, b};
	d->GetBufferMemoryRequirements2(dev, &i, out);
	d->DestroyBuffer(dev, b, NULL);
}
static VKAPI_ATTR void VKAPI_CALL GetDeviceImageMemoryRequirements(VkDevice dev, const VkDeviceImageMemoryRequirements *info,
                                                                   VkMemoryRequirements2 *out)
{
	struct device *d = device_of(dev);
	if (!d->maintenance4) {
		d->GetDeviceImageMemoryRequirements(dev, info, out);
		return;
	}
	VkImage im;
	if (CreateImage(dev, info->pCreateInfo, NULL, &im) != VK_SUCCESS)
		return;
	VkImagePlaneMemoryRequirementsInfo plane = {VK_STRUCTURE_TYPE_IMAGE_PLANE_MEMORY_REQUIREMENTS_INFO, NULL, info->planeAspect};
	VkImageMemoryRequirementsInfo2 i = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
	                                    info->pCreateInfo->flags & VK_IMAGE_CREATE_DISJOINT_BIT ? &plane : NULL, im};
	d->GetImageMemoryRequirements2(dev, &i, out);
	DestroyImage(dev, im, NULL);
}
static VKAPI_ATTR void VKAPI_CALL GetDeviceImageSparseMemoryRequirements(VkDevice dev,
                                                                         const VkDeviceImageMemoryRequirements *info,
                                                                         uint32_t *n, VkSparseImageMemoryRequirements2 *out)
{
	struct device *d = device_of(dev);
	if (d->maintenance4)
		*n = 0; // the driver has no sparse images
	else
		d->GetDeviceImageSparseMemoryRequirements(dev, info, n, out);
}

//! With maintenance4 a pipeline layout may go as soon as its pipelines are made, while they are still used. The driver may
//! look at it later, so it stays until the device goes: a few hundred bytes each, and programs have few.
static VKAPI_ATTR void VKAPI_CALL DestroyPipelineLayout(VkDevice dev, VkPipelineLayout l, const VkAllocationCallbacks *alloc)
{
	struct device *d = device_of(dev);
	bool kept = false;
	if (l && d->maintenance4 && !alloc) {
		pthread_mutex_lock(&d->lock);
		if (d->nlayouts == d->clayouts) {
			uint32_t cap = d->clayouts ? 2 * d->clayouts : 64;
			VkPipelineLayout *p = realloc(d->layouts, cap * sizeof(*p));
			if (p) {
				d->layouts = p;
				d->clayouts = cap;
			}
		}
		if ((kept = d->nlayouts < d->clayouts))
			d->layouts[d->nlayouts++] = l;
		pthread_mutex_unlock(&d->lock);
	}
	if (!kept)
		d->DestroyPipelineLayout(dev, l, alloc);
}

static void commands_done(struct device *d)
{
	for (uint32_t i = 0; i < d->nqueues; i++) {
		struct queue *q = d->queues[i];
		for (uint32_t k = 0; k < COUNT(q->slots); k++)
			if (q->slots[k].cb)
				d->DestroyFence(d->handle, q->slots[k].fence, NULL);
		if (q->pool)
			d->DestroyCommandPool(d->handle, q->pool, NULL);
		pthread_mutex_destroy(&q->lock);
		free(q);
	}
	free(d->resets);
	for (uint32_t i = 0; i < d->nlayouts; i++)
		d->DestroyPipelineLayout(d->handle, d->layouts[i], NULL);
	free(d->layouts);
}
