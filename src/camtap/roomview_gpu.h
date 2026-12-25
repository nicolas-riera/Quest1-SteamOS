// The room view's picture of each eye, drawn by the GPU (q1-ptprovider; docs/passthrough.md, "Each eye's own picture").
//
// Each of the four cameras' pictures is a mesh (a vertex every kStep raw pixels) whose vertices have a distance, from
// driver_quest1's stereo depth, made into one surface around the head without cuts (camera_surface.h); seen from the eye, the mesh puts every pixel of the camera where the eye sees that point.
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
#include "camera_surface.h"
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
	X(vkCmdCopyBufferToImage) X(vkCmdBeginRenderPass) X(vkCmdClearAttachments) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) \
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
		memcpy(camPos_, camPos, sizeof(camPos_)), focal_ = focal;
		return Device() && Buffers(ray, centre) && Images() && Pipelines();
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
	//! triangles given to the GPU for the last Draw, and those of the four meshes
	uint32_t Drawn() const { return drawn_ / 3; }
	uint32_t Triangles() const { return (part_[0][kParts] + part_[1][kParts] + part_[2][kParts] + part_[3][kParts]) / 3; }

	//! Two pictures at a time: one is prepared while the GPU has the other. Each has its own buffers; the GPU draws them in turn.
	static const int kJobs = 2;
	//! Copies the four raw pictures (null: left alone) for the next Submit of this job, which then does not look at them any more (loaded).
	void Load(const uint8_t *const img[4], int job = 0)
	{
		for (int c = 0; c < 4; c++)
			if (img[c])
				memcpy(job_[job].staging.map + (size_t)c * kW * kH, img[c], (size_t)kW * kH);
	}

	//! Draws both eyes' pictures (target -1: not this one) and waits for them. img: the four raw pictures (null = this camera is
	//! left out); vertex: for each camera kVerts inverse distances, as q1cam_depth_views has them (all null = as last time).
	//! turn: row-major 3 x 3, the head frame of these pictures -> that of the last ones (null: the same); from: that of the pictures
	//! the depth was made from -> these ones' (null: the same; camera_surface.h). Where no camera sees, the picture is black.
	bool Draw(const uint8_t *const img[4], const uint16_t *const vertex[4], const Eye eye[2], const int target[2], const float *turn = nullptr,
	          const float *from = nullptr)
	{
		Load(img);
		return Submit(img, vertex, eye, target, turn, from) && Wait();
	}
	//! Draw without the wait. The job's targets are drawn when its Wait returns, which another thread may do; until then it is not to be used again.
	//! Load has the pictures already.
	bool Submit(const uint8_t *const img[4], const uint16_t *const vertex[4], const Eye eye[2], const int target[2], const float *turn = nullptr,
	            const float *from = nullptr, int job = 0)
	{
		Job &j = job_[job];
		VkBufferImageCopy cp[4];
		uint32_t copies = 0;
		if (vertex[0] || vertex[1] || vertex[2] || vertex[3])
			surface_.Build(vertex, turn, from);
		Distances(j);
		for (int c = 0; c < 4; c++) {
			if (!img[c])
				continue;
			VkBufferImageCopy r{};
			r.bufferOffset = (VkDeviceSize)c * kW * kH;
			r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, (uint32_t)c, 1}, r.imageExtent = {(uint32_t)kW, (uint32_t)kH, 1};
			cp[copies++] = r;
		}
		VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		vkBeginCommandBuffer(j.cmd, &bi);
		VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = cams_, b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 4};
		b.oldLayout = camsReady_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
		b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		vkCmdPipelineBarrier(j.cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
		if (copies)
			vkCmdCopyBufferToImage(j.cmd, j.staging.buffer, cams_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, copies, cp);
		b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		vkCmdPipelineBarrier(j.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
		camsReady_ = true;
		drawn_ = 0;
		for (int e = 0; e < 2; e++)
			if (target[e] >= 0)
				DrawEye(j, eye[e], targets_[target[e]], img);
		vkEndCommandBuffer(j.cmd);
		VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
		si.commandBufferCount = 1, si.pCommandBuffers = &j.cmd;
		return !Bad(vkQueueSubmit(queue_, 1, &si, j.fence), "a submit");
	}
	bool Wait(int job = 0)
	{
		if (Bad(vkWaitForFences(dev_, 1, &job_[job].fence, VK_TRUE, 10000000000ull), "a fence"))
			return false;
		vkResetFences(dev_, 1, &job_[job].fence);
		return true;
	}

private:
	//! Raw pixels from its centre that a lens lights: measured on the four (2026-12-17), as bright as elsewhere to 310 to 330, a third
	//! of it at 340, black from 360, where the calibration's model still goes on to 380
	static constexpr float kLens = 320;
	static const VkMemoryPropertyFlags kHost = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	static const int kMaxIndices = (kCols - 1) * (kRows - 1) * 6;
	static const int kDepthBytes = kVerts * 4; //!< a camera's part of a job's depths: two 16-bit numbers a vertex, the first one used
	struct Vertex
	{
		float dir[3], at[2], inside; //!< inside: pixels to the edge of what the lens lights
	};
	//! A mesh's triangles by what its camera gives there the first time round (roomview_warp_share.glsl): all of it (most of
	//! them), all of it somewhere, some at most, nothing
	enum Part { kWhole, kSome, kFaint, kNothing, kParts };
	static const int kStrip = 8; //!< quads
	static int PartOf(const Vertex &a, const Vertex &b, const Vertex &c)
	{
		// the share follows the least of these; each is linear over a triangle, so its corners say what it does inside
		float low = 1e9f, high = 1e9f;
		const auto side = [&](float x, float y, float z) { low = std::min({low, x, y, z}), high = std::min(high, std::max({x, y, z})); };
		side(a.at[0] * kW, b.at[0] * kW, c.at[0] * kW), side(kW - a.at[0] * kW, kW - b.at[0] * kW, kW - c.at[0] * kW);
		side(a.at[1] * kH, b.at[1] * kH, c.at[1] * kH), side(kH - a.at[1] * kH, kH - b.at[1] * kH, kH - c.at[1] * kH);
		side(a.inside, b.inside, c.inside);
		return low >= 44.1f ? kWhole : high <= 4 ? kNothing : high < 43.9f ? kFaint : kSome;
	}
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
	struct Job //!< what a picture on its way needs of its own
	{
		Buffer staging, depths;
		VkCommandBuffer cmd = VK_NULL_HANDLE;
		VkFence fence = VK_NULL_HANDLE;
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

	// One eye, in one render pass. A camera's mesh can cover itself (a hand in front of a wall): it goes into the depth buffer
	// first, then only its nearest surface is blended. Each draw has its own slice of the depth range, farther than the slices
	// before, and only what it covers wholly is in the depth buffer: there the GPU skips every later draw, where it fades (its
	// picture's rim) they add what is missing. Drawn over each other whole, the four took 12 ms
	// a frame for both eyes (2026-12-17).
	// Most of the rest was the triangles, not the pixels (5.4 of 8.8 ms, 2026-12-25), so each draw has only those that can add something:
	// the second time round none that gave all there was the first time, in the depth only what can cover, and the first
	// camera's middle, with nothing under it, at once in both.
	void DrawEye(const Job &j, const Eye &eye, const Target &t, const uint8_t *const img[4])
	{
		VkClearValue clear[2] = {};
		clear[0].color.float32[0] = clear[0].color.float32[2] = 128 / 255.0f; // neutral chroma; G and A start empty
		clear[1].depthStencil.depth = 1;
		VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
		rb.renderPass = pass_, rb.framebuffer = t.fb, rb.renderArea.extent = {(uint32_t)kW, (uint32_t)kH};
		rb.clearValueCount = 2, rb.pClearValues = clear;
		vkCmdBeginRenderPass(j.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
		const VkClearAttachment depth{VK_IMAGE_ASPECT_DEPTH_BIT, 0, clear[1]}; // (not by the render pass: see there)
		const VkClearRect all{rb.renderArea, 0, 1};
		vkCmdClearAttachments(j.cmd, 1, &depth, 1, &all);
		vkCmdBindDescriptorSets(j.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &set_, 0, nullptr);
		// The whole picture, always. Beyond it vrcompositor stretches its edge, so an edge left undrawn (black) came into view
		// on fast head turns (until 2026-12-18 the provider drew only to 64 degrees on the nose side; issue #112).
		const VkRect2D part{{0, 0}, {(uint32_t)kW, (uint32_t)kH}};
		vkCmdSetScissor(j.cmd, 0, 1, &part);
		const int slices = 8;
		int slice = -1;
		for (int round = 0; round < 2; round++)
			for (int n = 0; n < 4; n++) {
				const int c = eye.order[n];
				slice++;
				if (!img[c] || !part_[c][kParts])
					continue;
				Push p{};
				for (int i = 0; i < 3; i++)
					p.from[i] = camPos_[c][i] - eye.pos[i];
				p.from[3] = (float)slice / slices;
				p.view[0] = focal_ / (kW / 2), p.view[1] = focal_ / (kH / 2), p.view[2] = 0.999f / slices, p.view[3] = eye.gain[c];
				p.look[0] = (float)c, p.look[1] = round ? 0.0f : 1.0f;
				const VkBuffer vb[2] = {vertices_.buffer, j.depths.buffer};
				const VkDeviceSize off[2] = {(VkDeviceSize)c * kVerts * sizeof(Vertex), (VkDeviceSize)c * kDepthBytes};
				vkCmdBindVertexBuffers(j.cmd, 0, 2, vb, off);
				vkCmdBindIndexBuffer(j.cmd, indices_.buffer, (VkDeviceSize)c * kMaxIndices * 2, VK_INDEX_TYPE_UINT16);
				const auto draw = [&](VkPipeline pl, Part first, Part end) {
					if (part_[c][end] == part_[c][first])
						return;
					vkCmdBindPipeline(j.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl);
					// after the pipeline: Mesa's software driver loses for a stage what came before the first pipeline with it
					vkCmdPushConstants(j.cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(p), &p);
					vkCmdDrawIndexed(j.cmd, part_[c][end] - part_[c][first], 1, part_[c][first], 0, 0);
					drawn_ += part_[c][end] - part_[c][first];
				};
				if (round) {
					draw(depthOnly_, kSome, kParts), draw(blend_, kSome, kParts);
				} else if (slice) {
					draw(depthOnly_, kWhole, kFaint), draw(blend_, kWhole, kNothing);
				} else {
					draw(depthOnly_, kSome, kFaint), draw(solid_, kWhole, kSome), draw(blend_, kSome, kNothing);
				}
			}
		vkCmdEndRenderPass(j.cmd);
	}

	// the surface -> the cameras' vertices' distances
	void Distances(Job &j)
	{
		for (int c = 0; c < 4; c++) {
			const uint16_t *inv = surface_.Vertices(c);
			uint32_t *o = (uint32_t *)(j.depths.map + (size_t)c * kDepthBytes);
			for (int i = 0; i < kVerts; i++)
				o[i] = inv[i];
		}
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
		for (Job &j : job_)
			if (Bad(vkAllocateCommandBuffers(dev_, &ca, &j.cmd), "a command buffer") || Bad(vkCreateFence(dev_, &fi, nullptr, &j.fence), "a fence"))
				return false;
		return true;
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

	bool Buffers(const RayFn &ray, const float centre[4][2])
	{
		for (Job &j : job_)
			if (!Make(j.staging, (VkDeviceSize)4 * kW * kH, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) ||
			    !Make(j.depths, (VkDeviceSize)4 * kDepthBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
				return false;
		if (!Make(vertices_, (VkDeviceSize)4 * kVerts * sizeof(Vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
		    !Make(indices_, (VkDeviceSize)4 * kMaxIndices * 2, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
			return false;
		for (int c = 0; c < 4; c++) {
			Vertex *v = (Vertex *)vertices_.map + (size_t)c * kVerts;
			std::vector<uint8_t> ok(kVerts);
			for (int i = 0; i < kVerts; i++) {
				const double px = i % kCols * kStep, py = i / kCols * kStep;
				double d[3] = {0, 0, -1};
				ok[i] = ray(c, px, py, d);
				for (int k = 0; k < 3; k++)
					dirs_[c][i][k] = ok[i] ? (float)d[k] : 0.0f;
				v[i] = {{(float)d[0], (float)d[1], (float)d[2]}, {(float)(px / kW), (float)(py / kH)}, kLens - (float)hypot(px - centre[c][0], py - centre[c][1])};
			}
			std::vector<uint16_t> part[kParts];
			for (int from = 0; from + 1 < kCols; from += kStrip) // in strips: the GPU still has the row above's vertices then
				for (int y = 0; y + 1 < kRows; y++)
					for (int x = from; x < std::min(from + kStrip, kCols - 1); x++) {
						const int a = y * kCols + x, b = a + kCols;
						if (!ok[a] || !ok[a + 1] || !ok[b] || !ok[b + 1])
							continue;
						const int two[2][3] = {{a, a + 1, b}, {a + 1, b + 1, b}};
						for (const auto &t : two) {
							std::vector<uint16_t> &p = part[PartOf(v[t[0]], v[t[1]], v[t[2]])];
							p.insert(p.end(), {(uint16_t)t[0], (uint16_t)t[1], (uint16_t)t[2]});
						}
					}
			uint32_t at = 0;
			for (int i = 0; i < kParts; i++) {
				std::copy(part[i].begin(), part[i].end(), (uint16_t *)indices_.map + (size_t)c * kMaxIndices + at);
				part_[c][i] = at, at += (uint32_t)part[i].size();
			}
			part_[c][kParts] = at;
		}
		const float(*const dirs[4])[3] = {dirs_[0], dirs_[1], dirs_[2], dirs_[3]};
		surface_.Configure(dirs, camPos_);
		const std::vector<uint16_t> room(kVerts, (uint16_t)(Q1CAM_VIEW_SCALE / 3)); // until there is a depth
		const uint16_t *const all[4] = {room.data(), room.data(), room.data(), room.data()};
		surface_.Build(all, nullptr, nullptr);
		for (Job &j : job_)
			Distances(j);
		surface_.Reset();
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
	bool View(VkImage image, VkFormat f, VkImageAspectFlags aspect, VkImageViewType type, uint32_t layers, VkImageView &view)
	{
		VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		vi.image = image, vi.viewType = type, vi.format = f;
		vi.subresourceRange = {aspect, 0, 1, 0, layers};
		return !Bad(vkCreateImageView(dev_, &vi, nullptr, &view), "an image view");
	}

	bool Images()
	{
		if (!OwnImage(ImageInfo(VK_FORMAT_R8_UNORM, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 4), cams_,
		              camsMem_) ||
		    !View(cams_, VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 4, camsView_))
			return false;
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
		// The depth is cleared by DrawEye, inside the pass. Cleared by the pass itself, the Adreno's driver has the GPU mark its coarse depth
		// (LRZ) as cleared, and in some sessions, from some moment on, those marks are read and written at an address that lost its upper
		// half: 200 GPU page faults a second for as long as the session lasts (2026-12-25, docs/passthrough.md: none this way)
		at[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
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

		VkSamplerCreateInfo sa{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
		sa.magFilter = sa.minFilter = VK_FILTER_LINEAR;
		sa.addressModeU = sa.addressModeV = sa.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		const VkDescriptorSetLayoutBinding lb{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
		VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		li.bindingCount = 1, li.pBindings = &lb;
		const VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
		const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
		VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		di.maxSets = 1, di.poolSizeCount = 1, di.pPoolSizes = &ps;
		if (Bad(vkCreateSampler(dev_, &sa, nullptr, &sampler_), "a sampler") ||
		    Bad(vkCreateDescriptorSetLayout(dev_, &li, nullptr, &setLayout_), "a set layout") ||
		    Bad(vkCreateDescriptorPool(dev_, &di, nullptr, &setPool_), "a descriptor pool"))
			return false;
		VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		da.descriptorPool = setPool_, da.descriptorSetCount = 1, da.pSetLayouts = &setLayout_;
		if (Bad(vkAllocateDescriptorSets(dev_, &da, &set_), "a descriptor set"))
			return false;
		const VkDescriptorImageInfo im{sampler_, camsView_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		wr.dstSet = set_, wr.descriptorCount = 1, wr.descriptorType = lb.descriptorType, wr.pImageInfo = &im;
		vkUpdateDescriptorSets(dev_, 1, &wr, 0, nullptr);
		VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		pl.setLayoutCount = 1, pl.pSetLayouts = &setLayout_, pl.pushConstantRangeCount = 1, pl.pPushConstantRanges = &pr;
		if (Bad(vkCreatePipelineLayout(dev_, &pl, nullptr, &layout_), "a pipeline layout"))
			return false;

		const struct
		{
			const uint32_t *code;
			size_t size;
			const char *what;
		} shader[3] = {{roomview_warp_vert, sizeof(roomview_warp_vert), "the vertex shader"},
		               {roomview_warp_frag, sizeof(roomview_warp_frag), "the fragment shader"},
		               {roomview_warp_depth_frag, sizeof(roomview_warp_depth_frag), "the depth pass's shader"}}; // (the Adreno needs one: see there)
		VkShaderModule mod[3] = {};
		for (int i = 0; i < 3; i++) {
			VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
			mi.codeSize = shader[i].size, mi.pCode = shader[i].code;
			if (Bad(vkCreateShaderModule(dev_, &mi, nullptr, &mod[i]), shader[i].what))
				return false;
		}
		VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
		st[0].stage = VK_SHADER_STAGE_VERTEX_BIT, st[0].module = mod[0], st[0].pName = "main";
		st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT, st[1].module = mod[2], st[1].pName = "main";
		const VkVertexInputBindingDescription vb[2] = {{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX}, {1, 4, VK_VERTEX_INPUT_RATE_VERTEX}};
		const VkVertexInputAttributeDescription va[3] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12}, {2, 1, VK_FORMAT_R16G16_UNORM, 0}};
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
		st[1].module = mod[1], ba.colorWriteMask = VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_A_BIT;
		if (Bad(vkCreateGraphicsPipelines(dev_, VK_NULL_HANDLE, 1, &gi, nullptr, &solid_), "the solid pipeline"))
			return false;
		ds.depthWriteEnable = VK_FALSE;
		// front to back: each draw takes a share of what is left (1 - alpha so far)
		ba.blendEnable = VK_TRUE;
		ba.srcColorBlendFactor = ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
		ba.dstColorBlendFactor = ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE, ba.colorBlendOp = ba.alphaBlendOp = VK_BLEND_OP_ADD;
		if (Bad(vkCreateGraphicsPipelines(dev_, VK_NULL_HANDLE, 1, &gi, nullptr, &blend_), "the blend pipeline"))
			return false;
		for (VkShaderModule m : mod)
			vkDestroyShaderModule(dev_, m, nullptr);
		return true;
	}

	char why_[160] = "", name_[256] = "";
	void *lib_ = nullptr;
	float camPos_[4][3] = {}, focal_ = 191;
	VkInstance inst_ = VK_NULL_HANDLE;
	VkPhysicalDevice phys_ = VK_NULL_HANDLE;
	VkPhysicalDeviceMemoryProperties mem_ = {};
	VkDevice dev_ = VK_NULL_HANDLE;
	VkQueue queue_ = VK_NULL_HANDLE;
	VkCommandPool cmdPool_ = VK_NULL_HANDLE;
	Job job_[kJobs];
	Buffer vertices_, indices_;
	HeadSurface surface_;
	float dirs_[4][kVerts][3];
	uint32_t part_[4][kParts + 1] = {}; //!< each camera's mesh: where the indices of its parts start, and end
	uint32_t drawn_ = 0;
	VkImage cams_ = VK_NULL_HANDLE, depth_ = VK_NULL_HANDLE;
	VkDeviceMemory camsMem_ = VK_NULL_HANDLE, depthMem_ = VK_NULL_HANDLE;
	VkImageView camsView_ = VK_NULL_HANDLE, depthView_ = VK_NULL_HANDLE;
	VkFormat depthFormat_ = VK_FORMAT_D16_UNORM; //!< the one every device has
	bool camsReady_ = false;
	VkRenderPass pass_ = VK_NULL_HANDLE;
	VkSampler sampler_ = VK_NULL_HANDLE;
	VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
	VkDescriptorPool setPool_ = VK_NULL_HANDLE;
	VkDescriptorSet set_ = VK_NULL_HANDLE;
	VkPipelineLayout layout_ = VK_NULL_HANDLE;
	VkPipeline depthOnly_ = VK_NULL_HANDLE, solid_ = VK_NULL_HANDLE, blend_ = VK_NULL_HANDLE;
	std::vector<Target> targets_;

#define Q1_VK_MEMBER(f) PFN_##f f = nullptr;
	PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
	PFN_vkCreateInstance vkCreateInstance = nullptr;
	Q1_VK_INSTANCE(Q1_VK_MEMBER)
	Q1_VK_DEVICE(Q1_VK_MEMBER)
#undef Q1_VK_MEMBER
};
