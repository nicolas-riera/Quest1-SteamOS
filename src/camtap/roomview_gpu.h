// The room view's picture of each eye, drawn by the GPU (q1-ptprovider; docs/passthrough.md, "Each eye's own picture").
//
// Each of the four cameras' pictures is a mesh (a vertex every kStep raw pixels) whose vertices have a distance, from
// driver_quest1's stereo depth; seen from the eye, the mesh puts every pixel of the camera where the eye sees that point.
// The four are drawn over each other, the eye's own two cameras first; each gives way where it sees badly
// (roomview_warp.frag). A mesh per camera, and not one depth map in front of the eye: what is cut out is then the camera's
// own picture of an object, whole, and a point that the camera does not see can't be taken from what hides it.
//
// The output is the provider's frame image (640 x 480, RGBA8 with the gray in G and neutral chroma in R and B), of an
// equidistant camera at the eye. Vulkan is loaded at run time; it needs nothing beyond 1.1, so Mesa's software driver
// runs the tests (passthrough_sim.cpp, test_roomview_gpu.cpp).
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <functional>
#include <vector>

#include "../steamvr-quest1/quest1_camera_ring.h"
#include "camera_layers.h"
#include "roomview_warp_spv.h"

#define Q1_VK_INSTANCE(X) \
	X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) \
	X(vkGetPhysicalDeviceFormatProperties) X(vkEnumerateDeviceExtensionProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define Q1_VK_DEVICE(X) \
	X(vkGetDeviceQueue) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkCreateFence) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) \
	X(vkAllocateMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkCreateImageView) \
	X(vkGetImageSubresourceLayout) X(vkCreateFramebuffer) X(vkCreateRenderPass) X(vkCreateSampler) X(vkCreateDescriptorSetLayout) \
	X(vkCreateDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreatePipelineLayout) X(vkCreateShaderModule) \
	X(vkDestroyShaderModule) X(vkCreateGraphicsPipelines) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdPipelineBarrier) \
	X(vkCmdCopyBufferToImage) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) \
	X(vkCmdSetScissor) X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) X(vkCmdDrawIndexed) X(vkQueueSubmit) X(vkWaitForFences) X(vkResetFences) X(vkDeviceWaitIdle)

class RoomviewGpu
{
public:
	static const int kW = 640, kH = 480;
	static const int kStep = Q1CAM_VIEW_STEP, kCols = Q1CAM_VIEW_COLS, kRows = Q1CAM_VIEW_ROWS, kVerts = kCols * kRows;

	//! raw pixel (continuous, 0..640 x 0..480, pixel centres at +0.5) of a camera -> unit direction in the device frame; false
	//! where its lens shows nothing
	using RayFn = std::function<bool(int cam, double px, double py, double dir[3])>;

	struct Eye
	{
		float pos[3] = {0, 0, 0};    //!< device frame
		int order[4] = {0, 1, 2, 3}; //!< the cameras, the preferred first
		float gain[4] = {1, 1, 1, 1}; //!< by camera: its brightness factor
		int x0 = 0, y0 = 0, x1 = kW, y1 = kH; //!< the part of the picture to draw (the rest is black)
	};

	RoomviewGpu() = default;
	RoomviewGpu(const RoomviewGpu &) = delete;
	RoomviewGpu &operator=(const RoomviewGpu &) = delete;
	~RoomviewGpu()
	{
		if (dev_) // the process ends with it: the driver frees the rest
			vkDeviceWaitIdle(dev_);
	}

	//! centre: each lens's centre in the raw picture; focal: the eye pictures' pixels a radian. false: no usable Vulkan device (Why says what failed)
	bool Init(const RayFn &ray, const float camPos[4][3], const float centre[4][2], float focal)
	{
		memcpy(centre_, centre, sizeof(centre_));
		memcpy(camPos_, camPos, sizeof(camPos_)), focal_ = focal;
		return Device() && Buffers(ray) && Lenses(ray) && Images() && Pipelines();
	}
	const char *Why() const { return why_; }
	const char *DeviceName() const { return name_; }

	//! An image to draw into: the provider's shared one (fd: its memory, taken over, size bytes) or, with fd -1, one of its own
	//! that Pixels() shows. Its index, or -1.
	int AddTarget(int fd, VkDeviceSize size)
	{
		Target t;
		VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
		ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
		// linear, as the layer makes the provider's images in vrcompositor (quest1_compat_spirv.c, cpu_image)
		VkImageCreateInfo ii = ImageInfo(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_LINEAR, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, 1);
		ii.pNext = fd >= 0 ? &ext : nullptr;
		if (Bad(vkCreateImage(dev_, &ii, nullptr, &t.image), "a target image")) {
			if (fd >= 0)
				close(fd);
			return -1;
		}
		VkMemoryRequirements mr;
		vkGetImageMemoryRequirements(dev_, t.image, &mr);
		VkMemoryDedicatedAllocateInfo ded{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
		ded.image = t.image;
		VkImportMemoryFdInfoKHR imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR};
		imp.pNext = &ded, imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, imp.fd = fd;
		VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		ai.pNext = fd >= 0 ? &imp : nullptr;
		ai.allocationSize = fd >= 0 ? size : mr.size;
		ai.memoryTypeIndex = MemoryType(mr.memoryTypeBits, fd >= 0 ? (VkMemoryPropertyFlags)VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT : kHost);
		if (Bad(vkAllocateMemory(dev_, &ai, nullptr, &t.memory), "a target's memory")) {
			if (fd >= 0)
				close(fd);
			return -1;
		}
		if (Bad(vkBindImageMemory(dev_, t.image, t.memory, 0), "binding a target"))
			return -1;
		VkImageSubresource sub{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
		VkSubresourceLayout l;
		vkGetImageSubresourceLayout(dev_, t.image, &sub, &l);
		t.pitch = l.rowPitch;
		if (fd < 0) {
			if (Bad(vkMapMemory(dev_, t.memory, 0, VK_WHOLE_SIZE, 0, (void **)&t.map), "mapping a target"))
				return -1;
			t.map += l.offset;
		}
		if (!View(t.image, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, t.view))
			return -1;
		const VkImageView att[2] = {t.view, depthView_};
		VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
		fi.renderPass = pass_, fi.attachmentCount = 2, fi.pAttachments = att, fi.width = kW, fi.height = kH, fi.layers = 1;
		if (Bad(vkCreateFramebuffer(dev_, &fi, nullptr, &t.fb), "a framebuffer"))
			return -1;
		targets_.push_back(t);
		return (int)targets_.size() - 1;
	}
	//! the bytes of a target's row, and (a target of our own, after Draw) its pixels
	size_t Pitch(int target) const { return targets_[target].pitch; }
	const uint8_t *Pixels(int target) const { return targets_[target].map; }

	//! Draws both eyes' pictures (target -1: not this one) and waits for them. img: the four raw pictures (null = this camera is
	//! left out); vertex: for each camera kVerts inverse distances, as q1cam_depth_views has them (null = as last time).
	//! Where no camera sees, the picture is black.
	bool Draw(const uint8_t *const img[4], const uint16_t *const vertex[4], const Eye eye[2], const int target[2])
	{
		VkBufferImageCopy cp[4], vc[8];
		uint32_t copies = 0;
		for (int c = 0; c < 4; c++) {
			if (vertex[c])
				Surfaces(c, vertex[c], img[c]);
			if (!img[c])
				continue;
			memcpy(staging_.map + (size_t)c * kW * kH, img[c], (size_t)kW * kH);
			VkBufferImageCopy r{};
			r.bufferOffset = (VkDeviceSize)c * kW * kH;
			r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)c, 1}, r.imageExtent = {(uint32_t)kW, (uint32_t)kH, 1};
			cp[copies++] = r;
		}
		for (int c = 0; c < 8; c++) { // the vote's texels, and from layer 4 on the two surfaces
			vc[c] = {};
			vc[c].bufferOffset = (VkDeviceSize)4 * kW * kH + (VkDeviceSize)c * kVerts * 4;
			vc[c].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)c, 1}, vc[c].imageExtent = {(uint32_t)kCols, (uint32_t)kRows, 1};
		}
		VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer(cmd_, &bi);
		VkImageMemoryBarrier b[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
		for (int i = 0; i < 2; i++) {
			b[i].srcQueueFamilyIndex = b[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			b[i].image = i ? verts_ : cams_, b[i].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, i ? 8u : 4u};
			b[i].oldLayout = camsReady_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
			b[i].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b[i].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		}
		vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
		if (copies)
			vkCmdCopyBufferToImage(cmd_, staging_.buffer, cams_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, copies, cp);
		vkCmdCopyBufferToImage(cmd_, staging_.buffer, verts_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 8, vc);
		for (int i = 0; i < 2; i++) {
			b[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			b[i].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		}
		vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
		camsReady_ = true;
		for (int c = 0; c < 4; c++)
			((Lens *)lenses_.map)[c].right[3] = eye[0].gain[c];
		for (int pass = 0; pass < 2; pass++)
			for (int c = 0; c < 4; c++)
				Sides(pass, c, img[c] && count_[c][1]);
		sidesReady_ = true;
		for (int e = 0; e < 2; e++)
			if (target[e] >= 0)
				DrawEye(eye[e], targets_[target[e]], img);
		vkEndCommandBuffer(cmd_);
		VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
		si.commandBufferCount = 1, si.pCommandBuffers = &cmd_;
		if (Bad(vkQueueSubmit(queue_, 1, &si, fence_), "a submit") || Bad(vkWaitForFences(dev_, 1, &fence_, VK_TRUE, 10000000000ull), "a fence"))
			return false;
		vkResetFences(dev_, 1, &fence_);
		return true;
	}

private:
	//! Raw pixels from its centre that a lens lights: measured on the four (2026-12-17), as bright as elsewhere to 310 to 330, a third
	//! of it at 340, black from 360, where the calibration's model still goes on to 380
	static constexpr float kLens = 320;
	static const VkMemoryPropertyFlags kHost = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	static const int kMaxIndices = (kCols - 1) * (kRows - 1) * 6;
	static const int kDepthBytes = kVerts * (int)sizeof(CameraLayers::Vertex); //!< a camera's part of depths_
	struct Vertex
	{
		float dir[3], at[2], inside; //!< inside: pixels to the edge of what the lens lights
	};
	//! A camera as roomview_side_match.frag has it: its axes and centre in the device frame, and its raw pixels x and y as polynomials
	//! of the direction s = (right, down) / (1 + ahead): 1, sx, sy, sx sy; sx2, sy2, s r, s r2; s r3, s r4 (r = |s|2; s: its own axis)
	struct Lens
	{
		float right[4], down[4], ahead[4], pos[4], raw[2][12]; // right[3]: its gain; down[3]: the farthest r that was seen
	};
	struct Push
	{
		float from[4], view[4], look[4];
	};
	struct Buffer
	{
		VkBuffer buffer = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		uint8_t *map = nullptr;
	};
	struct Target
	{
		VkImage image = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		VkFramebuffer fb = VK_NULL_HANDLE;
		uint8_t *map = nullptr;
		size_t pitch = 0;
	};

	// Which surface each pixel of a camera's picture belongs to, beside its edges: a pass for how the other cameras' pictures fit, one
	// for the vote.
	void Sides(int pass, int c, bool any)
	{
		if (!any && sidesReady_)
			return; // nothing looks at it then
		VkClearValue clear{};
		VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
		rb.renderPass = sidePass_, rb.framebuffer = sideFb_[pass][c], rb.renderArea.extent = {(uint32_t)kW / 2, (uint32_t)kH / 2};
		rb.clearValueCount = 1, rb.pClearValues = &clear;
		vkCmdBeginRenderPass(cmd_, &rb, VK_SUBPASS_CONTENTS_INLINE);
		if (any) {
			vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set_, 0, nullptr);
			const VkBuffer vb[2] = {vertices_.buffer, depths_.buffer};
			const VkDeviceSize off[2] = {(VkDeviceSize)c * kVerts * sizeof(Vertex), (VkDeviceSize)c * kDepthBytes};
			vkCmdBindVertexBuffers(cmd_, 0, 2, vb, off);
			vkCmdBindIndexBuffer(cmd_, indices_.buffer, (VkDeviceSize)c * kMaxIndices * 4, VK_INDEX_TYPE_UINT16);
			vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, side_[pass]);
			Push p{};
			p.look[0] = (float)c;
			vkCmdPushConstants(cmd_, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(p), &p);
			vkCmdDrawIndexed(cmd_, count_[c][1], 1, count_[c][0], 0, 0);
		}
		vkCmdEndRenderPass(cmd_);
	}

	// One eye, in one render pass. A camera's mesh can cover itself (a hand in front of a wall): it goes into the depth buffer
	// first, then only its nearest surface is blended. Each draw has its own slice of the depth range, farther than the slices
	// before, and only what it covers wholly is in the depth buffer: there the GPU skips every later draw, where it fades (its
	// picture's rim, the line between two surfaces) they add what is missing. Drawn over each other whole, the four took 12 ms
	// a frame for both eyes (2026-12-17).
	void DrawEye(const Eye &eye, const Target &t, const uint8_t *const img[4])
	{
		VkClearValue clear[2] = {};
		clear[0].color.float32[0] = clear[0].color.float32[2] = 128 / 255.0f; // neutral chroma; G and A start empty
		clear[1].depthStencil.depth = 1;
		VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
		rb.renderPass = pass_, rb.framebuffer = t.fb, rb.renderArea.extent = {(uint32_t)kW, (uint32_t)kH};
		rb.clearValueCount = 2, rb.pClearValues = clear;
		vkCmdBeginRenderPass(cmd_, &rb, VK_SUBPASS_CONTENTS_INLINE);
		vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set_, 0, nullptr);
		const VkRect2D part{{eye.x0, eye.y0}, {(uint32_t)(eye.x1 - eye.x0), (uint32_t)(eye.y1 - eye.y0)}};
		vkCmdSetScissor(cmd_, 0, 1, &part);
		const int slices = 12;
		int slice = -1;
		for (int round = 0; round < 3; round++)
			for (int n = 0; n < 4; n++) {
				const int c = eye.order[n];
				slice++;
				if (!img[c] || !(count_[c][0] + count_[c][1]) || (round == 2 && !count_[c][1]))
					continue;
				Push p{};
				for (int i = 0; i < 3; i++)
					p.from[i] = camPos_[c][i] - eye.pos[i];
				p.from[3] = (float)slice / slices;
				p.view[0] = focal_ / (kW / 2), p.view[1] = focal_ / (kH / 2), p.view[2] = 0.999f / slices, p.view[3] = eye.gain[c];
				for (int k = std::min(n, 2) - 1; k >= 0 && round == 0; k--) // the two before it that see the most: the eye's own
					p.look[3] = p.look[3] * 8 + (img[eye.order[k]] ? eye.order[k] + 1 : 0);
				p.look[0] = (float)c, p.look[1] = round ? 0.0f : 1.0f; // (the last round, what is still empty: the meshes as they are, in one piece)
				const VkBuffer vb[2] = {vertices_.buffer, depths_.buffer};
				const VkDeviceSize off[2] = {(VkDeviceSize)c * kVerts * sizeof(Vertex), (VkDeviceSize)c * kDepthBytes};
				vkCmdBindVertexBuffers(cmd_, 0, 2, vb, off);
				vkCmdBindIndexBuffer(cmd_, indices_.buffer, (VkDeviceSize)c * kMaxIndices * 4, VK_INDEX_TYPE_UINT16);
				for (VkPipeline pl : {depthOnly_, blend_}) {
					vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pl);
					for (int surface = 0; surface < 3; surface++) {
						const uint32_t n = round < 2 ? count_[c][surface > 0] : surface ? 0 : count_[c][0] + count_[c][1];
						if (!n)
							continue;
						p.look[2] = (float)surface;
						// after the pipeline: Mesa's software driver loses for a stage what came before the first pipeline with it
						vkCmdPushConstants(cmd_, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(p), &p);
						vkCmdDrawIndexed(cmd_, n, 1, round == 2 ? kMaxIndices : surface ? count_[c][0] : 0, 0, 0);
					}
				}
			}
		vkCmdEndRenderPass(cmd_);
	}

	// a camera's mesh, cut along the edges of things -> its vertices, its triangles, the vote's texels
	void Surfaces(int c, const uint16_t *vertex, const uint8_t *img)
	{
		CameraLayers &l = layers_[c];
		// the same depth as last time (nothing moves): where its edges are holds for a while, whatever the picture's noise
		if (last_[c].size() == (size_t)kVerts && !memcmp(last_[c].data(), vertex, kVerts * 2) && ++same_[c] < 6)
			return;
		last_[c].assign(vertex, vertex + kVerts), same_[c] = 0;
		l.Build(vertex, img);
		memcpy(depths_.map + (size_t)c * kDepthBytes, l.Vertices(), kDepthBytes);
		memcpy(staging_.map + (size_t)4 * kW * kH + (size_t)c * kVerts * 4, l.Texels(), kVerts * 4);
		memcpy(staging_.map + (size_t)4 * kW * kH + (size_t)(c + 4) * kVerts * 4, l.Distances(), kVerts * 4);
		uint16_t *o = (uint16_t *)indices_.map + (size_t)c * kMaxIndices * 2; // those of each surface, then all of them
		memcpy(o, l.Whole().data(), l.Whole().size() * 2), memcpy(o + l.Whole().size(), l.Split().data(), l.Split().size() * 2);
		memcpy(o + kMaxIndices, l.All().data(), l.All().size() * 2);
		count_[c][0] = (uint32_t)l.Whole().size(), count_[c][1] = (uint32_t)l.Split().size();
	}

	bool Bad(VkResult r, const char *what)
	{
		if (r == VK_SUCCESS)
			return false;
		snprintf(why_, sizeof(why_), "%s: VkResult %d", what, (int)r);
		return true;
	}

	uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags want) const
	{
		for (uint32_t i = 0; i < mem_.memoryTypeCount; i++)
			if ((bits >> i & 1) && (mem_.memoryTypes[i].propertyFlags & want) == want)
				return i;
		for (uint32_t i = 0; i < mem_.memoryTypeCount; i++)
			if (bits >> i & 1)
				return i;
		return 0;
	}

	bool Device()
	{
		lib_ = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
		if (!lib_ || !(vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(lib_, "vkGetInstanceProcAddr"))) {
			snprintf(why_, sizeof(why_), "no libvulkan.so.1");
			return false;
		}
		vkCreateInstance = (PFN_vkCreateInstance)vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance");
		VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
		app.pApplicationName = "q1-ptprovider", app.apiVersion = VK_API_VERSION_1_1;
		VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
		ici.pApplicationInfo = &app;
		if (!vkCreateInstance || Bad(vkCreateInstance(&ici, nullptr, &inst_), "vkCreateInstance"))
			return false;
#define Q1_VK_LOAD(f) f = (PFN_##f)vkGetInstanceProcAddr(inst_, #f);
		Q1_VK_INSTANCE(Q1_VK_LOAD)
#undef Q1_VK_LOAD
		uint32_t n = 1;
		const VkResult r = vkEnumeratePhysicalDevices(inst_, &n, &phys_);
		if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !n) {
			snprintf(why_, sizeof(why_), "no Vulkan device");
			return false;
		}
		VkPhysicalDeviceProperties props;
		vkGetPhysicalDeviceProperties(phys_, &props);
		snprintf(name_, sizeof(name_), "%s", props.deviceName);
		vkGetPhysicalDeviceMemoryProperties(phys_, &mem_);
		uint32_t nq = 16;
		VkQueueFamilyProperties q[16];
		vkGetPhysicalDeviceQueueFamilyProperties(phys_, &nq, q);
		uint32_t family = 0;
		while (family < nq && !(q[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
			family++;
		if (family == nq) {
			snprintf(why_, sizeof(why_), "no graphics queue");
			return false;
		}
		uint32_t ne = 0;
		vkEnumerateDeviceExtensionProperties(phys_, nullptr, &ne, nullptr);
		std::vector<VkExtensionProperties> ext(ne);
		vkEnumerateDeviceExtensionProperties(phys_, nullptr, &ne, ext.data());
		std::vector<const char *> on;
		for (const char *want : {VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME})
			for (const VkExtensionProperties &e : ext)
				if (!strcmp(e.extensionName, want)) {
					on.push_back(want);
					break;
				}
		const float prio = 1;
		VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
		qi.queueFamilyIndex = family, qi.queueCount = 1, qi.pQueuePriorities = &prio;
		VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
		di.queueCreateInfoCount = 1, di.pQueueCreateInfos = &qi;
		di.enabledExtensionCount = (uint32_t)on.size(), di.ppEnabledExtensionNames = on.data();
		if (Bad(vkCreateDevice(phys_, &di, nullptr, &dev_), "vkCreateDevice"))
			return false;
#define Q1_VK_LOAD(f) f = (PFN_##f)vkGetDeviceProcAddr(dev_, #f);
		Q1_VK_DEVICE(Q1_VK_LOAD)
#undef Q1_VK_LOAD
		vkGetDeviceQueue(dev_, family, 0, &queue_);
		VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, pi.queueFamilyIndex = family;
		if (Bad(vkCreateCommandPool(dev_, &pi, nullptr, &cmdPool_), "a command pool"))
			return false;
		VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		ca.commandPool = cmdPool_, ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, ca.commandBufferCount = 1;
		VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		return !Bad(vkAllocateCommandBuffers(dev_, &ca, &cmd_), "a command buffer") && !Bad(vkCreateFence(dev_, &fi, nullptr, &fence_), "a fence");
	}

	bool Make(Buffer &b, VkDeviceSize size, VkBufferUsageFlags usage)
	{
		VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		bi.size = size, bi.usage = usage;
		if (Bad(vkCreateBuffer(dev_, &bi, nullptr, &b.buffer), "a buffer"))
			return false;
		VkMemoryRequirements mr;
		vkGetBufferMemoryRequirements(dev_, b.buffer, &mr);
		VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		ai.allocationSize = mr.size, ai.memoryTypeIndex = MemoryType(mr.memoryTypeBits, kHost);
		return !Bad(vkAllocateMemory(dev_, &ai, nullptr, &b.memory), "a buffer's memory") &&
		       !Bad(vkBindBufferMemory(dev_, b.buffer, b.memory, 0), "binding a buffer") &&
		       !Bad(vkMapMemory(dev_, b.memory, 0, VK_WHOLE_SIZE, 0, (void **)&b.map), "mapping a buffer");
	}

	bool Buffers(const RayFn &ray)
	{
		if (!Make(staging_, (VkDeviceSize)4 * (kW * kH + kVerts * 8), VK_BUFFER_USAGE_TRANSFER_SRC_BIT) ||
		    !Make(vertices_, (VkDeviceSize)4 * kVerts * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
		    !Make(depths_, (VkDeviceSize)4 * kDepthBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
		    !Make(indices_, (VkDeviceSize)4 * kMaxIndices * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
			return false;
		for (int c = 0; c < 4; c++) {
			Vertex *v = (Vertex *)vertices_.map + (size_t)c * kVerts;
			std::vector<uint8_t> ok(kVerts), lit(kVerts);
			for (int i = 0; i < kVerts; i++) {
				const double px = i % kCols * kStep, py = i / kCols * kStep;
				double d[3] = {0, 0, -1};
				ok[i] = ray(c, px, py, d);
				v[i] = {{(float)d[0], (float)d[1], (float)d[2]}, {(float)(px / kW), (float)(py / kH)}, kLens - (float)hypot(px - centre_[c][0], py - centre_[c][1])};
				lit[i] = v[i].inside > 0;
			}
			layers_[c].Configure(ok.data(), lit.data());
			const std::vector<uint16_t> room(kVerts, (uint16_t)(Q1CAM_VIEW_SCALE / 3)); // until there is a depth
			const std::vector<uint8_t> none((size_t)kW * kH, 0);
			Surfaces(c, room.data(), none.data());
			last_[c].clear();
		}
		return true;
	}

	//! The lenses' polynomials, from the rays of the raw pixels (least squares)
	bool Lenses(const RayFn &ray)
	{
		if (!Make(lenses_, 4 * sizeof(Lens), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT))
			return false;
		for (int c = 0; c < 4; c++) {
			Lens &l = ((Lens *)lenses_.map)[c];
			double f[3], r[3], d[3], n = 0, dot = 0;
			if (!ray(c, centre_[c][0], centre_[c][1], f) || !ray(c, centre_[c][0] + 50, centre_[c][1], r)) {
				snprintf(why_, sizeof(why_), "camera %d's lens", c);
				return false;
			}
			for (int i = 0; i < 3; i++)
				dot += f[i] * r[i];
			for (int i = 0; i < 3; i++)
				r[i] -= dot * f[i], n += r[i] * r[i];
			for (double &v : r)
				v /= sqrt(n);
			d[0] = f[1] * r[2] - f[2] * r[1], d[1] = f[2] * r[0] - f[0] * r[2], d[2] = f[0] * r[1] - f[1] * r[0];
			for (int i = 0; i < 3; i++)
				l.right[i] = (float)r[i], l.down[i] = (float)d[i], l.ahead[i] = (float)f[i], l.pos[i] = camPos_[c][i];
			for (int axis = 0; axis < 2; axis++) {
				const int N = 10;
				double m[N][N + 1] = {};
				for (int y = 0; y <= kH; y += 8)
					for (int x = 0; x <= kW; x += 8) {
						double q[3];
						if (hypot(x - centre_[c][0], y - centre_[c][1]) > kLens || !ray(c, x, y, q))
							continue;
						const double a = 1 + q[0] * f[0] + q[1] * f[1] + q[2] * f[2];
						const double s[2] = {(q[0] * r[0] + q[1] * r[1] + q[2] * r[2]) / a, (q[0] * d[0] + q[1] * d[1] + q[2] * d[2]) / a};
						const double k = s[0] * s[0] + s[1] * s[1], o = s[axis];
						l.down[3] = std::max(l.down[3], (float)k);
						const double b[N + 1] = {1, s[0], s[1], s[0] * s[1], s[0] * s[0], s[1] * s[1], o * k, o * k * k, o * k * k * k, o * k * k * k * k, (double)(axis ? y : x)};
						for (int i = 0; i < N; i++)
							for (int j = 0; j <= N; j++)
								m[i][j] += b[i] * b[j];
					}
				for (int i = 0; i < N; i++) { // Gauss-Jordan; the matrix is positive definite
					int best = i;
					for (int j = i + 1; j < N; j++)
						best = fabs(m[j][i]) > fabs(m[best][i]) ? j : best;
					std::swap(m[i], m[best]);
					for (int j = 0; j < N; j++)
						if (const double k = j == i ? 0 : m[j][i] / m[i][i])
							for (int t = i; t <= N; t++)
								m[j][t] -= k * m[i][t];
				}
				for (int i = 0; i < N; i++)
					l.raw[axis][i] = (float)(m[i][N] / m[i][i]);
			}
		}
		return true;
	}

	VkImageCreateInfo ImageInfo(VkFormat f, VkImageTiling tiling, VkImageUsageFlags usage, uint32_t layers) const
	{
		VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		ii.imageType = VK_IMAGE_TYPE_2D, ii.format = f, ii.extent = {(uint32_t)kW, (uint32_t)kH, 1};
		ii.mipLevels = 1, ii.arrayLayers = layers, ii.samples = VK_SAMPLE_COUNT_1_BIT, ii.tiling = tiling, ii.usage = usage;
		return ii;
	}
	bool OwnImage(const VkImageCreateInfo &ii, VkImage &image, VkDeviceMemory &memory)
	{
		if (Bad(vkCreateImage(dev_, &ii, nullptr, &image), "an image"))
			return false;
		VkMemoryRequirements mr;
		vkGetImageMemoryRequirements(dev_, image, &mr);
		VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		ai.allocationSize = mr.size, ai.memoryTypeIndex = MemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		return !Bad(vkAllocateMemory(dev_, &ai, nullptr, &memory), "an image's memory") &&
		       !Bad(vkBindImageMemory(dev_, image, memory, 0), "binding an image");
	}
	bool View(VkImage image, VkFormat f, VkImageAspectFlags aspect, VkImageViewType type, uint32_t layers, VkImageView &view, uint32_t first = 0)
	{
		VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		vi.image = image, vi.viewType = type, vi.format = f;
		vi.subresourceRange = {aspect, 0, 1, first, layers};
		return !Bad(vkCreateImageView(dev_, &vi, nullptr, &view), "an image view");
	}

	bool Images()
	{
		if (!OwnImage(ImageInfo(VK_FORMAT_R8_UNORM, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 4), cams_,
		              camsMem_) ||
		    !View(cams_, VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 4, camsView_))
			return false;
		VkImageCreateInfo vi = ImageInfo(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 8);
		vi.extent = {(uint32_t)kCols, (uint32_t)kRows, 1};
		if (!OwnImage(vi, verts_, vertsMem_) || !View(verts_, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 8, vertsView_))
			return false;
		for (int i = 0; i < 2; i++) { // how the other cameras fit, the vote: half the raw pictures' size
			VkImageCreateInfo si = ImageInfo(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, 4);
			si.extent = {(uint32_t)kW / 2, (uint32_t)kH / 2, 1};
			if (!OwnImage(si, sides_[i], sidesMem_[i]) || !View(sides_[i], VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 4, sidesView_[i]))
				return false;
			for (uint32_t c = 0; c < 4; c++)
				if (!View(sides_[i], VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, sideView_[i][c], c))
					return false;
		}
		for (VkFormat f : {VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D32_SFLOAT}) {
			VkFormatProperties fp;
			vkGetPhysicalDeviceFormatProperties(phys_, f, &fp);
			if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
				depthFormat_ = f;
				break;
			}
		}
		return OwnImage(ImageInfo(depthFormat_, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, 1), depth_, depthMem_) &&
		       View(depth_, depthFormat_, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_VIEW_TYPE_2D, 1, depthView_);
	}

	bool Pipelines()
	{
		VkAttachmentDescription at[2] = {};
		at[0].format = VK_FORMAT_R8G8B8A8_UNORM, at[0].samples = VK_SAMPLE_COUNT_1_BIT;
		at[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, at[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		at[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, at[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		at[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, at[0].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
		at[1] = at[0];
		at[1].format = depthFormat_, at[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		at[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, depth{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
		VkSubpassDescription sp{};
		sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, sp.colorAttachmentCount = 1, sp.pColorAttachments = &color, sp.pDepthStencilAttachment = &depth;
		// the two eyes share the depth image; the target is read by the host (tests) or by vrcompositor after the fence
		VkSubpassDependency dep[2] = {};
		dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		dep[0].srcStageMask = dep[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
		                                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dep[0].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		dep[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
		                       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
		dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		dep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, dep[1].dstStageMask = VK_PIPELINE_STAGE_HOST_BIT;
		dep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, dep[1].dstAccessMask = VK_ACCESS_HOST_READ_BIT;
		VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
		ri.attachmentCount = 2, ri.pAttachments = at, ri.subpassCount = 1, ri.pSubpasses = &sp, ri.dependencyCount = 2, ri.pDependencies = dep;
		if (Bad(vkCreateRenderPass(dev_, &ri, nullptr, &pass_), "a render pass"))
			return false;

		// the sides' passes: drawn, then looked at by the next one
		at[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		VkSubpassDescription one = sp;
		one.pDepthStencilAttachment = nullptr;
		dep[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, dep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		dep[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT, dep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		dep[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, dep[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		ri.attachmentCount = 1, ri.pSubpasses = &one;
		if (Bad(vkCreateRenderPass(dev_, &ri, nullptr, &sidePass_), "the sides' render pass"))
			return false;
		for (int i = 0; i < 8; i++) {
			VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
			fi.renderPass = sidePass_, fi.attachmentCount = 1, fi.pAttachments = &sideView_[i / 4][i % 4], fi.width = kW / 2, fi.height = kH / 2, fi.layers = 1;
			if (Bad(vkCreateFramebuffer(dev_, &fi, nullptr, &sideFb_[i / 4][i % 4]), "a side's framebuffer"))
				return false;
		}

		VkSamplerCreateInfo sa{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
		sa.magFilter = sa.minFilter = VK_FILTER_LINEAR;
		sa.addressModeU = sa.addressModeV = sa.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		VkDescriptorSetLayoutBinding lb[5];
		for (uint32_t i = 0; i < 5; i++)
			lb[i] = {i, i == 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
		VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		li.bindingCount = 5, li.pBindings = lb;
		const VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
		const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
		VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		di.maxSets = 1, di.poolSizeCount = 2, di.pPoolSizes = ps;
		if (Bad(vkCreateSampler(dev_, &sa, nullptr, &sampler_), "a sampler") ||
		    Bad(vkCreateDescriptorSetLayout(dev_, &li, nullptr, &setLayout_), "a set layout") ||
		    Bad(vkCreateDescriptorPool(dev_, &di, nullptr, &setPool_), "a descriptor pool"))
			return false;
		VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		da.descriptorPool = setPool_, da.descriptorSetCount = 1, da.pSetLayouts = &setLayout_;
		if (Bad(vkAllocateDescriptorSets(dev_, &da, &set_), "a descriptor set"))
			return false;
		const VkImageView look[5] = {camsView_, vertsView_, VK_NULL_HANDLE, sidesView_[0], sidesView_[1]};
		const VkDescriptorBufferInfo lens{lenses_.buffer, 0, VK_WHOLE_SIZE};
		VkDescriptorImageInfo im[5];
		VkWriteDescriptorSet wr[5];
		for (uint32_t i = 0; i < 5; i++) {
			im[i] = {sampler_, look[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
			wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			wr[i].dstSet = set_, wr[i].dstBinding = i, wr[i].descriptorCount = 1, wr[i].descriptorType = lb[i].descriptorType;
			wr[i].pImageInfo = i == 2 ? nullptr : &im[i], wr[i].pBufferInfo = i == 2 ? &lens : nullptr;
		}
		vkUpdateDescriptorSets(dev_, 5, wr, 0, nullptr);
		VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		pl.setLayoutCount = 1, pl.pSetLayouts = &setLayout_, pl.pushConstantRangeCount = 1, pl.pPushConstantRanges = &pr;
		if (Bad(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_), "a pipeline layout"))
			return false;

		const struct
		{
			const uint32_t *code;
			size_t size;
			const char *what;
		} shader[6] = {{roomview_warp_vert, sizeof(roomview_warp_vert), "the vertex shader"},
		               {roomview_warp_frag, sizeof(roomview_warp_frag), "the fragment shader"},
		               {roomview_warp_depth_frag, sizeof(roomview_warp_depth_frag), "the depth pass's shader"}, // (the Adreno needs one: see there)
		               {roomview_side_vert, sizeof(roomview_side_vert), "the sides' vertex shader"},
		               {roomview_side_match_frag, sizeof(roomview_side_match_frag), "the sides' first shader"},
		               {roomview_side_vote_frag, sizeof(roomview_side_vote_frag), "the sides' second shader"}};
		VkShaderModule mod[6] = {};
		for (int i = 0; i < 6; i++) {
			VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
			mi.codeSize = shader[i].size, mi.pCode = shader[i].code;
			if (Bad(vkCreateShaderModule(dev_, &mi, nullptr, &mod[i]), shader[i].what))
				return false;
		}
		VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
		st[0].stage = VK_SHADER_STAGE_VERTEX_BIT, st[0].module = mod[0], st[0].pName = "main";
		st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, st[1].module = mod[2], st[1].pName = "main";
		const VkVertexInputBindingDescription vb[2] = {{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX}, {1, sizeof(CameraLayers::Vertex), VK_VERTEX_INPUT_RATE_VERTEX}};
		const VkVertexInputAttributeDescription va[3] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12}, {2, 1, VK_FORMAT_R16G16B16A16_UNORM, 0}};
		VkPipelineVertexInputStateCreateInfo vs{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
		vs.vertexBindingDescriptionCount = 2, vs.pVertexBindingDescriptions = vb, vs.vertexAttributeDescriptionCount = 3, vs.pVertexAttributeDescriptions = va;
		VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
		ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
		const VkViewport vp{0, 0, (float)kW, (float)kH, 0, 1};
		const VkRect2D sc{{0, 0}, {(uint32_t)kW, (uint32_t)kH}};
		VkPipelineViewportStateCreateInfo vw{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
		vw.viewportCount = vw.scissorCount = 1, vw.pViewports = &vp, vw.pScissors = &sc;
		// a camera's picture is not mirrored in the eye's (at most turned): a triangle that turned over is the mesh folded back
		// on itself, seen from behind
		VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
		rs.cullMode = VK_CULL_MODE_BACK_BIT, rs.frontFace = VK_FRONT_FACE_CLOCKWISE, rs.lineWidth = 1;
		VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
		ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
		VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
		ds.depthTestEnable = VK_TRUE, ds.depthWriteEnable = VK_TRUE, ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
		VkPipelineColorBlendAttachmentState ba{};
		VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
		cb.attachmentCount = 1, cb.pAttachments = &ba;
		const VkDynamicState dyn = VK_DYNAMIC_STATE_SCISSOR;
		VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
		dy.dynamicStateCount = 1, dy.pDynamicStates = &dyn;
		VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
		gi.stageCount = 2, gi.pStages = st, gi.pVertexInputState = &vs, gi.pInputAssemblyState = &ia, gi.pViewportState = &vw, gi.pRasterizationState = &rs;
		gi.pMultisampleState = &ms, gi.pDepthStencilState = &ds, gi.pColorBlendState = &cb, gi.pDynamicState = &dy, gi.layout = layout_, gi.renderPass = pass_;
		if (Bad(vkCreateGraphicsPipelines(dev_, VK_NULL_HANDLE, 1, &gi, nullptr, &depthOnly_), "the depth pipeline"))
			return false;
		st[1].module = mod[1], ds.depthWriteEnable = VK_FALSE;
		// front to back: each draw takes a share of what is left (1 - alpha so far)
		ba.blendEnable = VK_TRUE, ba.colorWriteMask = VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_A_BIT;
		ba.srcColorBlendFactor = ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
		ba.dstColorBlendFactor = ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE, ba.colorBlendOp = ba.alphaBlendOp = VK_BLEND_OP_ADD;
		if (Bad(vkCreateGraphicsPipelines(dev_, VK_NULL_HANDLE, 1, &gi, nullptr, &blend_), "the blend pipeline"))
			return false;
		const VkViewport half{0, 0, (float)(kW / 2), (float)(kH / 2), 0, 1};
		const VkRect2D whole{{0, 0}, {(uint32_t)kW / 2, (uint32_t)kH / 2}};
		vw.pViewports = &half, vw.pScissors = &whole;
		st[0].module = mod[3], rs.cullMode = VK_CULL_MODE_NONE, ba.blendEnable = VK_FALSE, ba.colorWriteMask = 15;
		gi.pDepthStencilState = nullptr, gi.pDynamicState = nullptr, gi.renderPass = sidePass_;
		for (int i = 0; i < 2; i++) {
			st[1].module = mod[4 + i];
			if (Bad(vkCreateGraphicsPipelines(dev_, VK_NULL_HANDLE, 1, &gi, nullptr, &side_[i]), "a side's pipeline"))
				return false;
		}
		for (VkShaderModule m : mod)
			vkDestroyShaderModule(dev_, m, nullptr);
		return true;
	}

	char why_[160] = "", name_[256] = "";
	void *lib_ = nullptr;
	float camPos_[4][3] = {}, centre_[4][2] = {}, focal_ = 191;
	VkInstance inst_ = VK_NULL_HANDLE;
	VkPhysicalDevice phys_ = VK_NULL_HANDLE;
	VkPhysicalDeviceMemoryProperties mem_ = {};
	VkDevice dev_ = VK_NULL_HANDLE;
	VkQueue queue_ = VK_NULL_HANDLE;
	VkCommandPool cmdPool_ = VK_NULL_HANDLE;
	VkCommandBuffer cmd_ = VK_NULL_HANDLE;
	VkFence fence_ = VK_NULL_HANDLE;
	Buffer staging_, vertices_, depths_, indices_, lenses_;
	std::vector<CameraLayers> layers_ = std::vector<CameraLayers>(4);
	std::vector<uint16_t> last_[4]; //!< the depth they were made from, and how many pictures ago
	int same_[4] = {};
	uint32_t count_[4][2] = {};  //!< indices of the cells with one surface, and after them of those with two
	VkImage cams_ = VK_NULL_HANDLE, verts_ = VK_NULL_HANDLE, depth_ = VK_NULL_HANDLE;
	VkDeviceMemory camsMem_ = VK_NULL_HANDLE, vertsMem_ = VK_NULL_HANDLE, depthMem_ = VK_NULL_HANDLE;
	VkImageView camsView_ = VK_NULL_HANDLE, vertsView_ = VK_NULL_HANDLE, depthView_ = VK_NULL_HANDLE;
	VkFormat depthFormat_ = VK_FORMAT_D16_UNORM; //!< the one every device has
	bool camsReady_ = false, sidesReady_ = false;
	VkImage sides_[2] = {}; //!< of each camera, beside its edges: how the other cameras' pictures fit; which surface a pixel belongs to
	VkDeviceMemory sidesMem_[2] = {};
	VkImageView sidesView_[2] = {}, sideView_[2][4] = {};
	VkFramebuffer sideFb_[2][4] = {};
	VkRenderPass sidePass_ = VK_NULL_HANDLE;
	VkPipeline side_[2] = {};
	VkRenderPass pass_ = VK_NULL_HANDLE;
	VkSampler sampler_ = VK_NULL_HANDLE;
	VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
	VkDescriptorPool setPool_ = VK_NULL_HANDLE;
	VkDescriptorSet set_ = VK_NULL_HANDLE;
	VkPipelineLayout layout_ = VK_NULL_HANDLE;
	VkPipeline depthOnly_ = VK_NULL_HANDLE, blend_ = VK_NULL_HANDLE;
	std::vector<Target> targets_;

#define Q1_VK_MEMBER(f) PFN_##f f = nullptr;
	PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
	PFN_vkCreateInstance vkCreateInstance = nullptr;
	Q1_VK_INSTANCE(Q1_VK_MEMBER)
	Q1_VK_DEVICE(Q1_VK_MEMBER)
#undef Q1_VK_MEMBER
};
