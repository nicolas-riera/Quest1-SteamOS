// quest1_compat_descriptors: buffers and descriptor sets, followed for the render pass merge.
// Part of quest1_compat.c (included by it, in this order: one translation unit).

// --- buffers and descriptor sets, followed for the render pass merge (quest1_rpmerge.c) -------------------

static VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice device, const VkBufferCreateInfo *ci,
                                                   const VkAllocationCallbacks *alloc, VkBuffer *out)
{
	VkResult r = device_of(device)->CreateBuffer(device, ci, alloc, out);
	if (r == VK_SUCCESS) {
		rm_note_buffer(*out, ci);
		su_note_buffer(*out, ci);
		qbm_note_buffer(*out, ci); // (quest1_backdrop.c)
	}
	return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice device, VkBuffer b, const VkAllocationCallbacks *alloc)
{
	ql_buffer_gone(b); // (quest1_live.c)
	qkd_gone((uint64_t)b); // (quest1_ctrls_draw.c)
	rm_forget_buffer(b);
	su_forget_buffer(b);
	u32_forget_buffer(b);
	qbm_forget((uint64_t)b); // (quest1_backdrop.c)
	device_of(device)->DestroyBuffer(device, b, alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL AllocateDescriptorSets(VkDevice device, const VkDescriptorSetAllocateInfo *ai,
                                                             VkDescriptorSet *out)
{
	static PFN_vkAllocateDescriptorSets next;
	if (!next)
		next = (PFN_vkAllocateDescriptorSets)device_of(device)->gdpa(device, "vkAllocateDescriptorSets");
	VkResult r = next(device, ai, out);
	if (r == VK_SUCCESS)
		rm_note_sets(device, ai, out);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL FreeDescriptorSets(VkDevice device, VkDescriptorPool pool, uint32_t n,
                                                         const VkDescriptorSet *sets)
{
	static PFN_vkFreeDescriptorSets next;
	if (!next)
		next = (PFN_vkFreeDescriptorSets)device_of(device)->gdpa(device, "vkFreeDescriptorSets");
	rm_forget_sets(device, n, sets);
	return next(device, pool, n, sets);
}

static VKAPI_ATTR VkResult VKAPI_CALL ResetDescriptorPool(VkDevice device, VkDescriptorPool pool, VkDescriptorPoolResetFlags flags)
{
	static PFN_vkResetDescriptorPool next;
	if (!next)
		next = (PFN_vkResetDescriptorPool)device_of(device)->gdpa(device, "vkResetDescriptorPool");
	rm_forget_pool(device, pool, false);
	return next(device, pool, flags);
}

static VKAPI_ATTR void VKAPI_CALL DestroyDescriptorPool(VkDevice device, VkDescriptorPool pool, const VkAllocationCallbacks *alloc)
{
	static PFN_vkDestroyDescriptorPool next;
	if (!next)
		next = (PFN_vkDestroyDescriptorPool)device_of(device)->gdpa(device, "vkDestroyDescriptorPool");
	rm_forget_pool(device, pool, true);
	next(device, pool, alloc);
}

static VKAPI_ATTR void VKAPI_CALL UpdateDescriptorSets(VkDevice device, uint32_t nw, const VkWriteDescriptorSet *w,
                                                      uint32_t nc, const VkCopyDescriptorSet *c)
{
	static PFN_vkUpdateDescriptorSets next;
	if (!next)
		next = (PFN_vkUpdateDescriptorSets)device_of(device)->gdpa(device, "vkUpdateDescriptorSets");
	rm_note_writes(nw, w, nc, c);
	qpg_note_writes(nw, w); // (quest1_pagecut.c)
	next(device, nw, w, nc, c);
}

static VKAPI_ATTR void VKAPI_CALL UpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet s,
                                                                 VkDescriptorUpdateTemplate t, const void *data)
{
	static PFN_vkUpdateDescriptorSetWithTemplate next;
	if (!next)
		next = (PFN_vkUpdateDescriptorSetWithTemplate)device_of(device)->gdpa(device, "vkUpdateDescriptorSetWithTemplate");
	rm_note_template_write(s);
	next(device, s, t, data);
}

static VKAPI_ATTR void VKAPI_CALL UpdateDescriptorSetWithTemplateKHR(VkDevice device, VkDescriptorSet s,
                                                                    VkDescriptorUpdateTemplate t, const void *data)
{
	static PFN_vkUpdateDescriptorSetWithTemplate next;
	if (!next)
		next = (PFN_vkUpdateDescriptorSetWithTemplate)device_of(device)->gdpa(device,
		                                                                    "vkUpdateDescriptorSetWithTemplateKHR");
	rm_note_template_write(s);
	next(device, s, t, data);
}
