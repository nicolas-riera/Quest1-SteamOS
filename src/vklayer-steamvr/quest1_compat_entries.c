// quest1_compat_entries: the device functions the layer takes for itself.
// Part of quest1_compat.c (included by it, in this order: one translation unit).

static VKAPI_ATTR void VKAPI_CALL noop_cmd(void) {}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char *name)
{
	if (fx_level() >= 2 && (strstr(name, "Render") || strstr(name, "BeginQuery")))
		LOG("GetDeviceProcAddr %s\n", name);
	PFN_vkVoidFunction f = device_intercept(name);
	if (!f)
		f = debug_utils_stub(name);
	if (!f)
		f = qd_proc(name);
	if (f)
		return f;
	struct device *d = device_of(device);
	f = d->gdpa(device, name);
	// entry points of the advertised-only extensions (EDS3) are no-ops: SteamVR only calls them
	// from the facet renderer and motion smoothing, both off
	if (!f && strncmp(name, "vkCmdSet", 8) == 0 && strstr(name, "EXT"))
		f = (PFN_vkVoidFunction)noop_cmd;
	return f;
}

static PFN_vkVoidFunction device_intercept(const char *name)
{
	PFN_vkVoidFunction fxf = fx_proc(name);
	if (!fxf)
		fxf = qwc_proc(name); // SteamVR's web helper (quest1_webcopy.c)
	if (fxf)
		return fxf;
#define I(n, fn)                                                                                                       \
	if (strcmp(name, n) == 0)                                                                                      \
		return (PFN_vkVoidFunction)fn;
	I("vkGetDeviceProcAddr", GetDeviceProcAddr)
	I("vkDestroyDevice", DestroyDevice)
	I("vkCreateSemaphore", CreateSemaphore)
	I("vkDestroySemaphore", DestroySemaphore)
	I("vkGetSemaphoreCounterValue", GetSemaphoreCounterValue)
	I("vkGetSemaphoreCounterValueKHR", GetSemaphoreCounterValue)
	I("vkSignalSemaphore", SignalSemaphore)
	I("vkSignalSemaphoreKHR", SignalSemaphore)
	I("vkWaitSemaphores", WaitSemaphores)
	I("vkWaitSemaphoresKHR", WaitSemaphores)
	I("vkGetSemaphoreFdKHR", GetSemaphoreFdKHR)
	I("vkImportSemaphoreFdKHR", ImportSemaphoreFdKHR)
	I("vkQueueSubmit", QueueSubmit)
	I("vkQueueWaitIdle", QueueWaitIdle)
	I("vkCreateShaderModule", CreateShaderModule)
	I("vkDestroyShaderModule", DestroyShaderModule)
	I("vkCreateImage", CreateImage)
	I("vkAllocateMemory", AllocateMemory)
	I("vkWaitForFences", WaitForFences)
	I("vkDestroyFence", qd_DestroyFence)
	I("vkCreateGraphicsPipelines", CreateGraphicsPipelines)
	I("vkCreateDescriptorSetLayout", CreateDescriptorSetLayout)
	I("vkDestroyDescriptorSetLayout", DestroyDescriptorSetLayout)
	I("vkDestroyPipelineLayout", DestroyPipelineLayout)
	I("vkCreatePipelineLayout", CreatePipelineLayout)
	I("vkDestroyPipeline", DestroyPipeline)
	I("vkCreateRenderPass", CreateRenderPass)
	I("vkCreateBuffer", CreateBuffer)
	I("vkDestroyBuffer", DestroyBuffer)
	I("vkAllocateDescriptorSets", AllocateDescriptorSets)
	I("vkFreeDescriptorSets", FreeDescriptorSets)
	I("vkResetDescriptorPool", ResetDescriptorPool)
	I("vkDestroyDescriptorPool", DestroyDescriptorPool)
	I("vkUpdateDescriptorSets", UpdateDescriptorSets)
	I("vkUpdateDescriptorSetWithTemplate", UpdateDescriptorSetWithTemplate)
	I("vkUpdateDescriptorSetWithTemplateKHR", UpdateDescriptorSetWithTemplateKHR)
	I("vkCreateComputePipelines", CreateComputePipelines)
	I("vkDeviceWaitIdle", DeviceWaitIdle)
	I("vkGetQueryPoolResults", GetQueryPoolResults)
	I("vkDestroyQueryPool", DestroyQueryPool)
	I("vkCmdUpdateBuffer", CmdUpdateBuffer)
	I("vkCmdBindIndexBuffer", CmdBindIndexBuffer)
	I("vkCmdCopyBuffer", CmdCopyBuffer)
	I("vkBindBufferMemory", BindBufferMemory)
	I("vkBindBufferMemory2", BindBufferMemory2)
	I("vkBindBufferMemory2KHR", BindBufferMemory2)
	I("vkBindImageMemory", BindImageMemory)
	I("vkBindImageMemory2", BindImageMemory2)
	I("vkBindImageMemory2KHR", BindImageMemory2)
	I("vkGetImageSubresourceLayout", GetImageSubresourceLayout)
	I("vkGetMemoryFdPropertiesKHR", GetMemoryFdProperties)
	I("vkGetMemoryFdKHR", GetMemoryFd)
	I("vkGetImageDrmFormatModifierPropertiesEXT", GetImageDrmFormatModifierProperties)
	I("vkGetImageMemoryRequirements", GetImageMemoryRequirements)
	I("vkGetImageMemoryRequirements2", GetImageMemoryRequirements2)
	I("vkGetImageMemoryRequirements2KHR", GetImageMemoryRequirements2KHR)
	I("vkCreateImageView", CreateImageView)
	I("vkDestroyImage", DestroyImage)
	I("vkCmdPipelineBarrier", CmdPipelineBarrier) // (quest1_modifier.c, then quest1_scanout.c's when on)
	I("vkCreateSamplerYcbcrConversion", CreateSamplerYcbcrConversion)
	I("vkCreateSamplerYcbcrConversionKHR", CreateSamplerYcbcrConversionKHR)
	I("vkMapMemory", MapMemory)
	I("vkUnmapMemory", UnmapMemory)
	I("vkFreeMemory", FreeMemory)
	I("vkAllocateCommandBuffers", AllocateCommandBuffers)
	I("vkFreeCommandBuffers", FreeCommandBuffers)
	I("vkDestroyCommandPool", DestroyCommandPool)
	I("vkResetCommandBuffer", ResetCommandBuffer)
	I("vkResetCommandPool", ResetCommandPool)
	I("vkBeginCommandBuffer", BeginCommandBuffer)
#undef I
	return qs_enabled() ? NULL : qor_proc(name); // (a game's: quest1_apporder.c)
}
