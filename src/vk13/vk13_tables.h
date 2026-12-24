// vk13_tables.h: what Vulkan 1.1, 1.2 and 1.3 are made of: feature structures, their fields, promoted extensions.
// From the Khronos registry (vk.xml, 1.4.367). REQ is the version from which the feature is mandatory, 0 when it is optional.
#pragma once

// S(name of the structure, its sType, the core version it belongs to, the extension that brings it to an older driver)
#define VK13_STRUCTS(S)                                                                                                \
	S(16BitStorage, 16BIT_STORAGE, 11, "VK_KHR_16bit_storage")                                                     \
	S(Multiview, MULTIVIEW, 11, "VK_KHR_multiview")                                                                \
	S(VariablePointers, VARIABLE_POINTERS, 11, "VK_KHR_variable_pointers")                                         \
	S(ProtectedMemory, PROTECTED_MEMORY, 11, "")                                                                   \
	S(SamplerYcbcrConversion, SAMPLER_YCBCR_CONVERSION, 11, "VK_KHR_sampler_ycbcr_conversion")                     \
	S(ShaderDrawParameters, SHADER_DRAW_PARAMETERS, 11, "VK_KHR_shader_draw_parameters")                           \
	S(8BitStorage, 8BIT_STORAGE, 12, "VK_KHR_8bit_storage")                                                        \
	S(ShaderAtomicInt64, SHADER_ATOMIC_INT64, 12, "VK_KHR_shader_atomic_int64")                                    \
	S(ShaderFloat16Int8, SHADER_FLOAT16_INT8, 12, "VK_KHR_shader_float16_int8")                                    \
	S(DescriptorIndexing, DESCRIPTOR_INDEXING, 12, "VK_EXT_descriptor_indexing")                                   \
	S(ScalarBlockLayout, SCALAR_BLOCK_LAYOUT, 12, "VK_EXT_scalar_block_layout")                                    \
	S(ImagelessFramebuffer, IMAGELESS_FRAMEBUFFER, 12, "VK_KHR_imageless_framebuffer")                             \
	S(UniformBufferStandardLayout, UNIFORM_BUFFER_STANDARD_LAYOUT, 12, "VK_KHR_uniform_buffer_standard_layout")    \
	S(ShaderSubgroupExtendedTypes, SHADER_SUBGROUP_EXTENDED_TYPES, 12, "VK_KHR_shader_subgroup_extended_types")    \
	S(SeparateDepthStencilLayouts, SEPARATE_DEPTH_STENCIL_LAYOUTS, 12, "VK_KHR_separate_depth_stencil_layouts")    \
	S(HostQueryReset, HOST_QUERY_RESET, 12, "VK_EXT_host_query_reset")                                             \
	S(TimelineSemaphore, TIMELINE_SEMAPHORE, 12, "VK_KHR_timeline_semaphore")                                      \
	S(BufferDeviceAddress, BUFFER_DEVICE_ADDRESS, 12, "VK_KHR_buffer_device_address")                              \
	S(VulkanMemoryModel, VULKAN_MEMORY_MODEL, 12, "VK_KHR_vulkan_memory_model")                                    \
	S(ImageRobustness, IMAGE_ROBUSTNESS, 13, "VK_EXT_image_robustness")                                            \
	S(InlineUniformBlock, INLINE_UNIFORM_BLOCK, 13, "VK_EXT_inline_uniform_block")                                 \
	S(PipelineCreationCacheControl, PIPELINE_CREATION_CACHE_CONTROL, 13, "VK_EXT_pipeline_creation_cache_control") \
	S(PrivateData, PRIVATE_DATA, 13, "VK_EXT_private_data")                                                        \
	S(ShaderDemoteToHelperInvocation, SHADER_DEMOTE_TO_HELPER_INVOCATION, 13,                                      \
	  "VK_EXT_shader_demote_to_helper_invocation")                                                                 \
	S(ShaderTerminateInvocation, SHADER_TERMINATE_INVOCATION, 13, "VK_KHR_shader_terminate_invocation")            \
	S(SubgroupSizeControl, SUBGROUP_SIZE_CONTROL, 13, "VK_EXT_subgroup_size_control")                              \
	S(Synchronization2, SYNCHRONIZATION_2, 13, "VK_KHR_synchronization2")                                          \
	S(TextureCompressionASTCHDR, TEXTURE_COMPRESSION_ASTC_HDR, 13, "VK_EXT_texture_compression_astc_hdr")          \
	S(ZeroInitializeWorkgroupMemory, ZERO_INITIALIZE_WORKGROUP_MEMORY, 13,                                         \
	  "VK_KHR_zero_initialize_workgroup_memory")                                                                   \
	S(DynamicRendering, DYNAMIC_RENDERING, 13, "VK_KHR_dynamic_rendering")                                         \
	S(ShaderIntegerDotProduct, SHADER_INTEGER_DOT_PRODUCT, 13, "VK_KHR_shader_integer_dot_product")                \
	S(Maintenance4, MAINTENANCE_4, 13, "VK_KHR_maintenance4")

// F(structure, field, core version, REQ)
#define VK13_FIELDS(F)                                                                                                 \
	F(16BitStorage, storageBuffer16BitAccess, 11, 0)                                                               \
	F(16BitStorage, uniformAndStorageBuffer16BitAccess, 11, 0)                                                     \
	F(16BitStorage, storagePushConstant16, 11, 0)                                                                  \
	F(16BitStorage, storageInputOutput16, 11, 0)                                                                   \
	F(Multiview, multiview, 11, 11)                                                                                \
	F(Multiview, multiviewGeometryShader, 11, 0)                                                                   \
	F(Multiview, multiviewTessellationShader, 11, 0)                                                               \
	F(VariablePointers, variablePointersStorageBuffer, 11, 0)                                                      \
	F(VariablePointers, variablePointers, 11, 0)                                                                   \
	F(ProtectedMemory, protectedMemory, 11, 0)                                                                     \
	F(SamplerYcbcrConversion, samplerYcbcrConversion, 11, 0)                                                       \
	F(ShaderDrawParameters, shaderDrawParameters, 11, 0)                                                           \
	F(8BitStorage, storageBuffer8BitAccess, 12, 0)                                                                 \
	F(8BitStorage, uniformAndStorageBuffer8BitAccess, 12, 0)                                                       \
	F(8BitStorage, storagePushConstant8, 12, 0)                                                                    \
	F(ShaderAtomicInt64, shaderBufferInt64Atomics, 12, 0)                                                          \
	F(ShaderAtomicInt64, shaderSharedInt64Atomics, 12, 0)                                                          \
	F(ShaderFloat16Int8, shaderFloat16, 12, 0)                                                                     \
	F(ShaderFloat16Int8, shaderInt8, 12, 0)                                                                        \
	F(DescriptorIndexing, shaderInputAttachmentArrayDynamicIndexing, 12, 0)                                        \
	F(DescriptorIndexing, shaderUniformTexelBufferArrayDynamicIndexing, 12, 0)                                     \
	F(DescriptorIndexing, shaderStorageTexelBufferArrayDynamicIndexing, 12, 0)                                     \
	F(DescriptorIndexing, shaderUniformBufferArrayNonUniformIndexing, 12, 0)                                       \
	F(DescriptorIndexing, shaderSampledImageArrayNonUniformIndexing, 12, 0)                                        \
	F(DescriptorIndexing, shaderStorageBufferArrayNonUniformIndexing, 12, 0)                                       \
	F(DescriptorIndexing, shaderStorageImageArrayNonUniformIndexing, 12, 0)                                        \
	F(DescriptorIndexing, shaderInputAttachmentArrayNonUniformIndexing, 12, 0)                                     \
	F(DescriptorIndexing, shaderUniformTexelBufferArrayNonUniformIndexing, 12, 0)                                  \
	F(DescriptorIndexing, shaderStorageTexelBufferArrayNonUniformIndexing, 12, 0)                                  \
	F(DescriptorIndexing, descriptorBindingUniformBufferUpdateAfterBind, 12, 0)                                    \
	F(DescriptorIndexing, descriptorBindingSampledImageUpdateAfterBind, 12, 0)                                     \
	F(DescriptorIndexing, descriptorBindingStorageImageUpdateAfterBind, 12, 0)                                     \
	F(DescriptorIndexing, descriptorBindingStorageBufferUpdateAfterBind, 12, 0)                                    \
	F(DescriptorIndexing, descriptorBindingUniformTexelBufferUpdateAfterBind, 12, 0)                               \
	F(DescriptorIndexing, descriptorBindingStorageTexelBufferUpdateAfterBind, 12, 0)                               \
	F(DescriptorIndexing, descriptorBindingUpdateUnusedWhilePending, 12, 0)                                        \
	F(DescriptorIndexing, descriptorBindingPartiallyBound, 12, 0)                                                  \
	F(DescriptorIndexing, descriptorBindingVariableDescriptorCount, 12, 0)                                         \
	F(DescriptorIndexing, runtimeDescriptorArray, 12, 0)                                                           \
	F(ScalarBlockLayout, scalarBlockLayout, 12, 0)                                                                 \
	F(ImagelessFramebuffer, imagelessFramebuffer, 12, 12)                                                          \
	F(UniformBufferStandardLayout, uniformBufferStandardLayout, 12, 12)                                            \
	F(ShaderSubgroupExtendedTypes, shaderSubgroupExtendedTypes, 12, 12)                                            \
	F(SeparateDepthStencilLayouts, separateDepthStencilLayouts, 12, 12)                                            \
	F(HostQueryReset, hostQueryReset, 12, 12)                                                                      \
	F(TimelineSemaphore, timelineSemaphore, 12, 12)                                                                \
	F(BufferDeviceAddress, bufferDeviceAddress, 12, 13)                                                            \
	F(BufferDeviceAddress, bufferDeviceAddressCaptureReplay, 12, 0)                                                \
	F(BufferDeviceAddress, bufferDeviceAddressMultiDevice, 12, 0)                                                  \
	F(VulkanMemoryModel, vulkanMemoryModel, 12, 13)                                                                \
	F(VulkanMemoryModel, vulkanMemoryModelDeviceScope, 12, 13)                                                     \
	F(VulkanMemoryModel, vulkanMemoryModelAvailabilityVisibilityChains, 12, 0)                                     \
	F(ImageRobustness, robustImageAccess, 13, 13)                                                                  \
	F(InlineUniformBlock, inlineUniformBlock, 13, 13)                                                              \
	F(InlineUniformBlock, descriptorBindingInlineUniformBlockUpdateAfterBind, 13, 0)                               \
	F(PipelineCreationCacheControl, pipelineCreationCacheControl, 13, 13)                                          \
	F(PrivateData, privateData, 13, 13)                                                                            \
	F(ShaderDemoteToHelperInvocation, shaderDemoteToHelperInvocation, 13, 13)                                      \
	F(ShaderTerminateInvocation, shaderTerminateInvocation, 13, 13)                                                \
	F(SubgroupSizeControl, subgroupSizeControl, 13, 13)                                                            \
	F(SubgroupSizeControl, computeFullSubgroups, 13, 13)                                                           \
	F(Synchronization2, synchronization2, 13, 13)                                                                  \
	F(TextureCompressionASTCHDR, textureCompressionASTC_HDR, 13, 0)                                                \
	F(ZeroInitializeWorkgroupMemory, shaderZeroInitializeWorkgroupMemory, 13, 13)                                  \
	F(DynamicRendering, dynamicRendering, 13, 13)                                                                  \
	F(ShaderIntegerDotProduct, shaderIntegerDotProduct, 13, 13)                                                    \
	F(Maintenance4, maintenance4, 13, 13)

// X(field of VkPhysicalDeviceVulkan12Features that has no structure of its own, the extension it stands for)
#define VK13_EXT_FIELDS(X)                                                                                             \
	X(samplerMirrorClampToEdge, "VK_KHR_sampler_mirror_clamp_to_edge")                                             \
	X(drawIndirectCount, "VK_KHR_draw_indirect_count")                                                             \
	X(samplerFilterMinmax, "VK_EXT_sampler_filter_minmax")                                                         \
	X(shaderOutputViewportIndex, "VK_EXT_shader_viewport_index_layer")                                             \
	X(shaderOutputLayer, "VK_EXT_shader_viewport_index_layer")

// P(extension, the core version that took it in): enabled below for an application that asks for that version
#define VK13_PROMOTED(P)                                                                                               \
	P("VK_KHR_8bit_storage", 12)                                                                                   \
	P("VK_KHR_buffer_device_address", 12)                                                                          \
	P("VK_KHR_create_renderpass2", 12)                                                                             \
	P("VK_KHR_depth_stencil_resolve", 12)                                                                          \
	P("VK_KHR_draw_indirect_count", 12)                                                                            \
	P("VK_KHR_driver_properties", 12)                                                                              \
	P("VK_KHR_image_format_list", 12)                                                                              \
	P("VK_KHR_imageless_framebuffer", 12)                                                                          \
	P("VK_KHR_sampler_mirror_clamp_to_edge", 12)                                                                   \
	P("VK_KHR_separate_depth_stencil_layouts", 12)                                                                 \
	P("VK_KHR_shader_atomic_int64", 12)                                                                            \
	P("VK_KHR_shader_float16_int8", 12)                                                                            \
	P("VK_KHR_shader_float_controls", 12)                                                                          \
	P("VK_KHR_shader_subgroup_extended_types", 12)                                                                 \
	P("VK_KHR_spirv_1_4", 12)                                                                                      \
	P("VK_KHR_timeline_semaphore", 12)                                                                             \
	P("VK_KHR_uniform_buffer_standard_layout", 12)                                                                 \
	P("VK_KHR_vulkan_memory_model", 12)                                                                            \
	P("VK_EXT_descriptor_indexing", 12)                                                                            \
	P("VK_EXT_host_query_reset", 12)                                                                               \
	P("VK_EXT_sampler_filter_minmax", 12)                                                                          \
	P("VK_EXT_scalar_block_layout", 12)                                                                            \
	P("VK_EXT_separate_stencil_usage", 12)                                                                         \
	P("VK_EXT_shader_viewport_index_layer", 12)                                                                    \
	P("VK_KHR_copy_commands2", 13)                                                                                 \
	P("VK_KHR_dynamic_rendering", 13)                                                                              \
	P("VK_KHR_format_feature_flags2", 13)                                                                          \
	P("VK_KHR_maintenance4", 13)                                                                                   \
	P("VK_KHR_shader_integer_dot_product", 13)                                                                     \
	P("VK_KHR_shader_non_semantic_info", 13)                                                                       \
	P("VK_KHR_shader_terminate_invocation", 13)                                                                    \
	P("VK_KHR_synchronization2", 13)                                                                               \
	P("VK_KHR_zero_initialize_workgroup_memory", 13)                                                               \
	P("VK_EXT_extended_dynamic_state", 13)                                                                         \
	P("VK_EXT_extended_dynamic_state2", 13)                                                                        \
	P("VK_EXT_image_robustness", 13)                                                                               \
	P("VK_EXT_inline_uniform_block", 13)                                                                           \
	P("VK_EXT_pipeline_creation_cache_control", 13)                                                                \
	P("VK_EXT_pipeline_creation_feedback", 13)                                                                     \
	P("VK_EXT_private_data", 13)                                                                                   \
	P("VK_EXT_shader_demote_to_helper_invocation", 13)                                                             \
	P("VK_EXT_subgroup_size_control", 13)                                                                          \
	P("VK_EXT_texel_buffer_alignment", 13)                                                                         \
	P("VK_EXT_texture_compression_astc_hdr", 13)                                                                   \
	P("VK_EXT_tooling_info", 13)

// O(extension this layer gives when nothing below has it, its revision)
#define VK13_OURS(O)                                                                                                   \
	O("VK_KHR_copy_commands2", 1)                                                                                  \
	O("VK_KHR_dynamic_rendering", 1)                                                                               \
	O("VK_KHR_depth_stencil_resolve", 1)                                                                           \
	O("VK_KHR_format_feature_flags2", 2)                                                                           \
	O("VK_KHR_image_format_list", 1)                                                                               \
	O("VK_KHR_imageless_framebuffer", 1)                                                                           \
	O("VK_KHR_maintenance4", 2)                                                                                    \
	O("VK_KHR_shader_non_semantic_info", 1)                                                                        \
	O("VK_KHR_shader_terminate_invocation", 1)                                                                     \
	O("VK_KHR_zero_initialize_workgroup_memory", 1)                                                                \
	O("VK_EXT_host_query_reset", 1)                                                                                \
	O("VK_EXT_separate_stencil_usage", 1)                                                                          \
	O("VK_EXT_subgroup_size_control", 2)
