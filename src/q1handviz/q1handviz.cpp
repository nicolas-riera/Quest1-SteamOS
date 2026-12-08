// q1handviz: draws Meta's tracked hands in SteamVR the way Meta's OS does (docs/hand-tracking.md, "Visualisation"):
// Meta's own hand mesh (q1handsd converts it from the system's runtime app to /run/q1track/handmesh.bin at each
// start), skinned with every finger's bones, translucent grey with a bright rim, faded toward the wrist; and, while
// the palm faces the user, the floating round button by the fingertips (Menu on the left hand, Oculus on the right),
// blue while pressed.
//
// SteamVR's compositor has no skinned hand of its own, so each hand is a stereo overlay (left half for the left eye,
// right half for the right eye) on a quad attached to the hand's tracked device and turned to face the head: each
// eye's half is the mesh projected from that eye onto the quad, so the hand has its depth, and the device's own pose
// (predicted by SteamVR) carries it between our pictures. What to draw comes from driver_quest1 (handviz_shm.h): the
// bones' skinning in the skeleton frame and the skeleton's root in the device's frame. Nothing is drawn without a
// tracked hand. Run as steamos with SteamVR running.
//
// Drawn on the GPU (2026-12-02): skinning and shading in shaders (shaders/, compiled into shaders.h), 4x MSAA,
// command buffers recorded once per picture slot; per picture the CPU only fills ~1.5 KB of uniforms and submits.
// The CPU drawing it replaced took 6-12 ms a picture and, at most 30 pictures a second, ~45 % of a core for two
// hands, and still showed the hands at ~8 pictures a second each when worn (user: "laggy, 10 fps?").
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include <openvr.h>

#include "../q1track/q1hands_shm.h"
#include "../steamvr-quest1/handviz_shm.h"
#include "shaders.h"

using namespace vr;

namespace {

double Now()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// ---- small vector math ----
struct V3
{
	float x, y, z;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 Norm(V3 a)
{
	float n = sqrtf(Dot(a, a));
	return n > 1e-9f ? a * (1 / n) : V3{0, 0, 1};
}
V3 QRot(const float *q, V3 v) // q = w x y z
{
	V3 u{q[1], q[2], q[3]};
	V3 c = Cross(u, v), cc = Cross(u, c);
	return v + (c * q[0] + cc) * 2;
}
struct Rigid // y = R x + t, R row-major
{
	float r[9];
	V3 t;
};
Rigid FromHmd(const HmdMatrix34_t &m)
{
	return {{m.m[0][0], m.m[0][1], m.m[0][2], m.m[1][0], m.m[1][1], m.m[1][2], m.m[2][0], m.m[2][1], m.m[2][2]},
	        {m.m[0][3], m.m[1][3], m.m[2][3]}};
}
V3 Rot(const Rigid &a, V3 v)
{
	return {a.r[0] * v.x + a.r[1] * v.y + a.r[2] * v.z, a.r[3] * v.x + a.r[4] * v.y + a.r[5] * v.z,
	        a.r[6] * v.x + a.r[7] * v.y + a.r[8] * v.z};
}
V3 Apply(const Rigid &a, V3 v) { return Rot(a, v) + a.t; }
Rigid Inverse(const Rigid &a)
{
	Rigid o;
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++)
			o.r[i * 3 + j] = a.r[j * 3 + i];
	o.t = Rot(o, a.t) * -1;
	return o;
}
float Smooth(float e0, float e1, float x)
{
	float t = std::min(1.0f, std::max(0.0f, (x - e0) / (e1 - e0)));
	return t * t * (3 - 2 * t);
}

// ---- Vulkan ----
#define VK_GLOBAL_FNS(X) X(vkCreateInstance)
#define VK_INSTANCE_FNS(X) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceQueueFamilyProperties) \
	X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define VK_DEVICE_FNS(X) X(vkGetDeviceQueue) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) \
	X(vkBindImageMemory) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) \
	X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkCreateFence) X(vkBeginCommandBuffer) \
	X(vkEndCommandBuffer) X(vkQueueSubmit) X(vkWaitForFences) X(vkResetFences) X(vkGetFenceStatus) \
	X(vkCreateImageView) X(vkCreateRenderPass) X(vkCreateFramebuffer) X(vkCreateShaderModule) \
	X(vkCreatePipelineLayout) X(vkCreateGraphicsPipelines) X(vkCreateDescriptorSetLayout) \
	X(vkCreateDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCmdBeginRenderPass) \
	X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) \
	X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw) \
	X(vkCmdDrawIndexed)
#define VK_DECLARE(f) PFN_##f f;
VK_GLOBAL_FNS(VK_DECLARE)
VK_INSTANCE_FNS(VK_DECLARE)
VK_DEVICE_FNS(VK_DECLARE)
PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;

#define VKOK(x) \
	do { \
		VkResult r_ = (x); \
		if (r_ != VK_SUCCESS) { \
			fprintf(stderr, "q1handviz: %s = %d\n", #x, r_); \
			exit(1); \
		} \
	} while (0)

// Per eye, in the overlay's picture (two eyes side by side). The hand covers ~400 panel pixels at arm's length.
constexpr uint32_t kEye = 384;
// sRGB: vrclient copies each picture into an R8G8B8A8_SRGB image of its own, and from an UNORM one the Adreno
// driver made that copy through a 4.5 MB allocation of its own each time, zeroed and freed again (~5 ms of the
// kernel's CPU a picture: 50 % of a core for two hands, 2026-12-02); same format, a plain copy (~19 %). The shaders
// write linear colours (common.glsl), so the bits are the same as before.
constexpr VkFormat kColor = VK_FORMAT_R8G8B8A8_SRGB, kDepth = VK_FORMAT_D16_UNORM;
constexpr int kSlots = 3; // pictures per hand: one shown, one on its way, one being drawn
constexpr float kNear = 0.02f, kFar = 3.0f;

//! the shaders' uniform block (shaders/common.glsl), std140
struct Uniforms
{
	float skin[72][4];
	float eyePos[2][4];
	float ax[4], ay[4], nz[4];
	float proj[2][4];
	float params[4];
	float button[4];
	float buttonFlags[4];
};

struct Vertex // Meta's mesh, one vertex (hand.vert's inputs)
{
	float pos[3], nrm[3], bone[4], weight[4], extra[2];
};

struct Gfx
{
	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice phys = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	uint32_t family = 0;
	VkCommandPool pool = VK_NULL_HANDLE;
	VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_4_BIT;
	VkRenderPass pass = VK_NULL_HANDLE;
	VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
	VkDescriptorPool dpool = VK_NULL_HANDLE;
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkPipeline handPipe = VK_NULL_HANDLE, buttonPipe = VK_NULL_HANDLE;
	VkImageView msView = VK_NULL_HANDLE, depthView = VK_NULL_HANDLE; // shared by every picture (one queue, in order)
};

//! One overlay picture: the image SteamVR shows, its framebuffer, uniforms, its recorded commands and fence. Handed
//! to SteamVR only once its fence has signalled, on a later pass (waiting at once: ~25 ms behind vrcompositor's GPU
//! work, 2026-12-02).
struct Slot
{
	VkImage image = VK_NULL_HANDLE;
	VkFramebuffer fb = VK_NULL_HANDLE;
	VkBuffer ubo = VK_NULL_HANDLE;
	Uniforms *uni = nullptr;
	VkDescriptorSet ds = VK_NULL_HANDLE;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	bool pending = false;     // submitted, not handed to SteamVR yet
	HmdMatrix34_t place = {}; // where the picture belongs (device-relative) and its width
	float width = 0;
};

std::vector<std::string> Split(const std::string &s)
{
	std::vector<std::string> v;
	std::istringstream in(s);
	for (std::string w; in >> w;)
		v.push_back(w);
	return v;
}

uint32_t MemType(VkPhysicalDevice phys, uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags orWant = 0)
{
	VkPhysicalDeviceMemoryProperties p;
	vkGetPhysicalDeviceMemoryProperties(phys, &p);
	for (VkMemoryPropertyFlags w : {want, orWant})
		for (uint32_t i = 0; w && i < p.memoryTypeCount; i++)
			if ((bits & 1u << i) && (p.memoryTypes[i].propertyFlags & w) == w)
				return i;
	fprintf(stderr, "q1handviz: no Vulkan memory type\n");
	exit(1);
}

VkDeviceMemory Alloc(const Gfx &g, VkMemoryRequirements mr, VkMemoryPropertyFlags want, VkMemoryPropertyFlags orWant = 0)
{
	VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = MemType(g.phys, mr.memoryTypeBits, want, orWant);
	VkDeviceMemory m;
	VKOK(vkAllocateMemory(g.device, &mai, nullptr, &m));
	return m;
}

//! a host-visible buffer, mapped
VkBuffer HostBuffer(const Gfx &g, VkDeviceSize size, VkBufferUsageFlags usage, void **map)
{
	VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	bi.size = size;
	bi.usage = usage;
	VkBuffer b;
	VKOK(vkCreateBuffer(g.device, &bi, nullptr, &b));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(g.device, b, &mr);
	VkDeviceMemory m = Alloc(g, mr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	VKOK(vkBindBufferMemory(g.device, b, m, 0));
	VKOK(vkMapMemory(g.device, m, 0, VK_WHOLE_SIZE, 0, map));
	return b;
}

VkImageView Image(const Gfx &g, VkFormat format, VkSampleCountFlagBits samples, VkImageUsageFlags usage,
                  VkImageAspectFlags aspect, VkImage *out)
{
	VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	ii.imageType = VK_IMAGE_TYPE_2D;
	ii.format = format;
	ii.extent = {kEye * 2, kEye, 1};
	ii.mipLevels = 1;
	ii.arrayLayers = 1;
	ii.samples = samples;
	ii.tiling = VK_IMAGE_TILING_OPTIMAL;
	ii.usage = usage;
	ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	VkImage img;
	VKOK(vkCreateImage(g.device, &ii, nullptr, &img));
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(g.device, img, &mr);
	const bool transient = usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
	VkDeviceMemory m = Alloc(g, mr, transient ? VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
	                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	VKOK(vkBindImageMemory(g.device, img, m, 0));
	VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	vi.image = img;
	vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
	vi.format = format;
	vi.subresourceRange = {aspect, 0, 1, 0, 1};
	VkImageView v;
	VKOK(vkCreateImageView(g.device, &vi, nullptr, &v));
	if (out)
		*out = img;
	return v;
}

VkShaderModule Shader(const Gfx &g, const uint32_t *code, size_t bytes)
{
	VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	ci.codeSize = bytes;
	ci.pCode = code;
	VkShaderModule m;
	VKOK(vkCreateShaderModule(g.device, &ci, nullptr, &m));
	return m;
}

VkPipeline Pipeline(const Gfx &g, bool hand)
{
	VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
	                                         {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
	st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	st[0].module = hand ? Shader(g, kHandVert, sizeof(kHandVert)) : Shader(g, kButtonVert, sizeof(kButtonVert));
	st[0].pName = "main";
	st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	st[1].module = hand ? Shader(g, kHandFrag, sizeof(kHandFrag)) : Shader(g, kButtonFrag, sizeof(kButtonFrag));
	st[1].pName = "main";
	VkVertexInputBindingDescription vb{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
	VkVertexInputAttributeDescription va[5] = {
	    {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, pos)},
	    {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, nrm)},
	    {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, bone)},
	    {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, weight)},
	    {4, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, extra)}};
	VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	if (hand) {
		vi.vertexBindingDescriptionCount = 1;
		vi.pVertexBindingDescriptions = &vb;
		vi.vertexAttributeDescriptionCount = 5;
		vi.pVertexAttributeDescriptions = va;
	}
	VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	ia.topology = hand ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
	VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	vp.viewportCount = vp.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE; // a closed mesh: the depth test keeps the nearest surface
	rs.lineWidth = 1;
	VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	ms.rasterizationSamples = g.samples;
	VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	ds.depthTestEnable = ds.depthWriteEnable = hand;
	ds.depthCompareOp = VK_COMPARE_OP_LESS;
	VkPipelineColorBlendAttachmentState ba{};
	ba.colorWriteMask = 0xf;
	// The button replaces the hand's pixels under it, no blending: the disc is translucent (the world shows through
	// it) but the hand does not (worn, 2026-12-04: blended over the dark hand, the translucent disc and its ring looked
	// drawn behind the hand). Its edge is the disc's, per pixel.
	VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	cb.attachmentCount = 1;
	cb.pAttachments = &ba;
	VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
	dy.dynamicStateCount = 2;
	dy.pDynamicStates = dyn;
	VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
	pi.stageCount = 2;
	pi.pStages = st;
	pi.pVertexInputState = &vi;
	pi.pInputAssemblyState = &ia;
	pi.pViewportState = &vp;
	pi.pRasterizationState = &rs;
	pi.pMultisampleState = &ms;
	pi.pDepthStencilState = &ds;
	pi.pColorBlendState = &cb;
	pi.pDynamicState = &dy;
	pi.layout = g.layout;
	pi.renderPass = g.pass;
	VkPipeline p;
	VKOK(vkCreateGraphicsPipelines(g.device, VK_NULL_HANDLE, 1, &pi, nullptr, &p));
	return p;
}

void GfxInit(Gfx &g)
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!lib || !(vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr"))) {
		fprintf(stderr, "q1handviz: no libvulkan.so.1\n");
		exit(1);
	}
#define VK_LOAD_GLOBAL(f) f = (PFN_##f)vkGetInstanceProcAddr(VK_NULL_HANDLE, #f);
	VK_GLOBAL_FNS(VK_LOAD_GLOBAL)
	char buf[4096];
	VRCompositor()->GetVulkanInstanceExtensionsRequired(buf, sizeof(buf));
	std::vector<std::string> iext = Split(buf);
	std::vector<const char *> ip;
	for (auto &e : iext)
		ip.push_back(e.c_str());
	VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.pApplicationName = "q1handviz";
	app.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	ici.pApplicationInfo = &app;
	ici.enabledExtensionCount = ip.size();
	ici.ppEnabledExtensionNames = ip.data();
	VKOK(vkCreateInstance(&ici, nullptr, &g.instance));
#define VK_LOAD_INSTANCE(f) f = (PFN_##f)vkGetInstanceProcAddr(g.instance, #f);
	VK_INSTANCE_FNS(VK_LOAD_INSTANCE)
	uint64_t out = 0;
	VRSystem()->GetOutputDevice(&out, TextureType_Vulkan, g.instance);
	g.phys = (VkPhysicalDevice)out;
	if (!g.phys) {
		uint32_t n = 1;
		VKOK(vkEnumeratePhysicalDevices(g.instance, &n, &g.phys));
	}
	uint32_t nq = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &nq, nullptr);
	std::vector<VkQueueFamilyProperties> qf(nq);
	vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &nq, qf.data());
	for (g.family = 0; g.family < nq; g.family++)
		if (qf[g.family].queueFlags & VK_QUEUE_GRAPHICS_BIT)
			break;
	VRCompositor()->GetVulkanDeviceExtensionsRequired(g.phys, buf, sizeof(buf));
	std::vector<std::string> dext = Split(buf);
	std::vector<const char *> dp;
	for (auto &e : dext)
		dp.push_back(e.c_str());
	float prio = 0.5f;
	VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	qci.queueFamilyIndex = g.family;
	qci.queueCount = 1;
	qci.pQueuePriorities = &prio;
	VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	dci.queueCreateInfoCount = 1;
	dci.pQueueCreateInfos = &qci;
	dci.enabledExtensionCount = dp.size();
	dci.ppEnabledExtensionNames = dp.data();
	VKOK(vkCreateDevice(g.phys, &dci, nullptr, &g.device));
#define VK_LOAD_DEVICE(f) f = (PFN_##f)vkGetDeviceProcAddr(g.device, #f);
	VK_DEVICE_FNS(VK_LOAD_DEVICE)
	vkGetDeviceQueue(g.device, g.family, 0, &g.queue);
	VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	pci.queueFamilyIndex = g.family;
	VKOK(vkCreateCommandPool(g.device, &pci, nullptr, &g.pool));

	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(g.phys, &props);
	if (!(props.limits.framebufferColorSampleCounts & props.limits.framebufferDepthSampleCounts & VK_SAMPLE_COUNT_4_BIT))
		g.samples = VK_SAMPLE_COUNT_1_BIT;
	const bool msaa = g.samples != VK_SAMPLE_COUNT_1_BIT;

	// the render pass: (multisampled colour, depth) -> the picture, left for SteamVR in TRANSFER_SRC_OPTIMAL as
	// OpenVR expects of submitted Vulkan textures. The multisampled attachments are shared by every picture: one
	// queue, and the dependency from the previous pass covers their reuse.
	VkAttachmentDescription at[3] = {};
	at[0].format = kColor;
	at[0].samples = g.samples;
	at[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	at[0].storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
	at[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	at[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	at[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	at[0].finalLayout = msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	at[1] = at[0];
	at[1].format = kDepth;
	at[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	at[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	at[2] = at[0];
	at[2].samples = VK_SAMPLE_COUNT_1_BIT;
	at[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
	at[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	at[2].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
	    depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}, resolveRef{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	VkSubpassDescription sp{};
	sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
	sp.colorAttachmentCount = 1;
	sp.pColorAttachments = &colorRef;
	sp.pResolveAttachments = msaa ? &resolveRef : nullptr;
	sp.pDepthStencilAttachment = &depthRef;
	VkSubpassDependency dep[2] = {};
	dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
	dep[0].dstSubpass = 0;
	dep[0].srcStageMask = dep[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
	                                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
	                                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	dep[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	dep[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
	                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	dep[1].srcSubpass = 0;
	dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
	dep[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	dep[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	dep[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	dep[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
	rp.attachmentCount = msaa ? 3 : 2;
	rp.pAttachments = at;
	rp.subpassCount = 1;
	rp.pSubpasses = &sp;
	rp.dependencyCount = 2;
	rp.pDependencies = dep;
	VKOK(vkCreateRenderPass(g.device, &rp, nullptr, &g.pass));

	if (msaa)
		g.msView = Image(g, kColor, g.samples, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
		                 VK_IMAGE_ASPECT_COLOR_BIT, nullptr);
	g.depthView = Image(g, kDepth, g.samples,
	                    VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
	                    VK_IMAGE_ASPECT_DEPTH_BIT, nullptr);

	VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
	                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	dl.bindingCount = 1;
	dl.pBindings = &b;
	VKOK(vkCreateDescriptorSetLayout(g.device, &dl, nullptr, &g.dsl));
	VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 * kSlots};
	VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	dpi.maxSets = 2 * kSlots;
	dpi.poolSizeCount = 1;
	dpi.pPoolSizes = &ps;
	VKOK(vkCreateDescriptorPool(g.device, &dpi, nullptr, &g.dpool));
	VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(int32_t)};
	VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	pl.setLayoutCount = 1;
	pl.pSetLayouts = &g.dsl;
	pl.pushConstantRangeCount = 1;
	pl.pPushConstantRanges = &pr;
	VKOK(vkCreatePipelineLayout(g.device, &pl, nullptr, &g.layout));
	g.handPipe = Pipeline(g, true);
	g.buttonPipe = Pipeline(g, false);
}

// ---- Meta's hand mesh, on the GPU ----
struct HandMesh
{
	VkBuffer vb = VK_NULL_HANDLE, ib = VK_NULL_HANDLE;
	uint32_t indices = 0;
};

bool LoadMeshes(const Gfx &g, HandMesh m[2])
{
	int fd = open(Q1HANDS_MESH_PATH, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	std::vector<uint8_t> buf(sizeof(q1hands_mesh_file));
	bool ok = read(fd, buf.data(), buf.size()) == (ssize_t)buf.size();
	close(fd);
	const q1hands_mesh_file *f = (const q1hands_mesh_file *)buf.data();
	if (!ok || f->magic != Q1HANDS_MESH_MAGIC || f->version != 1)
		return false;
	for (int h = 0; h < 2; h++) {
		const q1hands_mesh_hand &s = f->hand[h];
		if (!s.nv || s.nv > Q1HANDS_MESH_MAX_V || !s.ni || s.ni > Q1HANDS_MESH_MAX_I)
			return false;
	}
	for (int h = 0; h < 2; h++) {
		const q1hands_mesh_hand &s = f->hand[h];
		void *map;
		m[h].vb = HostBuffer(g, sizeof(Vertex) * s.nv, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &map);
		Vertex *v = (Vertex *)map;
		for (uint32_t i = 0; i < s.nv; i++) {
			Vertex &o = v[i];
			memcpy(o.pos, s.pos[i], sizeof(o.pos));
			memcpy(o.nrm, s.nrm[i], sizeof(o.nrm));
			float glow = 0;
			for (int k = 0; k < 4; k++) {
				int b = s.bone[i][k];
				o.bone[k] = (float)b;
				o.weight[k] = s.weight[i][k];
				if (b == 5 || b == 19 || b == 8 || b == 20) // thumb and index distal bones and their tips
					glow += s.weight[i][k];
			}
			// the bind pose runs along +X from the wrist (left hand; the right one is mirrored through the origin):
			// faded out toward the forearm's cut, as Meta's hands
			float along = h ? -s.pos[i][0] : s.pos[i][0];
			o.extra[0] = Smooth(-0.018f, 0.025f, along);
			o.extra[1] = glow;
		}
		m[h].ib = HostBuffer(g, sizeof(int16_t) * s.ni, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &map);
		memcpy(map, s.idx, sizeof(int16_t) * s.ni);
		m[h].indices = s.ni;
	}
	return true;
}

//! a picture slot for hand mesh `hm`: its image, framebuffer, uniforms and its commands, recorded once
void SlotInit(Gfx &g, Slot &s, const HandMesh &hm)
{
	VkImageView view = Image(g, kColor, VK_SAMPLE_COUNT_1_BIT,
	                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
	                         VK_IMAGE_ASPECT_COLOR_BIT, &s.image);
	const bool msaa = g.samples != VK_SAMPLE_COUNT_1_BIT;
	VkImageView views[3] = {msaa ? g.msView : view, g.depthView, view};
	VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
	fi.renderPass = g.pass;
	fi.attachmentCount = msaa ? 3 : 2;
	fi.pAttachments = views;
	fi.width = kEye * 2;
	fi.height = kEye;
	fi.layers = 1;
	VKOK(vkCreateFramebuffer(g.device, &fi, nullptr, &s.fb));
	void *map;
	s.ubo = HostBuffer(g, sizeof(Uniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &map);
	s.uni = (Uniforms *)map;
	memset(s.uni, 0, sizeof(Uniforms));
	VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	da.descriptorPool = g.dpool;
	da.descriptorSetCount = 1;
	da.pSetLayouts = &g.dsl;
	VKOK(vkAllocateDescriptorSets(g.device, &da, &s.ds));
	VkDescriptorBufferInfo bi{s.ubo, 0, sizeof(Uniforms)};
	VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
	w.dstSet = s.ds;
	w.descriptorCount = 1;
	w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
	w.pBufferInfo = &bi;
	vkUpdateDescriptorSets(g.device, 1, &w, 0, nullptr);
	VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
	VKOK(vkCreateFence(g.device, &fci, nullptr, &s.fence));

	VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	cai.commandPool = g.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VKOK(vkAllocateCommandBuffers(g.device, &cai, &s.cmd));
	VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	VKOK(vkBeginCommandBuffer(s.cmd, &cbi));
	// empty pixels carry the rim's colour, transparent, so that the compositor's filtering adds no dark fringe
	VkClearValue clear[3];
	auto lin = [](float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); };
	clear[0].color = {{lin(235 / 255.0f), lin(235 / 255.0f), lin(240 / 255.0f), 0.0f}};
	clear[1].depthStencil = {1.0f, 0};
	clear[2] = clear[0];
	VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
	rb.renderPass = g.pass;
	rb.framebuffer = s.fb;
	rb.renderArea.extent = {kEye * 2, kEye};
	rb.clearValueCount = msaa ? 3 : 2;
	rb.pClearValues = clear;
	vkCmdBeginRenderPass(s.cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindDescriptorSets(s.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &s.ds, 0, nullptr);
	for (int pass = 0; pass < 2; pass++) { // the hand, then the button over it
		vkCmdBindPipeline(s.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass ? g.buttonPipe : g.handPipe);
		if (!pass) {
			VkDeviceSize off = 0;
			vkCmdBindVertexBuffers(s.cmd, 0, 1, &hm.vb, &off);
			vkCmdBindIndexBuffer(s.cmd, hm.ib, 0, VK_INDEX_TYPE_UINT16);
		}
		for (int32_t e = 0; e < 2; e++) {
			VkViewport vp{(float)(e * kEye), 0, (float)kEye, (float)kEye, 0, 1};
			VkRect2D sc{{(int32_t)(e * kEye), 0}, {kEye, kEye}};
			vkCmdSetViewport(s.cmd, 0, 1, &vp);
			vkCmdSetScissor(s.cmd, 0, 1, &sc);
			vkCmdPushConstants(s.cmd, g.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(e), &e);
			if (pass)
				vkCmdDraw(s.cmd, 4, 1, 0, 0);
			else
				vkCmdDrawIndexed(s.cmd, hm.indices, 1, 0, 0, 0);
		}
	}
	vkCmdEndRenderPass(s.cmd);
	VKOK(vkEndCommandBuffer(s.cmd));
}

Texture_t AsTexture(const Gfx &g, const Slot &s, VRVulkanTextureData_t &vk)
{
	vk = {};
	vk.m_nImage = (uint64_t)s.image;
	vk.m_pDevice = g.device;
	vk.m_pPhysicalDevice = g.phys;
	vk.m_pInstance = g.instance;
	vk.m_pQueue = g.queue;
	vk.m_nQueueFamilyIndex = g.family;
	vk.m_nWidth = kEye * 2;
	vk.m_nHeight = kEye;
	vk.m_nFormat = kColor;
	vk.m_nSampleCount = 1;
	return {&vk, TextureType_Vulkan, ColorSpace_Gamma};
}

void Set4(float *d, V3 v, float w = 0) { d[0] = v.x, d[1] = v.y, d[2] = v.z, d[3] = w; }

struct HandOv
{
	VROverlayHandle_t ov = k_ulOverlayHandleInvalid;
	Slot slot[kSlots];
	int showing = -1; // the slot SteamVR has now
	bool shown = false;
	double lastDraw = 0;
	uint32_t lastSample = 0;
	// what the last picture was drawn from (pictures of a still hand are not made again)
	V3 drawnJoint[24] = {}, drawnEye[2] = {};
	uint32_t drawnFlags = 0;
	bool drawnValid = false;
	TrackedDeviceIndex_t dev = k_unTrackedDeviceIndexInvalid;
	double devAsked = -10;
};

} // namespace

int main()
{
	// One VR_Init per process, once SteamVR had time to come up (as q1-perfhud); on failure the process ends and systemd
	// starts it again. Connected first, this tool created its overlays before the keep-alive vrcmd and became the client
	// that starts vrcompositor, whose thread in vrserver then spins (docs/performance.md, 2026-11-20).
	sleep(10);
	EVRInitError err = VRInitError_None;
	VR_Init(&err, VRApplication_Background);
	if (err != VRInitError_None) {
		fprintf(stderr, "q1handviz: VR_Init: %s\n", VR_GetVRInitErrorAsEnglishDescription(err));
		return 1;
	}
	Gfx g;
	GfxInit(g);
	HandMesh mesh[2];
	while (!LoadMeshes(g, mesh)) // q1handsd writes it at its start
		sleep(5);
	fprintf(stderr, "q1handviz: Meta's hand mesh: %u triangles a hand, drawn on the GPU (%dx MSAA)\n",
	        mesh[0].indices / 3, (int)g.samples);
	HandOv ov[2];
	for (int h = 0; h < 2; h++) {
		char name[48];
		snprintf(name, sizeof(name), "quest1.handviz.hand.%d", h);
		VROverlay()->CreateOverlay(name, h ? "Right hand" : "Left hand", &ov[h].ov);
		VROverlay()->SetOverlayFlag(ov[h].ov, VROverlayFlags_SideBySide_Parallel, true);
		VROverlay()->SetOverlayFlag(ov[h].ov, VROverlayFlags_SortWithNonSceneOverlays, true);
		VROverlay()->SetOverlaySortOrder(ov[h].ov, 80);
		for (Slot &s : ov[h].slot)
			SlotInit(g, s, mesh[h]);
	}
	q1handviz_shm *m = nullptr;
	bool idle = true;
	// The hands are drawn when SteamVR draws controllers (its dashboard, its own home scene, below),
	// as Meta's OS draws them only where a controller would be; in an application only the floating button shows,
	// while the palm faces the user (user, 2026-12-04: the hands showed all the time)
	bool drawingCtrls = true;
	double ctrlsAsked = 0;
	double lastLog = 0, cpuMs = 0;
	int draws = 0;
	for (;;) {
		usleep(idle ? 250000 : 1000000 / 120); // hand samples come ~30 a second
		VREvent_t ev;
		while (VRSystem()->PollNextEvent(&ev, sizeof(ev)))
			if (ev.eventType == VREvent_Quit) {
				VRSystem()->AcknowledgeQuit_Exiting();
				VR_Shutdown();
				return 0;
			}
		if (!m) {
			int fd = open(Q1HANDVIZ_PATH, O_RDONLY | O_CLOEXEC);
			struct stat st;
			if (fd >= 0 && fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(q1handviz_shm)) {
				void *p = mmap(nullptr, sizeof(q1handviz_shm), PROT_READ, MAP_SHARED, fd, 0);
				m = p == MAP_FAILED ? nullptr : (q1handviz_shm *)p;
			}
			if (fd >= 0)
				close(fd);
			if (!m)
				continue;
		}
		const double now = Now();
		if (now - ctrlsAsked > 0.2) {
			ctrlsAsked = now;
			// SteamVR draws the controllers in its own home (Aurora: vrcompositor's environment, no scene application)
			// and over an application while its dashboard is up; an application draws its own (user, 2026-12-04: the
			// hands showed only with the dashboard: IsSteamVRDrawingControllers is false in Aurora with the dashboard
			// closed)
			const bool d =
			    VRSystem()->IsSteamVRDrawingControllers() || VRCompositor()->GetCurrentSceneFocusProcess() == 0;
			if (d != drawingCtrls)
				fprintf(stderr, "q1handviz: SteamVR %s controllers: hands %s\n", d ? "draws" : "does not draw",
				        d ? "shown" : "hidden (the button only)");
			drawingCtrls = d;
		}
		const bool fresh = now - m->updateNs * 1e-9 < 0.5 && m->magic == Q1HANDVIZ_MAGIC;
		idle = !fresh || (!m->hand[0].tracked && !m->hand[1].tracked);
		TrackedDevicePose_t poses[k_unMaxTrackedDeviceCount];
		bool havePoses = false;
		for (int h = 0; h < 2; h++) {
			HandOv &o = ov[h];
			for (int i = 0; i < kSlots; i++) { // a picture the GPU has finished goes to SteamVR, with where it belongs
				Slot &t = o.slot[i];
				if (t.pending && vkGetFenceStatus(g.device, t.fence) == VK_SUCCESS) {
					t.pending = false;
					VRVulkanTextureData_t vk;
					Texture_t texture = AsTexture(g, t, vk);
					VROverlay()->SetOverlayTexture(o.ov, &texture);
					VROverlay()->SetOverlayWidthInMeters(o.ov, t.width);
					VROverlay()->SetOverlayTransformTrackedDeviceRelative(o.ov, o.dev, &t.place);
					o.showing = i;
					if (!o.shown) {
						VROverlay()->ShowOverlay(o.ov);
						o.shown = true;
					}
				}
			}
			q1handviz_hand c;
			bool copied = false;
			for (int tries = 0; tries < 5 && !copied; tries++) {
				uint32_t seq = m->seq;
				__atomic_thread_fence(__ATOMIC_ACQUIRE);
				memcpy(&c, (const void *)&m->hand[h], sizeof(c));
				__atomic_thread_fence(__ATOMIC_ACQUIRE);
				copied = !(seq & 1) && seq == m->seq;
			}
			bool on = fresh && copied && c.tracked && (drawingCtrls || c.palmFacing);
			if (on && (now - o.devAsked > 1.0 || o.dev == k_unTrackedDeviceIndexInvalid)) {
				o.devAsked = now;
				o.dev = VRSystem()->GetTrackedDeviceIndexForControllerRole(h ? TrackedControllerRole_RightHand
				                                                             : TrackedControllerRole_LeftHand);
			}
			on = on && o.dev != k_unTrackedDeviceIndexInvalid;
			if (on && !havePoses) {
				VRSystem()->GetDeviceToAbsoluteTrackingPose(TrackingUniverseStanding, 0, poses, k_unMaxTrackedDeviceCount);
				havePoses = true;
			}
			on = on && poses[k_unTrackedDeviceIndex_Hmd].bPoseIsValid && poses[o.dev].bPoseIsValid;
			if (!on) {
				if (o.shown)
					VROverlay()->HideOverlay(o.ov);
				o.shown = false;
				o.drawnValid = false;
				continue;
			}
			// a picture when the hand or the eyes' positions (checked every 50 ms) change it; the device's pose
			// (SteamVR's, predicted) carries the overlay in between. Since 2026-12-08 the driver draws the hand between
			// two samples and publishes it at each of its updates (`sample` changes each time): at most one picture per
			// display frame, the tests below skip a hand that holds still. With a picture per sample (20-30 a second)
			// the fingers moved in steps, and each new sample's grip offset reached the device's pose a frame or two
			// before the picture made with it (worn: "the fingers are not fluid", "the hands shake").
			if (now - o.lastDraw < 1.0 / 80)
				continue;
			if (c.sample == o.lastSample && now - o.lastDraw < 0.05)
				continue;
			o.lastSample = c.sample;
			o.lastDraw = now;
			const double t0 = Now();
			// the eyes, in the device's frame
			const Rigid head = FromHmd(poses[k_unTrackedDeviceIndex_Hmd].mDeviceToAbsoluteTracking);
			const Rigid devInv = Inverse(FromHmd(poses[o.dev].mDeviceToAbsoluteTracking));
			V3 eye[2];
			for (int e = 0; e < 2; e++) {
				Rigid eh = FromHmd(VRSystem()->GetEyeToHeadTransform(e ? Eye_Right : Eye_Left));
				eye[e] = Apply(devInv, Apply(head, eh.t));
			}
			const V3 up = Norm(Rot(devInv, {0, 1, 0}));
			const V3 root{c.rootPos[0], c.rootPos[1], c.rootPos[2]};
			// the joints in the device frame bound the mesh (its flesh: 2.2 cm around them)
			V3 joint[24], lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
			float moved = 0; // the most a joint moved in the device frame since the last picture, squared
			for (int j = 0; j < 24; j++) {
				joint[j] = QRot(c.rootRot, {c.joints[j][0], c.joints[j][1], c.joints[j][2]}) + root;
				lo = {std::min(lo.x, joint[j].x), std::min(lo.y, joint[j].y), std::min(lo.z, joint[j].z)};
				hi = {std::max(hi.x, joint[j].x), std::max(hi.y, joint[j].y), std::max(hi.z, joint[j].z)};
				V3 dj = joint[j] - o.drawnJoint[j];
				moved = std::max(moved, Dot(dj, dj));
			}
			// Each picture costs mostly SteamVR's side (vrclient's copy and messages to vrcompositor, ~1 ms of CPU):
			// a hand that holds still is not drawn again. Under 1.5 mm for the joints and 4 mm for the eyes
			// (relative to the hand: what the picture's parallax depends on), the difference is under a pixel.
			const uint32_t flags =
			    (c.palmFacing ? 1 : 0) | (c.buttonDown ? 2 : 0) | (c.pinch ? 4 : 0) | (drawingCtrls ? 8 : 0);
			V3 de0 = eye[0] - o.drawnEye[0], de1 = eye[1] - o.drawnEye[1];
			if (o.drawnValid && flags == o.drawnFlags && moved < 0.0015f * 0.0015f &&
			    std::max(Dot(de0, de0), Dot(de1, de1)) < 0.004f * 0.004f)
				continue;
			int free = -1;
			for (int i = 0; i < kSlots && free < 0; i++)
				if (i != o.showing && !o.slot[i].pending)
					free = i;
			if (free < 0) {
				o.lastSample = 0; // the GPU is behind: again on the next pass
				continue;
			}
			Slot &s = o.slot[free];
			memcpy(o.drawnJoint, joint, sizeof(joint));
			o.drawnEye[0] = eye[0], o.drawnEye[1] = eye[1];
			o.drawnFlags = flags;
			o.drawnValid = true;
			const float kFlesh = 0.022f;
			V3 btn = QRot(c.rootRot, {c.button[0], c.button[1], c.button[2]}) + root;
			{ // 1.5 cm more toward the eyes, so that its depth is in front of the fingers around it too
				const V3 toEyes = Norm((eye[0] + eye[1]) * 0.5f - btn);
				btn = btn + toEyes * 0.015f;
			}
			const float btnR = c.palmFacing ? 0.0095f * (c.buttonDown ? 0.9f : 1.0f) : 0.0f;
			// the quad: through the hand's middle, facing the point between the eyes, fitted to both eyes' views
			V3 C = (lo + hi) * 0.5f;
			const V3 mid = (eye[0] + eye[1]) * 0.5f;
			const V3 n = Norm(mid - C);
			V3 ax = Cross(up, n);
			ax = Dot(ax, ax) < 1e-6f ? V3{1, 0, 0} : Norm(ax);
			const V3 ay = Cross(n, ax);
			float umin = 1e9f, umax = -1e9f, wmin = 1e9f, wmax = -1e9f;
			auto fit = [&](V3 e, V3 v, float r) {
				V3 d = v - e;
				float den = Dot(n, d);
				if (den > -1e-3f)
					return;
				float t = Dot(n, C - e) / den;
				V3 q = e + d * t - C;
				float u = Dot(q, ax), w = Dot(q, ay), rr = r * t * 1.15f;
				umin = std::min(umin, u - rr), umax = std::max(umax, u + rr), wmin = std::min(wmin, w - rr),
				wmax = std::max(wmax, w + rr);
			};
			for (int e = 0; e < 2; e++) {
				for (const V3 &j : joint)
					if (drawingCtrls)
						fit(eye[e], j, kFlesh);
				if (btnR > 0)
					fit(eye[e], btn, btnR);
			}
			if (umin > umax) {
				if (o.shown)
					VROverlay()->HideOverlay(o.ov);
				o.shown = false;
				o.drawnValid = false;
				continue;
			}
			C = C + ax * ((umin + umax) * 0.5f) + ay * ((wmin + wmax) * 0.5f); // same plane, centred
			const float half = std::min(0.3f, std::max(std::max(umax - umin, wmax - wmin) * 0.5f, 0.04f));

			// the uniforms: skinning folded with the root into the device frame, the eyes, the quad
			Uniforms &U = *s.uni;
			float R[9];
			{
				const float *q = c.rootRot; // w x y z
				V3 cx = QRot(q, {1, 0, 0}), cy = QRot(q, {0, 1, 0}), cz = QRot(q, {0, 0, 1});
				float r[9] = {cx.x, cy.x, cz.x, cx.y, cy.y, cz.y, cx.z, cy.z, cz.z};
				memcpy(R, r, sizeof(R));
			}
			const float rp[3] = {root.x, root.y, root.z};
			for (int j = 0; j < 24; j++) {
				const float *S = c.skin[j];
				for (int i = 0; i < 3; i++) {
					float *row = U.skin[j * 3 + i];
					for (int k = 0; k < 4; k++)
						row[k] = R[i * 3] * S[k] + R[i * 3 + 1] * S[4 + k] + R[i * 3 + 2] * S[8 + k];
					row[3] += rp[i];
				}
			}
			for (int e = 0; e < 2; e++) {
				Set4(U.eyePos[e], eye[e]);
				U.proj[e][0] = Dot(eye[e] - C, n);
				U.proj[e][1] = Dot(C - eye[e], ax);
				U.proj[e][2] = Dot(C - eye[e], ay);
				U.proj[e][3] = half;
			}
			Set4(U.ax, ax);
			Set4(U.ay, ay);
			Set4(U.nz, n);
			U.params[0] = c.pinch ? 1.0f : 0.0f;
			U.params[1] = kNear;
			U.params[2] = kFar;
			U.params[3] = drawingCtrls ? 1.0f : 0.0f;
			Set4(U.button, btn, btnR);
			U.buttonFlags[0] = h == 1 ? 1.0f : 0.0f;
			U.buttonFlags[1] = c.buttonDown ? 1.0f : 0.0f;
			s.place = {{{ax.x, ay.x, n.x, C.x}, {ax.y, ay.y, n.y, C.y}, {ax.z, ay.z, n.z, C.z}}};
			s.width = 2 * half;
			VKOK(vkResetFences(g.device, 1, &s.fence));
			VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
			si.commandBufferCount = 1;
			si.pCommandBuffers = &s.cmd;
			VKOK(vkQueueSubmit(g.queue, 1, &si, s.fence));
			s.pending = true;
			cpuMs += (Now() - t0) * 1e3;
			draws++;
		}
		if (draws && now - lastLog > 30) {
			fprintf(stderr, "q1handviz: %d hand pictures in %.0f s, %.3f ms of CPU each\n", draws, now - lastLog,
			        cpuMs / draws);
			lastLog = now, cpuMs = 0, draws = 0;
		}
	}
}
