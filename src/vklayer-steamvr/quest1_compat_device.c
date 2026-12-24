// quest1_compat_device: device creation and destruction: the dispatch table, queues, the worker.
// Part of quest1_compat.c (included by it, in this order: one translation unit).

// --- device creation -----------------------------------------------------------------------------------

static VKAPI_ATTR void VKAPI_CALL noop_cmd(void) {}

static PFN_vkVoidFunction device_intercept(const char *name);

//! Steam's browser process: steamwebhelper without a --type= argument (its children all have one).
static bool steam_browser_process(void)
{
	static int is = -1;
	if (is < 0) {
		char cl[8192];
		size_t n = 0;
		FILE *f = fopen("/proc/self/cmdline", "r");
		if (f) {
			n = fread(cl, 1, sizeof(cl), f);
			fclose(f);
		}
		bool typed = false;
		for (size_t i = 0; i + 7 <= n && !typed; i++)
			typed = (i == 0 || cl[i - 1] == 0) && !memcmp(cl + i, "--type=", 7);
		is = !strcmp(program_invocation_short_name, "steamwebhelper") && n > 0 && !typed;
	}
	return is;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci,
                                                   const VkAllocationCallbacks *alloc, VkDevice *out)
{
	VkLayerDeviceCreateInfo *chain = (VkLayerDeviceCreateInfo *)ci->pNext;
	while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
		chain = (VkLayerDeviceCreateInfo *)chain->pNext;
	if (!chain)
		return VK_ERROR_INITIALIZATION_FAILED;
	PFN_vkGetInstanceProcAddr gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	PFN_vkGetDeviceProcAddr gdpa = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
	chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
	struct instance *in = instance_of(pd);
	PFN_vkCreateDevice next_create = (PFN_vkCreateDevice)gipa(in->handle, "vkCreateDevice");

	// remove the advertised-only extensions and their feature structures
	const char **exts = calloc(ci->enabledExtensionCount + 4, sizeof(char *));
	uint32_t ne = 0;
	bool have_ahb = false, have_foreign = false;
	for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
		const char *e = ci->ppEnabledExtensionNames[i];
		have_ahb |= strcmp(e, VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME) == 0;
		have_foreign |= strcmp(e, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME) == 0;
		if (is_fake(e))
			LOG("emulating %s\n", e);
		else
			exts[ne++] = e;
	}
	// direct scanout imports gralloc buffers (quest1_scanout.c), and so does a dma-buf import (quest1_dmabuf.c)
	if (!have_ahb)
		exts[ne++] = VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME;
	if (!have_foreign)
		exts[ne++] = VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME;
	VkDeviceCreateInfo copy = *ci;
	copy.enabledExtensionCount = ne;
	copy.ppEnabledExtensionNames = exts;

	// vrcompositor asks for a REALTIME global-priority queue, which the blob refuses to everybody (VK_ERROR_NOT_PERMITTED; HIGH it
	// gives to who has CAP_SYS_NICE): drop the priority request, the one it gets is set below
	VkDeviceQueueCreateInfo queues[8];
	bool keep = getenv("QUEST1_COMPAT_KEEP_PRIORITY") != NULL;
	if (ci->queueCreateInfoCount <= 8) {
		for (uint32_t i = 0; i < ci->queueCreateInfoCount; i++)
			queues[i] = ci->pQueueCreateInfos[i];
		copy.pQueueCreateInfos = queues;
	}
	if (!keep && ci->queueCreateInfoCount <= 8) {
		for (uint32_t i = 0; i < ci->queueCreateInfoCount; i++) {
			const VkBaseInStructure **link = (const VkBaseInStructure **)&queues[i].pNext;
			while (*link) {
				if ((*link)->sType == VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR) {
					LOG("dropping the global priority of queue family %u\n", queues[i].queueFamilyIndex);
					// unlinked from our copy when first in the chain; deeper, this edits the
					// caller's chain (vrcompositor passes the priority struct alone)
					*link = (*link)->pNext;
					break;
				}
				link = (const VkBaseInStructure **)&(*link)->pNext;
			}
		}
	}

	// Steam's CEF processes draw their VR pages through vrclient's Vulkan renderer in GPU batches of up to ~40 ms.
	// At the default priority (kgsl MED) they shared vrcompositor's ring buffer, and vrcompositor waited behind
	// them and missed its frame. With LOW they go on the ring at the bottom.
	//
	// vrcompositor itself gets HIGH (2026-12-24; quest1_gpu_ring.h), alone on its ring: Monado is on the one above
	// (target_init_pre_vulkan, comp_window_mdp.c).
	//
	// Not Steam's browser process (2026-12-15). On ANGLE (src/v4l2shim/quest1_streamclient.c) its GPU work is small:
	// the upload of each page frame and vrclient's copy into the texture it shares with vrcompositor (3.6 ms a batch
	// in the median, 7 at most, ~12 a second). On the low ring, between the batches of Steam's GPU process (which
	// stays there, quest1_vkshim.c), the GPU process's batches grew from at most 17 ms of that ring's time to
	// hundreds of ms (643 ms in a 20 s kgsl trace), up to seconds now and then and once over 30 s: a context detached
	// meanwhile waited that long, kgsl took it for a hang and reset the GPU, and Monado lost its device (3 times in
	// two 45-minute soaks). Why the two processes slow each other down only on that ring, and only while vrcompositor
	// runs, was not found (not page faults, not the blob's tiled rendering; neither alone, with vrcompositor idle,
	// nor with the browser on llvmpipe). With the browser at the default priority, same trace: the GPU process's
	// batches at most 17 ms of ring time again, vrcompositor 71.6 fps.
	//
	// Chromium's GPU process ("chrome", the Flatpak browser shown in the dashboard through q1apps) too (2026-12-21):
	// at the default priority a WebGL page (a map dragged around) put 7 ms batches on vrcompositor's ring 40 times a
	// second, and vrcompositor fell to 41 fps (64 with the page left alone), Monado's warp with it: the whole view
	// juddered while the page ran.
	VkDeviceQueueGlobalPriorityCreateInfoKHR low[8];
	const char *prog = program_invocation_short_name;
	bool browser = steam_browser_process();
	if (browser && !keep)
		LOG("GPU priority kept: Steam's browser process (its pages' uploads, next to vrcompositor)\n");
	const bool high = !keep && ci->queueCreateInfoCount <= 8 && q1_high_ring_process(prog);
	if (high || (!keep && ci->queueCreateInfoCount <= 8 && q1_low_ring_process(prog, browser))) {
		PFN_vkEnumerateDeviceExtensionProperties enum_exts =
		    (PFN_vkEnumerateDeviceExtensionProperties)gipa(in->handle, "vkEnumerateDeviceExtensionProperties");
		uint32_t n = 0;
		VkExtensionProperties *props = NULL;
		bool have = false, enabled = false;
		if (enum_exts && enum_exts(pd, NULL, &n, NULL) == VK_SUCCESS && (props = calloc(n, sizeof(*props))) &&
		    enum_exts(pd, NULL, &n, props) >= 0)
			for (uint32_t i = 0; i < n; i++)
				have |= !strcmp(props[i].extensionName, VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME);
		free(props);
		for (uint32_t i = 0; i < ne; i++)
			enabled |= !strcmp(exts[i], VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME);
		if (have) {
			if (!enabled)
				exts[ne++] = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
			copy.enabledExtensionCount = ne;
			for (uint32_t i = 0; i < ci->queueCreateInfoCount; i++) {
				bool set = false;
				for (const VkBaseInStructure *p = queues[i].pNext; p; p = p->pNext)
					set |= p->sType == VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR;
				if (set)
					continue;
				low[i] = (VkDeviceQueueGlobalPriorityCreateInfoKHR){
				    VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR, queues[i].pNext,
				    high ? VK_QUEUE_GLOBAL_PRIORITY_HIGH_KHR : VK_QUEUE_GLOBAL_PRIORITY_LOW_KHR};
				queues[i].pNext = &low[i];
			}
			LOG("GPU priority %s\n", high ? "HIGH (below Monado, above the rest)" : "LOW (below vrcompositor)");
		}
	}

	VkResult r;
	uint64_t t0 = now_ns();
	WITH_UNLINKED(&copy, r = next_create(pd, &copy, alloc, out));
	if (r == VK_ERROR_NOT_PERMITTED_KHR && high) { // no CAP_SYS_NICE (steamvr-q1 gives it)
		LOG("GPU priority HIGH refused: the default one\n");
		for (uint32_t i = 0; i < ci->queueCreateInfoCount; i++)
			if (queues[i].pNext == &low[i])
				queues[i].pNext = low[i].pNext;
		WITH_UNLINKED(&copy, r = next_create(pd, &copy, alloc, out));
	}
	uint64_t t1 = now_ns();
	free(exts);
	if (r != VK_SUCCESS)
		return r;

	struct device *d = calloc(1, sizeof(*d));
	d->key = key_of(*out);
	d->handle = *out;
	d->gdpa = gdpa;
	if (ci->queueCreateInfoCount) {
		d->has_q0 = true;
		d->q0_family = ci->pQueueCreateInfos[0].queueFamilyIndex;
	}
#define GET(fn) d->fn = (PFN_vk##fn)gdpa(*out, "vk" #fn)
	GET(DestroyDevice);
	GET(CreateSemaphore);
	GET(DestroySemaphore);
	GET(QueueSubmit);
	GET(QueueWaitIdle);
	GET(CreateShaderModule);
	GET(DestroyShaderModule);
	GET(CreateImage);
	GET(AllocateMemory);
	GET(GetImageSubresourceLayout);
	GET(CreateGraphicsPipelines);
	GET(CreateDescriptorSetLayout);
	GET(DestroyDescriptorSetLayout);
	GET(CreatePipelineLayout);
	GET(DestroyPipeline);
	GET(CreateRenderPass);
	GET(CreateComputePipelines);
	GET(DeviceWaitIdle);
	GET(GetQueryPoolResults);
	GET(DestroyQueryPool);
	GET(CreateFence);
	GET(DestroyFence);
	GET(WaitForFences);
	GET(ResetFences);
	GET(GetFenceStatus);
	GET(GetSemaphoreFdKHR);
	GET(ImportSemaphoreFdKHR);
	GET(CmdUpdateBuffer);
	GET(CmdBindIndexBuffer);
	GET(CmdCopyBuffer);
	GET(BindBufferMemory);
	GET(BindBufferMemory2);
	if (!d->BindBufferMemory2)
		d->BindBufferMemory2 = (PFN_vkBindBufferMemory2)gdpa(*out, "vkBindBufferMemory2KHR");
	GET(BindImageMemory);
	GET(BindImageMemory2);
	if (!d->BindImageMemory2)
		d->BindImageMemory2 = (PFN_vkBindImageMemory2)gdpa(*out, "vkBindImageMemory2KHR");
	GET(GetImageMemoryRequirements);
	GET(GetImageMemoryRequirements2);
	d->GetImageMemoryRequirements2KHR =
	    (PFN_vkGetImageMemoryRequirements2)gdpa(*out, "vkGetImageMemoryRequirements2KHR");
	GET(CreateImageView);
	GET(CreateSamplerYcbcrConversion);
	d->CreateSamplerYcbcrConversionKHR =
	    (PFN_vkCreateSamplerYcbcrConversion)gdpa(*out, "vkCreateSamplerYcbcrConversionKHR");
	GET(MapMemory);
	GET(UnmapMemory);
	GET(FreeMemory);
	GET(CreateBuffer);
	GET(DestroyBuffer);
	GET(GetBufferMemoryRequirements);
	GET(AllocateCommandBuffers);
	GET(FreeCommandBuffers);
	GET(DestroyCommandPool);
	GET(BeginCommandBuffer);
#undef GET
	((PFN_vkGetPhysicalDeviceMemoryProperties)gipa(in->handle, "vkGetPhysicalDeviceMemoryProperties"))(pd, &d->memprops);
	pthread_mutex_init(&d->mutex, NULL);
	pthread_mutex_init(&d->queue_mutex, NULL);
	pthread_condattr_t ca;
	pthread_condattr_init(&ca);
	pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
	pthread_cond_init(&d->cond, &ca);
	pthread_condattr_destroy(&ca);
	pthread_create(&d->worker, NULL, worker_main, d);
	pthread_create(&d->completer, NULL, completer_main, d);
	uint64_t t2 = now_ns();
	pc_open(d, gdpa);
	uint64_t t3 = now_ns();
	LOG("timing: vkCreateDevice %llu us (create %llu us, cache %llu us)\n",
	    (unsigned long long)((t3 - t0) / 1000), (unsigned long long)((t1 - t0) / 1000),
	    (unsigned long long)((t3 - t2) / 1000));

	pthread_mutex_lock(&g_lock);
	int added = q1_reg_add(&g_devices, d);
	int live = g_devices.live;
	pthread_mutex_unlock(&g_lock);
	if (added != 0)
		LOG("device not recorded (out of memory)\n");
	LOG("device created (%d live)\n", live);
	qnv_prewarm(); // vrlink's frame buffers, seconds before the PC streams (quest1_modifier.c)
	return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks *alloc)
{
	if (!device)
		return;
	struct device *d = device_of(device);
	qr_forget(device, VK_NULL_HANDLE); // (quest1_compat_sync.c)
	drain(d);
	pc_close(d);
	fx_destroy(d);
	ub_drop(d, VK_NULL_HANDLE, NULL);
	pthread_mutex_lock(&d->mutex);
	d->stop = true;
	pthread_cond_broadcast(&d->cond);
	pthread_mutex_unlock(&d->mutex);
	pthread_join(d->worker, NULL);
	pthread_join(d->completer, NULL);
	for (uint32_t i = 0; i < d->fence_pool_count; i++)
		d->DestroyFence(device, d->fence_pool[i], NULL);
	qd_events_device_gone(d);
	pthread_mutex_lock(&g_lock);
	q1_reg_del(&g_devices, d);
	int live = g_devices.live;
	pthread_mutex_unlock(&g_lock);
	LOG("device destroyed (%d live)\n", live);
	PFN_vkDestroyDevice destroy = d->DestroyDevice;
	free(d);
	destroy(device, alloc);
}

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
	I("vkBeginCommandBuffer", BeginCommandBuffer)
#undef I
	return NULL;
}
