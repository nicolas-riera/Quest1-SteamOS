// vk13_physdev.c: what the physical device answers. Part of vk13.c (included by it).

static uint32_t api_version(const struct caps *c)
{
	switch (profile()) {
	case 13: return VK_MAKE_API_VERSION(0, 1, 3, 0);
	case 12: return VK_MAKE_API_VERSION(0, 1, 2, 0);
	default: return c->props.apiVersion;
	}
}

//! The aggregate of Vulkan 1.2: everything the specification lists under descriptorIndexing.
static bool descriptor_indexing(const struct caps *c)
{
	static const enum feature_id need[] = {
	    F_shaderUniformTexelBufferArrayDynamicIndexing,
	    F_shaderStorageTexelBufferArrayDynamicIndexing,
	    F_shaderSampledImageArrayNonUniformIndexing,
	    F_shaderStorageBufferArrayNonUniformIndexing,
	    F_shaderUniformTexelBufferArrayNonUniformIndexing,
	    F_descriptorBindingSampledImageUpdateAfterBind,
	    F_descriptorBindingStorageImageUpdateAfterBind,
	    F_descriptorBindingStorageBufferUpdateAfterBind,
	    F_descriptorBindingUniformTexelBufferUpdateAfterBind,
	    F_descriptorBindingStorageTexelBufferUpdateAfterBind,
	    F_descriptorBindingUpdateUnusedWhilePending,
	    F_descriptorBindingPartiallyBound,
	    F_runtimeDescriptorArray,
	};
	for (uint32_t i = 0; i < COUNT(need); i++)
		if (!c->f[need[i]])
			return false;
	return below_has(c, "VK_EXT_descriptor_indexing");
}

//! What the announced version requires and is not there.
static void report(const struct caps *c)
{
	if (profile() == 11)
		return;
	char line[1024];
	int n = snprintf(line, sizeof(line), "Vulkan 1.%d announced on a 1.%d driver. Required by it and NOT there:",
	                 profile() - 10, VK_API_VERSION_MINOR(c->props.apiVersion));
	uint32_t missing = 0;
#define MISS(name)                                                                                                     \
	do {                                                                                                           \
		missing++;                                                                                             \
		if (n < (int)sizeof(line))                                                                             \
			n += snprintf(line + n, sizeof(line) - n, " %s", name);                                        \
	} while (0)
	for (uint32_t i = 0; i < F_COUNT; i++)
		if (g_fields[i].req && g_fields[i].req <= profile() && !c->f[i])
			MISS(g_fields[i].name);
	MISS("subgroupBroadcastDynamicId");
	if (!below_has(c, "VK_KHR_depth_stencil_resolve"))
		MISS("depth/stencil resolve");
	if (profile() >= 13) {
		if (!below_has(c, "VK_EXT_extended_dynamic_state"))
			MISS("vkCmdSetCullMode and the dynamic states of its group");
		if (!below_has(c, "VK_EXT_extended_dynamic_state2"))
			MISS("vkCmdSetRasterizerDiscardEnable and its group");
	}
#undef MISS
	say("%s", line);
	say("%u gaps. A program that uses one of them fails or draws wrong (docs/vulkan13.md)", missing);
}

static bool is_adreno540(const struct caps *c)
{
	return c->props.vendorID == 0x5143 && c->props.deviceID == 0x5040001;
}

//! SteamVR's layer lists a few extensions by name only, for vrcompositor (quest1_compat.c, default_fake). Under this layer they
//! are taken off the list again, unless the driver has them.
static void drop_pretended(struct caps *c)
{
	// What Qualcomm's driver has for the Adreno 540, hides, and does not do when qgl_config.txt shows it. Seen on the headset,
	// 2026-12-24, with vk13test:
	//  - VK_EXT_extended_dynamic_state: cull mode and depth test set in the command buffer change nothing;
	//  - VK_EXT_host_query_reset: right after the reset the queries are said to be available;
	//  - VK_KHR_imageless_framebuffer: it crashes.
	// The installed qgl_config.txt shows the first two to every program: taking the driver's word would be worse than this
	// layer's own version of the last two, and than saying that the first is missing.
	static const char *const dead[] = {"VK_EXT_extended_dynamic_state", "VK_EXT_host_query_reset", "VK_KHR_imageless_framebuffer"};
	static const char *const pretended[] = {"VK_EXT_shader_viewport_index_layer", "VK_EXT_extended_dynamic_state3",
	                                        "VK_KHR_present_id", "VK_KHR_present_wait", "VK_EXT_display_control"};
	uint32_t nreal = 0, m = 0;
	bool own;
	VkExtensionProperties *real = real_extensions(c->pd, &nreal, &own);
	for (uint32_t i = 0; i < c->nbelow && real; i++) {
		bool keep = true, works = true;
		for (uint32_t k = 0; k < COUNT(dead) && is_adreno540(c); k++)
			works &= strcmp(c->below[i].extensionName, dead[k]) != 0;
		for (uint32_t k = 0; k < COUNT(pretended) && keep; k++)
			keep = strcmp(c->below[i].extensionName, pretended[k]) != 0;
		for (uint32_t k = 0; k < nreal && !keep; k++)
			keep = !strcmp(c->below[i].extensionName, real[k].extensionName);
		if (keep && works)
			c->below[m++] = c->below[i];
	}
	if (real)
		c->nbelow = m;
	free(real);
}

static const struct caps *caps_of(struct instance *in, VkPhysicalDevice pd)
{
	pthread_mutex_lock(&g_lock);
	struct caps *c = NULL;
	uint32_t slot = 0;
	while (slot < COUNT(in->caps) && in->caps[slot] && in->caps[slot]->pd != pd)
		slot++;
	if (slot < COUNT(in->caps))
		c = in->caps[slot];
	if (c || slot == COUNT(in->caps)) {
		pthread_mutex_unlock(&g_lock);
		return c;
	}
	c = calloc(1, sizeof(*c));
	if (!c || in->EnumerateDeviceExtensionProperties(pd, NULL, &c->nbelow, NULL) != VK_SUCCESS ||
	    !(c->below = calloc(c->nbelow + 1, sizeof(*c->below))) ||
	    in->EnumerateDeviceExtensionProperties(pd, NULL, &c->nbelow, c->below) != VK_SUCCESS)
		goto fail;
	c->pd = pd;
	in->GetPhysicalDeviceProperties(pd, &c->props);
	drop_pretended(c);
	for (uint32_t i = 0; i < COUNT(g_ours); i++)
		c->ours[i] = !below_has(c, g_ours[i].ext);

	// the features, group by group, of what is below
	char *mem = calloc(S_COUNT, 128);
	if (!mem)
		goto fail;
	VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
	for (uint32_t i = 0; i < S_COUNT; i++) {
		if (g_structs[i].size > 128 || (g_structs[i].ver > 11 && !below_has(c, g_structs[i].ext)))
			continue;
		VkBaseOutStructure *s = (VkBaseOutStructure *)(mem + 128 * i);
		s->sType = g_structs[i].type;
		s->pNext = f2.pNext;
		f2.pNext = s;
	}
	in->GetPhysicalDeviceFeatures2(pd, &f2);
	for (uint32_t i = 0; i < F_COUNT; i++)
		c->f[i] = !!BOOL_AT(mem + 128 * g_fields[i].st, g_fields[i].off);
	free(mem);
	c->sampled_read = f2.features.shaderStorageImageReadWithoutFormat;
	c->sampled_write = f2.features.shaderStorageImageWriteWithoutFormat;

	// VK_EXT_descriptor_indexing, shown on the Adreno 540: indexing works, but a set's contents are taken when it is recorded, so
	// a later write is not seen (vk13test, on the headset, 2026-12-24)
	if (is_adreno540(c))
		for (uint32_t i = F_descriptorBindingUniformBufferUpdateAfterBind;
		     i <= F_descriptorBindingStorageTexelBufferUpdateAfterBind; i++)
			c->f[i] = VK_FALSE;

	// and ours
	c->f[F_imagelessFramebuffer] |= ours(c, "VK_KHR_imageless_framebuffer");
	c->f[F_hostQueryReset] |= ours(c, "VK_EXT_host_query_reset");
	c->f[F_dynamicRendering] |= ours(c, "VK_KHR_dynamic_rendering");
	c->f[F_maintenance4] |= ours(c, "VK_KHR_maintenance4");
	c->f[F_shaderTerminateInvocation] |= ours(c, "VK_KHR_shader_terminate_invocation");
	c->f[F_shaderZeroInitializeWorkgroupMemory] |= ours(c, "VK_KHR_zero_initialize_workgroup_memory");
	// one size only, so nothing to choose: the feature asks no more (computeFullSubgroups would)
	c->f[F_subgroupSizeControl] |= ours(c, "VK_EXT_subgroup_size_control");

	VkPhysicalDeviceMaintenance3Properties m3 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
	VkPhysicalDeviceSubgroupProperties sg = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES, &m3};
	VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &sg};
	in->GetPhysicalDeviceProperties2(pd, &p2);
	c->subgroup_size = sg.subgroupSize ? sg.subgroupSize : 1;
	c->max_alloc = m3.maxMemoryAllocationSize;
	in->caps[slot] = c;
	pthread_mutex_unlock(&g_lock);
	report(c);
	return c;
fail:
	pthread_mutex_unlock(&g_lock);
	if (c)
		free(c->below);
	free(c);
	return NULL;
}

static VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char *layer,
                                                                         uint32_t *count, VkExtensionProperties *props)
{
	struct instance *in = instance_of(pd);
	if (layer && strcmp(layer, LAYER_NAME) != 0)
		return in->EnumerateDeviceExtensionProperties(pd, layer, count, props);
	const struct caps *c = caps_of(in, pd);
	if (!c)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	uint32_t total = 0, room = props ? *count : 0;
	VkResult r = VK_SUCCESS;
#define ADD(name, spec)                                                                                                \
	do {                                                                                                           \
		if (props && total < room) {                                                                           \
			memset(&props[total], 0, sizeof(*props));                                                      \
			snprintf(props[total].extensionName, sizeof(props[total].extensionName), "%s", name);          \
			props[total].specVersion = spec;                                                               \
		}                                                                                                      \
		total++;                                                                                               \
	} while (0)
	for (uint32_t i = 0; i < c->nbelow && !layer; i++)
		ADD(c->below[i].extensionName, c->below[i].specVersion);
	for (uint32_t i = 0; i < COUNT(g_ours); i++)
		if (c->ours[i])
			ADD(g_ours[i].ext, g_ours[i].spec);
#undef ADD
	if (props && total > room) {
		total = room;
		r = VK_INCOMPLETE;
	}
	*count = total;
	return r;
}

static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f)
{
	struct instance *in = instance_of(pd);
	in->GetPhysicalDeviceFeatures2(pd, f);
	const struct caps *c = caps_of(in, pd);
	if (!c)
		return;
	for (VkBaseOutStructure *s = f->pNext; s; s = s->pNext) {
		int ver = 0;
		if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES)
			ver = 11;
		else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES)
			ver = 12;
		else if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES)
			ver = 13;
		for (uint32_t i = 0; i < F_COUNT; i++)
			if (ver ? g_fields[i].ver == ver : g_structs[g_fields[i].st].type == s->sType)
				BOOL_AT(s, ver ? g_fields[i].core_off : g_fields[i].off) = c->f[i];
		if (ver == 12) {
			for (uint32_t i = 0; i < COUNT(g_ext_fields); i++)
				BOOL_AT(s, g_ext_fields[i].core_off) = below_has(c, g_ext_fields[i].ext);
			VkPhysicalDeviceVulkan12Features *v = (VkPhysicalDeviceVulkan12Features *)s;
			v->descriptorIndexing = descriptor_indexing(c);
			v->subgroupBroadcastDynamicId = VK_FALSE;
		}
		// not in the core structures; the driver answers for itself, also where it is wrong (drop_pretended)
		if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT &&
		    !below_has(c, "VK_EXT_extended_dynamic_state"))
			((VkPhysicalDeviceExtendedDynamicStateFeaturesEXT *)s)->extendedDynamicState = VK_FALSE;
	}
}

static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties(VkPhysicalDevice pd, VkPhysicalDeviceProperties *p)
{
	struct instance *in = instance_of(pd);
	in->GetPhysicalDeviceProperties(pd, p);
	const struct caps *c = caps_of(in, pd);
	if (c)
		p->apiVersion = api_version(c);
}

static void fill_vulkan11(struct instance *in, VkPhysicalDevice pd, VkPhysicalDeviceVulkan11Properties *v)
{
	VkPhysicalDeviceMaintenance3Properties m3 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
	VkPhysicalDeviceProtectedMemoryProperties pm = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_PROPERTIES, &m3};
	VkPhysicalDeviceMultiviewProperties mv = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_PROPERTIES, &pm};
	VkPhysicalDevicePointClippingProperties pc = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_POINT_CLIPPING_PROPERTIES, &mv};
	VkPhysicalDeviceSubgroupProperties sg = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES, &pc};
	VkPhysicalDeviceIDProperties id = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, &sg};
	VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
	in->GetPhysicalDeviceProperties2(pd, &p2);
	memcpy(v->deviceUUID, id.deviceUUID, VK_UUID_SIZE);
	memcpy(v->driverUUID, id.driverUUID, VK_UUID_SIZE);
	memcpy(v->deviceLUID, id.deviceLUID, VK_LUID_SIZE);
	v->deviceNodeMask = id.deviceNodeMask;
	v->deviceLUIDValid = id.deviceLUIDValid;
	v->subgroupSize = sg.subgroupSize;
	v->subgroupSupportedStages = sg.supportedStages;
	v->subgroupSupportedOperations = sg.supportedOperations;
	v->subgroupQuadOperationsInAllStages = sg.quadOperationsInAllStages;
	v->pointClippingBehavior = pc.pointClippingBehavior;
	v->maxMultiviewViewCount = mv.maxMultiviewViewCount;
	v->maxMultiviewInstanceIndex = mv.maxMultiviewInstanceIndex;
	v->protectedNoFault = pm.protectedNoFault;
	v->maxPerSetDescriptors = m3.maxPerSetDescriptors;
	v->maxMemoryAllocationSize = m3.maxMemoryAllocationSize;
}

// Two runs of fields with the same order and types in the core structure and in the extensions' own.
#define FLOAT_CONTROLS_SIZE                                                                                            \
	(offsetof(VkPhysicalDeviceVulkan12Properties, maxUpdateAfterBindDescriptorsInAllPools) -                       \
	 offsetof(VkPhysicalDeviceVulkan12Properties, denormBehaviorIndependence))
#define DESCRIPTOR_INDEXING_SIZE                                                                                       \
	(offsetof(VkPhysicalDeviceVulkan12Properties, supportedDepthResolveModes) -                                    \
	 offsetof(VkPhysicalDeviceVulkan12Properties, maxUpdateAfterBindDescriptorsInAllPools))

static void fill_vulkan12(struct instance *in, const struct caps *c, VkPhysicalDeviceVulkan12Properties *v)
{
	VkPhysicalDeviceDriverProperties dr = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
	VkPhysicalDeviceFloatControlsProperties fc = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES};
	VkPhysicalDeviceDescriptorIndexingProperties di = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
	VkPhysicalDeviceDepthStencilResolveProperties ds = {
	    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
	VkPhysicalDeviceSamplerFilterMinmaxProperties mm = {
	    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_FILTER_MINMAX_PROPERTIES};
	VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
#define CHAIN(s, ext)                                                                                                  \
	if (below_has(c, ext)) {                                                                                       \
		s.pNext = p2.pNext;                                                                                    \
		p2.pNext = &s;                                                                                         \
	}
	CHAIN(dr, "VK_KHR_driver_properties")
	CHAIN(fc, "VK_KHR_shader_float_controls")
	CHAIN(di, "VK_EXT_descriptor_indexing")
	CHAIN(ds, "VK_KHR_depth_stencil_resolve")
	CHAIN(mm, "VK_EXT_sampler_filter_minmax")
#undef CHAIN
	in->GetPhysicalDeviceProperties2(c->pd, &p2);
	void *next = v->pNext;
	memset(v, 0, sizeof(*v));
	v->sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
	v->pNext = next;
	v->driverID = dr.driverID;
	memcpy(v->driverName, dr.driverName, sizeof(v->driverName));
	memcpy(v->driverInfo, dr.driverInfo, sizeof(v->driverInfo));
	v->conformanceVersion = dr.conformanceVersion;
	memcpy(&v->denormBehaviorIndependence, &fc.denormBehaviorIndependence, FLOAT_CONTROLS_SIZE);
	memcpy(&v->maxUpdateAfterBindDescriptorsInAllPools, &di.maxUpdateAfterBindDescriptorsInAllPools, DESCRIPTOR_INDEXING_SIZE);
	if (!below_has(c, "VK_EXT_descriptor_indexing")) {
		// these bound every pipeline layout, with or without the feature: the ordinary limits, not zero
		const VkPhysicalDeviceLimits *l = &c->props.limits;
		v->maxPerStageDescriptorUpdateAfterBindSamplers = l->maxPerStageDescriptorSamplers;
		v->maxPerStageDescriptorUpdateAfterBindUniformBuffers = l->maxPerStageDescriptorUniformBuffers;
		v->maxPerStageDescriptorUpdateAfterBindStorageBuffers = l->maxPerStageDescriptorStorageBuffers;
		v->maxPerStageDescriptorUpdateAfterBindSampledImages = l->maxPerStageDescriptorSampledImages;
		v->maxPerStageDescriptorUpdateAfterBindStorageImages = l->maxPerStageDescriptorStorageImages;
		v->maxPerStageDescriptorUpdateAfterBindInputAttachments = l->maxPerStageDescriptorInputAttachments;
		v->maxPerStageUpdateAfterBindResources = l->maxPerStageResources;
		v->maxDescriptorSetUpdateAfterBindSamplers = l->maxDescriptorSetSamplers;
		v->maxDescriptorSetUpdateAfterBindUniformBuffers = l->maxDescriptorSetUniformBuffers;
		v->maxDescriptorSetUpdateAfterBindUniformBuffersDynamic = l->maxDescriptorSetUniformBuffersDynamic;
		v->maxDescriptorSetUpdateAfterBindStorageBuffers = l->maxDescriptorSetStorageBuffers;
		v->maxDescriptorSetUpdateAfterBindStorageBuffersDynamic = l->maxDescriptorSetStorageBuffersDynamic;
		v->maxDescriptorSetUpdateAfterBindSampledImages = l->maxDescriptorSetSampledImages;
		v->maxDescriptorSetUpdateAfterBindStorageImages = l->maxDescriptorSetStorageImages;
		v->maxDescriptorSetUpdateAfterBindInputAttachments = l->maxDescriptorSetInputAttachments;
	}
	v->supportedDepthResolveModes = ds.supportedDepthResolveModes;
	v->supportedStencilResolveModes = ds.supportedStencilResolveModes;
	v->independentResolveNone = ds.independentResolveNone;
	v->independentResolve = ds.independentResolve;
	v->filterMinmaxSingleComponentFormats = mm.filterMinmaxSingleComponentFormats;
	v->filterMinmaxImageComponentMapping = mm.filterMinmaxImageComponentMapping;
	v->maxTimelineSemaphoreValueDifference = c->f[F_timelineSemaphore] ? UINT64_MAX : 0;
	v->framebufferIntegerColorSampleCounts = VK_SAMPLE_COUNT_1_BIT;
}

static VkDeviceSize max_buffer(const struct caps *c)
{
	return c->max_alloc ? c->max_alloc : 1ull << 30;
}

static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2 *p)
{
	struct instance *in = instance_of(pd);
	in->GetPhysicalDeviceProperties2(pd, p);
	const struct caps *c = caps_of(in, pd);
	if (!c)
		return;
	p->properties.apiVersion = api_version(c);
	const uint32_t groups = c->props.limits.maxComputeWorkGroupInvocations / c->subgroup_size;
	const VkDeviceSize texel = c->props.limits.minTexelBufferOffsetAlignment;
	for (VkBaseOutStructure *s = p->pNext; s; s = s->pNext) {
		switch ((int)s->sType) {
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES: fill_vulkan11(in, pd, (void *)s); break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES: fill_vulkan12(in, c, (void *)s); break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES: {
			VkPhysicalDeviceVulkan13Properties *v = (void *)s;
			void *next = v->pNext;
			memset(v, 0, sizeof(*v)); // no inline uniform blocks, no accelerated dot product
			v->sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES;
			v->pNext = next;
			v->minSubgroupSize = v->maxSubgroupSize = c->subgroup_size;
			v->maxComputeWorkgroupSubgroups = groups;
			v->storageTexelBufferOffsetAlignmentBytes = v->uniformTexelBufferOffsetAlignmentBytes = texel;
			v->maxBufferSize = max_buffer(c);
			break;
		}
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES:
			if (ours(c, "VK_KHR_maintenance4"))
				((VkPhysicalDeviceMaintenance4Properties *)s)->maxBufferSize = max_buffer(c);
			break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES:
			if (ours(c, "VK_EXT_subgroup_size_control")) {
				VkPhysicalDeviceSubgroupSizeControlProperties *v = (void *)s;
				v->minSubgroupSize = v->maxSubgroupSize = c->subgroup_size;
				v->maxComputeWorkgroupSubgroups = groups;
				v->requiredSubgroupSizeStages = 0;
			}
			break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES:
			if (ours(c, "VK_KHR_depth_stencil_resolve")) {
				// listed because VK_KHR_dynamic_rendering depends on it; no mode is there
				VkPhysicalDeviceDepthStencilResolveProperties *v = (void *)s;
				v->supportedDepthResolveModes = v->supportedStencilResolveModes = 0;
				v->independentResolveNone = v->independentResolve = VK_FALSE;
			}
			break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES:
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES:
			// a version of 1.2 has these without their extensions, with the values of the core structure
			if (profile() > 11) {
				VkPhysicalDeviceVulkan12Properties v = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
				fill_vulkan12(in, c, &v);
				VkPhysicalDeviceFloatControlsProperties *fc = (void *)s;
				VkPhysicalDeviceDescriptorIndexingProperties *di = (void *)s;
				if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES)
					memcpy(&fc->denormBehaviorIndependence, &v.denormBehaviorIndependence, FLOAT_CONTROLS_SIZE);
				else
					memcpy(&di->maxUpdateAfterBindDescriptorsInAllPools, &v.maxUpdateAfterBindDescriptorsInAllPools,
					       DESCRIPTOR_INDEXING_SIZE);
			}
			break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_PROPERTIES:
			if (!below_has(c, "VK_KHR_shader_integer_dot_product")) // absent: nothing is accelerated
				memset(s + 1, 0, sizeof(VkPhysicalDeviceShaderIntegerDotProductProperties) - sizeof(*s));
			break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INLINE_UNIFORM_BLOCK_PROPERTIES:
			if (!below_has(c, "VK_EXT_inline_uniform_block"))
				memset(s + 1, 0, sizeof(VkPhysicalDeviceInlineUniformBlockProperties) - sizeof(*s));
			break;
		case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TEXEL_BUFFER_ALIGNMENT_PROPERTIES:
			if (!below_has(c, "VK_EXT_texel_buffer_alignment")) {
				VkPhysicalDeviceTexelBufferAlignmentProperties *v = (void *)s;
				v->storageTexelBufferOffsetAlignmentBytes = v->uniformTexelBufferOffsetAlignmentBytes = texel;
				v->storageTexelBufferOffsetSingleTexelAlignment = VK_FALSE;
				v->uniformTexelBufferOffsetSingleTexelAlignment = VK_FALSE;
			}
			break;
		default: break;
		}
	}
}

static bool is_depth(VkFormat f)
{
	return (f >= VK_FORMAT_D16_UNORM && f <= VK_FORMAT_D32_SFLOAT) || (f >= VK_FORMAT_D16_UNORM_S8_UINT && f <= VK_FORMAT_D32_SFLOAT_S8_UINT);
}
static bool has_stencil(VkFormat f) { return f >= VK_FORMAT_S8_UINT && f <= VK_FORMAT_D32_SFLOAT_S8_UINT; }

//! The 64-bit flags: the 32 old ones, and those that say what the old ones left to a feature of the device.
static VkFormatFeatureFlags2 flags2(const struct caps *c, VkFormat f, VkFormatFeatureFlags old, bool image)
{
	VkFormatFeatureFlags2 n = old;
	if (old & (image ? VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT : VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT)) {
		if (c->sampled_read)
			n |= VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT;
		if (c->sampled_write)
			n |= VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT;
	}
	if (image && is_depth(f) && (old & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
		n |= VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT;
	return n;
}

static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFormatProperties2(VkPhysicalDevice pd, VkFormat f, VkFormatProperties2 *p)
{
	struct instance *in = instance_of(pd);
	in->GetPhysicalDeviceFormatProperties2(pd, f, p);
	const struct caps *c = caps_of(in, pd);
	VkFormatProperties3 *p3 = (void *)find_struct(p->pNext, VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3);
	if (!c || !p3 || !ours(c, "VK_KHR_format_feature_flags2"))
		return;
	p3->linearTilingFeatures = flags2(c, f, p->formatProperties.linearTilingFeatures, true);
	p3->optimalTilingFeatures = flags2(c, f, p->formatProperties.optimalTilingFeatures, true);
	p3->bufferFeatures = flags2(c, f, p->formatProperties.bufferFeatures, false);
}

static VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice pd,
                                                                              const VkPhysicalDeviceImageFormatInfo2 *info,
                                                                              VkImageFormatProperties2 *p)
{
	struct instance *in = instance_of(pd);
	const struct caps *c = caps_of(in, pd);
	const VkImageStencilUsageCreateInfo *su = find_struct(info->pNext, VK_STRUCTURE_TYPE_IMAGE_STENCIL_USAGE_CREATE_INFO);
	VkPhysicalDeviceImageFormatInfo2 i = *info;
	if (c && su && ours(c, "VK_EXT_separate_stencil_usage"))
		i.usage |= su->stencilUsage; // (what CreateImage does)
	return in->GetPhysicalDeviceImageFormatProperties2(pd, &i, p);
}

static VKAPI_ATTR VkResult VKAPI_CALL GetPhysicalDeviceToolProperties(VkPhysicalDevice pd, uint32_t *count,
                                                                      VkPhysicalDeviceToolProperties *props)
{
	struct instance *in = instance_of(pd);
	if (in->GetPhysicalDeviceToolProperties)
		return in->GetPhysicalDeviceToolProperties(pd, count, props);
	*count = 0;
	return VK_SUCCESS;
}
