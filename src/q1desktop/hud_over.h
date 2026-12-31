// hud_over.h: the performance overlay's picture laid over an application's, in the picture that q1apps gives to SteamVR (test_hud_over.cpp)
//
// It is part of the window's own picture, as gamescope has it on the Steam Frame: where the window is seen, it is seen. Before, on 2026-12-30, it was
// an overlay of SteamVR's own on the window: 1 cm before it, it was behind it for the eye; as a subview, SteamVR said that it was visible and drew
// nothing (a magenta picture, looked for on the panels, over Terraria and Geometry Dash).
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#include "hud_over_spv.h"

#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <vector>

struct HudPart
{
	int x0, y0, x1, y1; //!< [x0, x1) x [y0, y1) of the window
};

//! The overlay's picture: BGRA, the colours times their alpha, and where its top left corner is on the window
struct HudPicture
{
	const uint32_t *px;
	int x, y, w, h;
	//! `p` cut to it
	HudPart Cut(HudPart p) const { return {std::max(p.x0, x), std::max(p.y0, y), std::min(p.x1, x + w), std::min(p.y1, y + h)}; }
};

//! Over a picture in memory, `canvas`, W pixels a row, in `part` alone. What is there has to be the application's own again before the next time.
inline void HudOver(uint8_t *canvas, int W, const HudPicture &hud, HudPart part)
{
	part = hud.Cut(part);
	for (int y = part.y0; y < part.y1; y++)
		for (int x = part.x0; x < part.x1; x++) {
			const uint8_t *s = (const uint8_t *)&hud.px[(size_t)(y - hud.y) * hud.w + (x - hud.x)];
			uint8_t *d = canvas + ((size_t)y * W + x) * 4;
			for (int k = 0; k < 4; k++)
				d[k] = (uint8_t)std::min(255, s[k] + (d[k] * (255 - s[3]) + 127) / 255);
		}
}

//! The same on the GPU, for an image that only it has
class HudGpu
{
public:
	//! Over `image` (COLOR_ATTACHMENT usage, TRANSFER_SRC_OPTIMAL before and after), W x H, in these parts, which do not overlap. On `queue`, after
	//! what is there already; not waited for. False: not possible (once is enough to know).
	bool Draw(VkInstance instance, PFN_vkGetInstanceProcAddr gipa, VkPhysicalDevice phys, VkDevice device, uint32_t family, VkQueue queue, VkImage image,
	          VkFormat format, uint32_t W, uint32_t H, const HudPicture &hud, const std::vector<HudPart> &parts)
	{
		if (bad || (!cmd && !Init(instance, gipa, phys, device, family, format)))
			return bad = true, false;
		if (busy) { // its last one: ended long ago
			while (WaitForFences(dev, 1, &fence, VK_TRUE, 1000000000ull) == VK_TIMEOUT) {}
			ResetFences(dev, 1, &fence);
			busy = false;
		}
		if ((of != image && !Target(image, format, W, H)) || !Room((VkDeviceSize)hud.w * hud.h * 4))
			return bad = true, false;
		memcpy(map, hud.px, (size_t)hud.w * hud.h * 4);
		VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		BeginCommandBuffer(cmd, &bi);
		VkRenderPassBeginInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
		ri.renderPass = pass;
		ri.framebuffer = fb;
		const HudPart all = hud.Cut({0, 0, (int)W, (int)H});
		if (all.x1 <= all.x0 || all.y1 <= all.y0) {
			EndCommandBuffer(cmd);
			return true;
		}
		ri.renderArea = Area(all);
		CmdBeginRenderPass(cmd, &ri, VK_SUBPASS_CONTENTS_INLINE);
		CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
		CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, nullptr);
		const int32_t place[3] = {hud.x, hud.y, hud.w};
		CmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(place), place);
		const VkViewport vp = {0, 0, (float)W, (float)H, 0, 1};
		CmdSetViewport(cmd, 0, 1, &vp);
		for (const HudPart &p : parts) {
			const HudPart c = hud.Cut(p);
			const HudPart in = {std::max(c.x0, all.x0), std::max(c.y0, all.y0), std::min(c.x1, all.x1), std::min(c.y1, all.y1)};
			if (in.x1 <= in.x0 || in.y1 <= in.y0)
				continue;
			const VkRect2D s = Area(in);
			CmdSetScissor(cmd, 0, 1, &s);
			CmdDraw(cmd, 3, 1, 0, 0);
		}
		CmdEndRenderPass(cmd);
		if (EndCommandBuffer(cmd) != VK_SUCCESS)
			return bad = true, false;
		VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
		si.commandBufferCount = 1;
		si.pCommandBuffers = &cmd;
		busy = QueueSubmit(queue, 1, &si, fence) == VK_SUCCESS;
		return busy;
	}

	//! The image goes away (its handle may come back for another one)
	void Forget(VkImage image)
	{
		if (!of || of != image)
			return;
		if (busy) {
			while (WaitForFences(dev, 1, &fence, VK_TRUE, 1000000000ull) == VK_TIMEOUT) {}
			ResetFences(dev, 1, &fence);
			busy = false;
		}
		DestroyFramebuffer(dev, fb, nullptr);
		DestroyImageView(dev, view, nullptr);
		of = VK_NULL_HANDLE;
	}

private:
	static VkRect2D Area(const HudPart &p) { return {{p.x0, p.y0}, {(uint32_t)(p.x1 - p.x0), (uint32_t)(p.y1 - p.y0)}}; }

#define HUD_FNS(X) \
	X(CreateCommandPool) X(AllocateCommandBuffers) X(CreateFence) X(WaitForFences) X(ResetFences) X(CreateRenderPass) X(CreateDescriptorSetLayout) \
	X(CreateDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreatePipelineLayout) X(CreateShaderModule) X(DestroyShaderModule) \
	X(CreateGraphicsPipelines) X(CreateImageView) X(DestroyImageView) X(CreateFramebuffer) X(DestroyFramebuffer) X(CreateBuffer) X(DestroyBuffer) \
	X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory) X(BeginCommandBuffer) X(EndCommandBuffer) \
	X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdSetViewport) X(CmdSetScissor) \
	X(CmdDraw) X(QueueSubmit)
#define HUD_DECLARE(f) PFN_vk##f f = nullptr;
	HUD_FNS(HUD_DECLARE)

	bool Init(VkInstance instance, PFN_vkGetInstanceProcAddr gipa, VkPhysicalDevice phys, VkDevice device, uint32_t family, VkFormat format)
	{
		dev = device;
		const auto gdpa = (PFN_vkGetDeviceProcAddr)gipa(instance, "vkGetDeviceProcAddr");
		const auto props = (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(instance, "vkGetPhysicalDeviceMemoryProperties");
		if (!gdpa || !props)
			return false;
		props(phys, &memory);
#define HUD_LOAD(f) \
	if (!(f = (PFN_vk##f)gdpa(device, "vk" #f))) \
		return false;
		HUD_FNS(HUD_LOAD)

		VkAttachmentDescription at{};
		at.format = format;
		at.samples = VK_SAMPLE_COUNT_1_BIT;
		at.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		at.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		at.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		at.initialLayout = at.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		const VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
		VkSubpassDescription sub{};
		sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		sub.colorAttachmentCount = 1;
		sub.pColorAttachments = &ref;
		VkSubpassDependency dep[2] = {}; // after the application's picture was copied there, before SteamVR copies it
		dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		dep[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
		dep[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		dep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		dep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dep[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		dep[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
		VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
		rp.attachmentCount = 1;
		rp.pAttachments = &at;
		rp.subpassCount = 1;
		rp.pSubpasses = &sub;
		rp.dependencyCount = 2;
		rp.pDependencies = dep;
		if (CreateRenderPass(dev, &rp, nullptr, &pass) != VK_SUCCESS)
			return false;

		const VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
		VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		sl.bindingCount = 1;
		sl.pBindings = &b;
		VkDescriptorSetLayout setLayout;
		if (CreateDescriptorSetLayout(dev, &sl, nullptr, &setLayout) != VK_SUCCESS)
			return false;
		const VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
		VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		dp.maxSets = 1;
		dp.poolSizeCount = 1;
		dp.pPoolSizes = &ps;
		VkDescriptorPool sets;
		if (CreateDescriptorPool(dev, &dp, nullptr, &sets) != VK_SUCCESS)
			return false;
		VkDescriptorSetAllocateInfo sa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		sa.descriptorPool = sets;
		sa.descriptorSetCount = 1;
		sa.pSetLayouts = &setLayout;
		if (AllocateDescriptorSets(dev, &sa, &set) != VK_SUCCESS)
			return false;
		const VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 12};
		VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		pl.setLayoutCount = 1;
		pl.pSetLayouts = &setLayout;
		pl.pushConstantRangeCount = 1;
		pl.pPushConstantRanges = &pr;
		if (CreatePipelineLayout(dev, &pl, nullptr, &layout) != VK_SUCCESS || !Pipeline())
			return false;

		VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		ci.queueFamilyIndex = family;
		VkCommandPool pool;
		if (CreateFence(dev, &fi, nullptr, &fence) != VK_SUCCESS || CreateCommandPool(dev, &ci, nullptr, &pool) != VK_SUCCESS)
			return false;
		VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		ca.commandPool = pool;
		ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		ca.commandBufferCount = 1;
		return AllocateCommandBuffers(dev, &ca, &cmd) == VK_SUCCESS;
	}

	bool Pipeline()
	{
		VkShaderModule mod[2];
		const struct
		{
			const uint32_t *code;
			size_t size;
		} src[2] = {{hud_over_vert, sizeof(hud_over_vert)}, {hud_over_frag, sizeof(hud_over_frag)}};
		VkPipelineShaderStageCreateInfo st[2] = {};
		for (int i = 0; i < 2; i++) {
			VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
			mi.codeSize = src[i].size;
			mi.pCode = src[i].code;
			if (CreateShaderModule(dev, &mi, nullptr, &mod[i]) != VK_SUCCESS)
				return false;
			st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
			st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
			st[i].module = mod[i];
			st[i].pName = "main";
		}
		VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
		VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
		ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		VkPipelineViewportStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
		vs.viewportCount = vs.scissorCount = 1;
		VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
		rs.cullMode = VK_CULL_MODE_NONE;
		rs.lineWidth = 1;
		VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
		ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		VkPipelineColorBlendAttachmentState ba{};
		ba.blendEnable = VK_TRUE;
		ba.srcColorBlendFactor = ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
		ba.dstColorBlendFactor = ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
		ba.colorWriteMask = 15;
		VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
		cb.attachmentCount = 1;
		cb.pAttachments = &ba;
		const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
		VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
		dy.dynamicStateCount = 2;
		dy.pDynamicStates = dyn;
		VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
		gp.stageCount = 2;
		gp.pStages = st;
		gp.pVertexInputState = &vi;
		gp.pInputAssemblyState = &ia;
		gp.pViewportState = &vs;
		gp.pRasterizationState = &rs;
		gp.pMultisampleState = &ms;
		gp.pColorBlendState = &cb;
		gp.pDynamicState = &dy;
		gp.layout = layout;
		gp.renderPass = pass;
		const VkResult r = CreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gp, nullptr, &pipe);
		for (VkShaderModule m : mod)
			DestroyShaderModule(dev, m, nullptr);
		return r == VK_SUCCESS;
	}

	bool Target(VkImage image, VkFormat format, uint32_t W, uint32_t H)
	{
		Forget(of);
		VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		vi.image = image;
		vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vi.format = format;
		vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		if (CreateImageView(dev, &vi, nullptr, &view) != VK_SUCCESS)
			return false;
		VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
		fi.renderPass = pass;
		fi.attachmentCount = 1;
		fi.pAttachments = &view;
		fi.width = W, fi.height = H, fi.layers = 1;
		if (CreateFramebuffer(dev, &fi, nullptr, &fb) != VK_SUCCESS) {
			DestroyImageView(dev, view, nullptr);
			return false;
		}
		of = image;
		return true;
	}

	//! The picture's memory, at least this large
	bool Room(VkDeviceSize want)
	{
		if (want <= room)
			return true;
		if (buf) {
			DestroyBuffer(dev, buf, nullptr);
			FreeMemory(dev, mem, nullptr);
			buf = VK_NULL_HANDLE, mem = VK_NULL_HANDLE, room = 0;
		}
		VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		bi.size = want + want / 4;
		bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
		if (CreateBuffer(dev, &bi, nullptr, &buf) != VK_SUCCESS)
			return false;
		VkMemoryRequirements mr;
		GetBufferMemoryRequirements(dev, buf, &mr);
		VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		mi.allocationSize = mr.size;
		const VkMemoryPropertyFlags need = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
		uint32_t t = 0;
		while (t < memory.memoryTypeCount && !((mr.memoryTypeBits & 1u << t) && (memory.memoryTypes[t].propertyFlags & need) == need))
			t++;
		mi.memoryTypeIndex = t;
		if (t == memory.memoryTypeCount || AllocateMemory(dev, &mi, nullptr, &mem) != VK_SUCCESS || BindBufferMemory(dev, buf, mem, 0) != VK_SUCCESS ||
		    MapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS)
			return false;
		room = bi.size;
		const VkDescriptorBufferInfo di = {buf, 0, VK_WHOLE_SIZE};
		VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		w.dstSet = set;
		w.descriptorCount = 1;
		w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		w.pBufferInfo = &di;
		UpdateDescriptorSets(dev, 1, &w, 0, nullptr);
		return true;
	}

	bool bad = false, busy = false;
	VkDevice dev = VK_NULL_HANDLE;
	VkPhysicalDeviceMemoryProperties memory = {};
	VkRenderPass pass = VK_NULL_HANDLE;
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkPipeline pipe = VK_NULL_HANDLE;
	VkDescriptorSet set = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkImage of = VK_NULL_HANDLE; //!< whose view and framebuffer these are
	VkImageView view = VK_NULL_HANDLE;
	VkFramebuffer fb = VK_NULL_HANDLE;
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkDeviceSize room = 0;
	void *map = nullptr;
};
