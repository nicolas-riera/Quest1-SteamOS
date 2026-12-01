// q1handviz: draws Meta's tracked hands in SteamVR the way Meta's OS does (docs/hand-tracking.md, "Visualisation"):
// Meta's own hand mesh (q1handsd converts it from the system's runtime app to /run/q1track/handmesh.bin at each
// start), skinned with every finger's bones, translucent grey with a bright rim, faded toward the wrist; and, while
// the palm faces the user, the floating round button beside the hand (Menu on the left hand, Oculus on the right),
// filled while pinched.
//
// SteamVR's compositor has no skinned hand of its own, so each hand is a stereo overlay (left half for the left eye,
// right half for the right eye) on a quad attached to the hand's tracked device and turned to face the head: each
// eye's half is the mesh projected from that eye onto the quad, so the hand has its depth, and the device's own pose
// (predicted by SteamVR) carries it between our frames. Drawn on the CPU (~2300 triangles a hand, 2x supersampled),
// uploaded through Vulkan (SetOverlayTexture; SetOverlayRaw leaks on this stack). What to draw comes from
// driver_quest1 (handviz_shm.h): the bones' skinning in the skeleton frame and the skeleton's root in the device's
// frame. Nothing is drawn without a tracked hand. Run as steamos with SteamVR running.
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
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include <openvr.h>

#include "../q1track/q1hands_shm.h"
#include "../steamvr-quest1/handviz_shm.h"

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

// ---- Vulkan: one device, a staging buffer, images refreshed from CPU pixels (as src/q1desktop/q1overlay.h) ----
#define VK_GLOBAL_FNS(X) X(vkCreateInstance)
#define VK_INSTANCE_FNS(X) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceQueueFamilyProperties) \
	X(vkGetPhysicalDeviceMemoryProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)
#define VK_DEVICE_FNS(X) X(vkGetDeviceQueue) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) \
	X(vkBindImageMemory) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) \
	X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkCreateFence) X(vkBeginCommandBuffer) \
	X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkEndCommandBuffer) X(vkQueueSubmit) X(vkWaitForFences) \
	X(vkResetFences) X(vkGetFenceStatus) X(vkResetCommandBuffer)
#define VK_DECLARE(f) PFN_##f f;
VK_GLOBAL_FNS(VK_DECLARE)
VK_INSTANCE_FNS(VK_DECLARE)
VK_DEVICE_FNS(VK_DECLARE)
PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;

struct Gfx
{
	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice phys = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	uint32_t family = 0;
	VkCommandPool pool = VK_NULL_HANDLE;
};

//! One overlay picture: the image, its own staging buffer, command buffer and fence. The copy is submitted and the
//! picture handed to SteamVR only once its fence has signalled, on a later pass: waiting for it at once cost ~25 ms
//! a picture behind vrcompositor's GPU work (33 ms a hand picture in all, 2026-12-02).
struct Tex
{
	VkImage image = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkBuffer staging = VK_NULL_HANDLE;
	VkDeviceMemory stagingMem = VK_NULL_HANDLE;
	uint8_t *stagingMap = nullptr;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	uint32_t w = 0, h = 0;
	bool first = true;
	bool pending = false;    // submitted, not handed to SteamVR yet
	HmdMatrix34_t place = {}; // where the picture belongs (device-relative) and its width
	float width = 0;
};

#define VKOK(x) \
	do { \
		VkResult r_ = (x); \
		if (r_ != VK_SUCCESS) { \
			fprintf(stderr, "q1handviz: %s = %d\n", #x, r_); \
			exit(1); \
		} \
	} while (0)

std::vector<std::string> Split(const std::string &s)
{
	std::vector<std::string> v;
	std::istringstream in(s);
	for (std::string w; in >> w;)
		v.push_back(w);
	return v;
}

uint32_t MemType(VkPhysicalDevice phys, uint32_t bits, VkMemoryPropertyFlags want)
{
	VkPhysicalDeviceMemoryProperties p;
	vkGetPhysicalDeviceMemoryProperties(phys, &p);
	for (uint32_t i = 0; i < p.memoryTypeCount; i++)
		if ((bits & 1u << i) && (p.memoryTypes[i].propertyFlags & want) == want)
			return i;
	fprintf(stderr, "q1handviz: no Vulkan memory type\n");
	exit(1);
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
	pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	pci.queueFamilyIndex = g.family;
	VKOK(vkCreateCommandPool(g.device, &pci, nullptr, &g.pool));
}

void TexInit(Gfx &g, Tex &t, uint32_t w, uint32_t h)
{
	t.w = w, t.h = h;
	VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	ii.imageType = VK_IMAGE_TYPE_2D;
	ii.format = VK_FORMAT_R8G8B8A8_UNORM;
	ii.extent = {w, h, 1};
	ii.mipLevels = 1;
	ii.arrayLayers = 1;
	ii.samples = VK_SAMPLE_COUNT_1_BIT;
	ii.tiling = VK_IMAGE_TILING_OPTIMAL;
	ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	VKOK(vkCreateImage(g.device, &ii, nullptr, &t.image));
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(g.device, t.image, &mr);
	VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = MemType(g.phys, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	VKOK(vkAllocateMemory(g.device, &mai, nullptr, &t.mem));
	VKOK(vkBindImageMemory(g.device, t.image, t.mem, 0));
	VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	bi.size = (VkDeviceSize)w * h * 4;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VKOK(vkCreateBuffer(g.device, &bi, nullptr, &t.staging));
	vkGetBufferMemoryRequirements(g.device, t.staging, &mr);
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex =
	    MemType(g.phys, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	VKOK(vkAllocateMemory(g.device, &mai, nullptr, &t.stagingMem));
	VKOK(vkBindBufferMemory(g.device, t.staging, t.stagingMem, 0));
	VKOK(vkMapMemory(g.device, t.stagingMem, 0, VK_WHOLE_SIZE, 0, (void **)&t.stagingMap));
	VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	cai.commandPool = g.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VKOK(vkAllocateCommandBuffers(g.device, &cai, &t.cmd));
	VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
	VKOK(vkCreateFence(g.device, &fci, nullptr, &t.fence));
}

//! the whole picture into the image, left in TRANSFER_SRC_OPTIMAL as OpenVR expects of submitted Vulkan textures;
//! returns once submitted (t.fence signals when done)
void Upload(Gfx &g, Tex &t, const uint8_t *rgba)
{
	VKOK(vkWaitForFences(g.device, 1, &t.fence, VK_TRUE, 1000000000ull)); // its previous copy (long done)
	VKOK(vkResetFences(g.device, 1, &t.fence));
	memcpy(t.stagingMap, rgba, (size_t)t.w * t.h * 4);
	VKOK(vkResetCommandBuffer(t.cmd, 0));
	VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	VKOK(vkBeginCommandBuffer(t.cmd, &cbi));
	VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
	b.srcAccessMask = t.first ? 0 : VK_ACCESS_TRANSFER_READ_BIT;
	b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.oldLayout = t.first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = t.image;
	b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	vkCmdPipelineBarrier(t.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
	                     1, &b);
	VkBufferImageCopy r{};
	r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	r.imageExtent = {t.w, t.h, 1};
	vkCmdCopyBufferToImage(t.cmd, t.staging, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
	b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	vkCmdPipelineBarrier(t.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
	                     VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
	                     1, &b);
	VKOK(vkEndCommandBuffer(t.cmd));
	VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	si.commandBufferCount = 1;
	si.pCommandBuffers = &t.cmd;
	VKOK(vkQueueSubmit(g.queue, 1, &si, t.fence));
	t.first = false;
	t.pending = true;
}

Texture_t AsTexture(const Gfx &g, const Tex &t, VRVulkanTextureData_t &vk)
{
	vk = {};
	vk.m_nImage = (uint64_t)t.image;
	vk.m_pDevice = g.device;
	vk.m_pPhysicalDevice = g.phys;
	vk.m_pInstance = g.instance;
	vk.m_pQueue = g.queue;
	vk.m_nQueueFamilyIndex = g.family;
	vk.m_nWidth = t.w;
	vk.m_nHeight = t.h;
	vk.m_nFormat = VK_FORMAT_R8G8B8A8_UNORM;
	vk.m_nSampleCount = 1;
	return {&vk, TextureType_Vulkan, ColorSpace_Gamma};
}

// ---- Meta's hand mesh ----
struct Mesh
{
	int nv = 0, ni = 0;
	std::vector<V3> pos, nrm;
	std::vector<int16_t> idx;
	std::vector<int16_t> bone;  // 4 a vertex
	std::vector<float> weight;  // 4 a vertex
	std::vector<float> fade;    // 0 at the forearm's cut .. 1 from the wrist on (Meta fades its hands there)
	std::vector<float> tipGlow; // how much a vertex belongs to the thumb's or the index finger's tip (pinch glow)
};

bool LoadMeshes(Mesh m[2])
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
		Mesh &o = m[h];
		o.nv = s.nv, o.ni = s.ni;
		o.pos.resize(o.nv), o.nrm.resize(o.nv), o.fade.resize(o.nv), o.tipGlow.resize(o.nv);
		o.bone.assign(&s.bone[0][0], &s.bone[0][0] + o.nv * 4);
		o.weight.assign(&s.weight[0][0], &s.weight[0][0] + o.nv * 4);
		o.idx.assign(s.idx, s.idx + o.ni);
		for (int v = 0; v < o.nv; v++) {
			o.pos[v] = {s.pos[v][0], s.pos[v][1], s.pos[v][2]};
			o.nrm[v] = {s.nrm[v][0], s.nrm[v][1], s.nrm[v][2]};
			// the bind pose runs along +X from the wrist (left hand; the right one is mirrored through the origin)
			float along = h ? -o.pos[v].x : o.pos[v].x;
			o.fade[v] = Smooth(-0.018f, 0.025f, along);
			float g = 0;
			for (int k = 0; k < 4; k++) {
				int b = s.bone[v][k];
				if (b == 5 || b == 19 || b == 8 || b == 20) // thumb and index distal bones and their tips
					g += s.weight[v][k];
			}
			o.tipGlow[v] = g;
		}
	}
	return true;
}

// ---- the software renderer ----
// Per eye, in the overlay texture, drawn at that size: 2x supersampling (224 px a side) cost ~12 ms a picture on
// the headset's loaded CPU, 65 % of a core for two hands at their ~30 samples a second (2026-12-02); the compositor's
// filtering smooths the edges, and the empty pixels carry the rim's colour so that it adds no dark fringe.
constexpr int kOut = 288;
constexpr int kSS = 1;
constexpr int kIn = kOut * kSS;
constexpr uint32_t kEmpty = 0x00f0ebebu; // RGBA bytes 235 235 240 0: the rim's colour, transparent

struct Target
{
	std::vector<float> z;      // distance along the quad's normal, 0 = empty
	std::vector<uint8_t> rgba; // straight alpha
	int x0 = 0, y0 = 0, x1 = -1, y1 = -1; // what was drawn (inclusive); only that is cleared and resolved
	Target() : z((size_t)kIn * kIn, 0.0f), rgba((size_t)kIn * kIn * 4, 0)
	{
		std::fill((uint32_t *)rgba.data(), (uint32_t *)rgba.data() + (size_t)kIn * kIn, kEmpty);
	}
	void Clear()
	{
		for (int y = y0; y <= y1; y++) {
			memset(&z[(size_t)y * kIn + x0], 0, (x1 - x0 + 1) * sizeof(float));
			uint32_t *p = (uint32_t *)&rgba[((size_t)y * kIn + x0) * 4];
			std::fill(p, p + (x1 - x0 + 1), kEmpty);
		}
		x0 = y0 = kIn, x1 = y1 = -1;
	}
	void Touch(int ax, int ay, int bx, int by)
	{
		x0 = std::min(x0, ax), y0 = std::min(y0, ay), x1 = std::max(x1, bx), y1 = std::max(y1, by);
	}
};

struct PV // a projected vertex
{
	float x, y, z; // internal pixels, depth
	float r, g, b, a;
	bool ok;
	bool front; // its normal faces the eye
};

//! one triangle into t with a depth test (nearest surface only: the hand is a translucent shell, Meta-like).
//! Triangles whose three normals face away from the eye are skipped (hidden behind the front ones: half the work);
//! each row's covered span comes from the three edge functions directly, so only covered pixels are visited (every
//! pixel of the bounding box tested was 8 ms a picture on the headset, 2026-12-02).
void Triangle(Target &t, const PV &a, const PV &b, const PV &c)
{
	if (!a.ok || !b.ok || !c.ok || !(a.front || b.front || c.front))
		return;
	float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
	if (fabsf(area) < 1e-6f)
		return;
	int bx0 = std::max(0, (int)floorf(std::min({a.x, b.x, c.x}))), bx1 = std::min(kIn - 1, (int)ceilf(std::max({a.x, b.x, c.x})));
	int by0 = std::max(0, (int)floorf(std::min({a.y, b.y, c.y}))), by1 = std::min(kIn - 1, (int)ceilf(std::max({a.y, b.y, c.y})));
	if (bx0 > bx1 || by0 > by1)
		return;
	const float inv = 1.0f / area;
	// barycentrics, linear in the pixel centre (px, py): w = W + dx px + dy py
	const float w0dx = (b.y - c.y) * inv, w0dy = (c.x - b.x) * inv, w0c = (b.x * c.y - b.y * c.x) * inv;
	const float w1dx = (c.y - a.y) * inv, w1dy = (a.x - c.x) * inv, w1c = (c.x * a.y - c.y * a.x) * inv;
	const float w2dx = -w0dx - w1dx, w2dy = -w0dy - w1dy, w2c = 1 - w0c - w1c;
	const float dzx = w0dx * a.z + w1dx * b.z + w2dx * c.z;
	const float cr[3] = {a.r, b.r, c.r}, cg[3] = {a.g, b.g, c.g}, cb[3] = {a.b, b.b, c.b}, ca[3] = {a.a, b.a, c.a};
	bool any = false;
	int sx0 = kIn, sx1 = -1, sy0 = kIn, sy1 = -1;
	for (int y = by0; y <= by1; y++) {
		const float py = y + 0.5f;
		const float e[3] = {w0c + w0dy * py, w1c + w1dy * py, w2c + w2dy * py}, d[3] = {w0dx, w1dx, w2dx};
		float lo = bx0 + 0.5f, hi = bx1 + 0.5f; // pixel centres with every w >= 0
		for (int k = 0; k < 3; k++) {
			if (d[k] > 1e-12f)
				lo = std::max(lo, -e[k] / d[k]);
			else if (d[k] < -1e-12f)
				hi = std::min(hi, -e[k] / d[k]);
			else if (e[k] < 0)
				hi = -1;
		}
		const int xa = std::max(bx0, (int)ceilf(lo - 0.5f)), xb = std::min(bx1, (int)floorf(hi - 0.5f));
		if (xa > xb)
			continue;
		float px = xa + 0.5f;
		float w0 = e[0] + d[0] * px, w1 = e[1] + d[1] * px;
		float z = w0 * a.z + w1 * b.z + (1 - w0 - w1) * c.z;
		float *zr = &t.z[(size_t)y * kIn];
		uint8_t *pr = &t.rgba[(size_t)y * kIn * 4];
		for (int x = xa; x <= xb; x++, w0 += d[0], w1 += d[1], z += dzx) {
			if (zr[x] != 0 && zr[x] <= z)
				continue;
			zr[x] = z;
			const float w0c_ = std::max(0.0f, w0), w1c_ = std::max(0.0f, w1), w2c_ = std::max(0.0f, 1 - w0 - w1);
			uint8_t *p = pr + x * 4;
			p[0] = (uint8_t)std::min(255.0f, (w0c_ * cr[0] + w1c_ * cr[1] + w2c_ * cr[2]) * 255);
			p[1] = (uint8_t)std::min(255.0f, (w0c_ * cg[0] + w1c_ * cg[1] + w2c_ * cg[2]) * 255);
			p[2] = (uint8_t)std::min(255.0f, (w0c_ * cb[0] + w1c_ * cb[1] + w2c_ * cb[2]) * 255);
			p[3] = (uint8_t)std::min(255.0f, (w0c_ * ca[0] + w1c_ * ca[1] + w2c_ * ca[2]) * 255);
		}
		any = true;
		sx0 = std::min(sx0, xa), sx1 = std::max(sx1, xb), sy0 = std::min(sy0, y), sy1 = y;
	}
	if (any)
		t.Touch(sx0, sy0, sx1, sy1);
}

//! the floating button: a disc of radius rad (internal pixels) at cx, cy, over what is drawn
void Button(Target &t, float cx, float cy, float rad, bool oculus, bool down)
{
	int x0 = std::max(0, (int)(cx - rad - 2)), x1 = std::min(kIn - 1, (int)(cx + rad + 2));
	int y0 = std::max(0, (int)(cy - rad - 2)), y1 = std::min(kIn - 1, (int)(cy + rad + 2));
	if (x0 > x1 || y0 > y1)
		return;
	t.Touch(x0, y0, x1, y1);
	// Meta's look: a light disc with a dark mark; pressed, its accent blue with a white mark
	const float disc[3] = {down ? 0.10f : 0.92f, down ? 0.46f : 0.92f, down ? 0.95f : 0.94f};
	const float mark[3] = {down ? 1.0f : 0.16f, down ? 1.0f : 0.16f, down ? 1.0f : 0.19f};
	for (int y = y0; y <= y1; y++)
		for (int x = x0; x <= x1; x++) {
			float u = (x + 0.5f - cx) / rad, v = (y + 0.5f - cy) / rad;
			float r = sqrtf(u * u + v * v);
			float cover = std::min(1.0f, std::max(0.0f, (1 - r) * rad)); // ~1 px soft edge
			if (cover <= 0)
				continue;
			float m; // the mark's coverage
			if (oculus) { // a stadium-shaped ring
				float qx = std::max(0.0f, fabsf(u) - 0.22f), d = sqrtf(qx * qx + v * v) - 0.27f;
				m = std::min(1.0f, std::max(0.0f, (0.075f - fabsf(d)) * rad));
			} else { // three bars
				float best = 1e9f;
				for (int k = -1; k <= 1; k++) {
					float qx = std::max(0.0f, fabsf(u) - 0.30f), qy = v - k * 0.27f;
					best = std::min(best, sqrtf(qx * qx + qy * qy) - 0.065f);
				}
				m = std::min(1.0f, std::max(0.0f, -best * rad));
			}
			uint8_t *p = &t.rgba[((size_t)y * kIn + x) * 4];
			float a = 0.95f * cover, da = p[3] / 255.0f, oa = a + da * (1 - a);
			for (int k = 0; k < 3; k++) {
				float c = disc[k] + (mark[k] - disc[k]) * m;
				p[k] = (uint8_t)std::min(255.0f, (c * a + p[k] / 255.0f * da * (1 - a)) / std::max(oa, 1e-6f) * 255);
			}
			p[3] = (uint8_t)(oa * 255);
		}
}

//! one eye's drawing into its half of the overlay's picture
void Resolve(const Target &t, uint8_t *out, int outStride, int xOff)
{
	static_assert(kSS == 1, "drawn at the picture's size");
	for (int y = 0; y < kOut; y++)
		memcpy(&out[((size_t)y * outStride + xOff) * 4], &t.rgba[(size_t)y * kIn * 4], kOut * 4);
}

struct HandOv
{
	VROverlayHandle_t ov = k_ulOverlayHandleInvalid;
	Tex tex[2];
	int next = 0;
	bool shown = false;
	double lastDraw = 0;
	uint32_t lastSample = 0;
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
	Mesh mesh[2];
	while (!LoadMeshes(mesh)) // q1handsd writes it at its start
		sleep(5);
	fprintf(stderr, "q1handviz: Meta's hand mesh: %d vertices, %d triangles a hand\n", mesh[0].nv, mesh[0].ni / 3);
	Gfx g;
	GfxInit(g);
	HandOv ov[2];
	for (int h = 0; h < 2; h++) {
		char name[48];
		snprintf(name, sizeof(name), "quest1.handviz.hand.%d", h);
		VROverlay()->CreateOverlay(name, h ? "Right hand" : "Left hand", &ov[h].ov);
		VROverlay()->SetOverlayFlag(ov[h].ov, VROverlayFlags_SideBySide_Parallel, true);
		VROverlay()->SetOverlayFlag(ov[h].ov, VROverlayFlags_SortWithNonSceneOverlays, true);
		VROverlay()->SetOverlaySortOrder(ov[h].ov, 80);
		for (Tex &t : ov[h].tex)
			TexInit(g, t, kOut * 2, kOut);
	}
	q1handviz_shm *m = nullptr;
	Target target;
	std::vector<uint8_t> picture((size_t)kOut * 2 * kOut * 4);
	std::vector<V3> vs, ns; // skinned vertices and normals, device frame
	std::vector<PV> pv;
	bool idle = true;
	double lastLog = 0, drawMs = 0, uploadMs = 0;
	int draws = 0;
	for (;;) {
		usleep(idle ? 250000 : 1000000 / 120);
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
		const bool fresh = now - m->updateNs * 1e-9 < 0.5 && m->magic == Q1HANDVIZ_MAGIC;
		idle = !fresh || (!m->hand[0].tracked && !m->hand[1].tracked);
		TrackedDevicePose_t poses[k_unMaxTrackedDeviceCount];
		bool havePoses = false;
		for (int h = 0; h < 2; h++) {
			HandOv &o = ov[h];
			for (Tex &t : o.tex) // a picture whose copy has finished goes to SteamVR, with where it belongs
				if (t.pending && vkGetFenceStatus(g.device, t.fence) == VK_SUCCESS) {
					t.pending = false;
					VRVulkanTextureData_t vk;
					Texture_t texture = AsTexture(g, t, vk);
					VROverlay()->SetOverlayTexture(o.ov, &texture);
					VROverlay()->SetOverlayWidthInMeters(o.ov, t.width);
					VROverlay()->SetOverlayTransformTrackedDeviceRelative(o.ov, o.dev, &t.place);
					if (!o.shown) {
						VROverlay()->ShowOverlay(o.ov);
						o.shown = true;
					}
				}
			q1handviz_hand c;
			uint32_t seq = 0;
			bool copied = false;
			for (int tries = 0; tries < 5 && !copied; tries++) {
				seq = m->seq;
				__atomic_thread_fence(__ATOMIC_ACQUIRE);
				memcpy(&c, (const void *)&m->hand[h], sizeof(c));
				__atomic_thread_fence(__ATOMIC_ACQUIRE);
				copied = !(seq & 1) && seq == m->seq;
			}
			bool on = fresh && copied && c.tracked;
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
				continue;
			}
			// a new picture for each new hand sample, at most 30 a second (~6 ms each), at least 10 a second for the
			// eyes' positions; the device's pose (SteamVR's, predicted) carries the overlay in between
			if ((c.sample == o.lastSample && now - o.lastDraw < 0.1) || now - o.lastDraw < 0.032)
				continue;
			Tex &tx = o.tex[o.next];
			if (tx.pending)
				continue; // the previous copy into it is still running
			o.lastSample = c.sample;
			o.lastDraw = now;
			const double t0 = Now();
			const Mesh &me = mesh[h];
			// the eyes, in the device's frame
			const Rigid head = FromHmd(poses[k_unTrackedDeviceIndex_Hmd].mDeviceToAbsoluteTracking);
			const Rigid devInv = Inverse(FromHmd(poses[o.dev].mDeviceToAbsoluteTracking));
			V3 eye[2];
			for (int e = 0; e < 2; e++) {
				Rigid eh = FromHmd(VRSystem()->GetEyeToHeadTransform(e ? Eye_Right : Eye_Left));
				eye[e] = Apply(devInv, Apply(head, eh.t));
			}
			const V3 up = Norm(Rot(devInv, {0, 1, 0}));
			// skinning: the skeleton frame from Meta's bind pose, then the device frame
			vs.resize(me.nv), ns.resize(me.nv);
			V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
			for (int v = 0; v < me.nv; v++) {
				float M[12] = {};
				for (int k = 0; k < 4; k++) {
					float w = me.weight[v * 4 + k];
					if (w <= 0)
						continue;
					const float *s = c.skin[me.bone[v * 4 + k]];
					for (int i = 0; i < 12; i++)
						M[i] += w * s[i];
				}
				const V3 p = me.pos[v], n = me.nrm[v];
				V3 ps{M[0] * p.x + M[1] * p.y + M[2] * p.z + M[3], M[4] * p.x + M[5] * p.y + M[6] * p.z + M[7],
				      M[8] * p.x + M[9] * p.y + M[10] * p.z + M[11]};
				V3 nsk{M[0] * n.x + M[1] * n.y + M[2] * n.z, M[4] * n.x + M[5] * n.y + M[6] * n.z,
				       M[8] * n.x + M[9] * n.y + M[10] * n.z};
				vs[v] = QRot(c.rootRot, ps) + V3{c.rootPos[0], c.rootPos[1], c.rootPos[2]};
				ns[v] = Norm(QRot(c.rootRot, nsk));
				lo = {std::min(lo.x, vs[v].x), std::min(lo.y, vs[v].y), std::min(lo.z, vs[v].z)};
				hi = {std::max(hi.x, vs[v].x), std::max(hi.y, vs[v].y), std::max(hi.z, vs[v].z)};
			}
			const V3 btn = QRot(c.rootRot, {c.button[0], c.button[1], c.button[2]}) +
			               V3{c.rootPos[0], c.rootPos[1], c.rootPos[2]};
			const float btnR = 0.0095f;
			// the quad: through the hand's middle, facing the point between the eyes, fitted to both eyes' views
			V3 C = (lo + hi) * 0.5f;
			const V3 mid = (eye[0] + eye[1]) * 0.5f;
			const V3 n = Norm(mid - C);
			V3 ax = Cross(up, n);
			ax = Dot(ax, ax) < 1e-6f ? V3{1, 0, 0} : Norm(ax);
			const V3 ay = Cross(n, ax);
			auto toPlane = [&](V3 e, V3 v, float *u, float *w, float *t) -> bool {
				V3 d = v - e;
				float den = Dot(n, d);
				if (den > -1e-5f)
					return false;
				*t = Dot(n, C - e) / den;
				V3 q = e + d * *t - C;
				*u = Dot(q, ax), *w = Dot(q, ay);
				return true;
			};
			float umin = 1e9f, umax = -1e9f, wmin = 1e9f, wmax = -1e9f;
			for (int e = 0; e < 2; e++) {
				for (int v = 0; v < me.nv; v += 3) {
					float u, w, t;
					if (toPlane(eye[e], vs[v], &u, &w, &t))
						umin = std::min(umin, u), umax = std::max(umax, u), wmin = std::min(wmin, w), wmax = std::max(wmax, w);
				}
				float u, w, t;
				if (c.palmFacing && toPlane(eye[e], btn, &u, &w, &t)) {
					float r = btnR * t;
					umin = std::min(umin, u - r), umax = std::max(umax, u + r), wmin = std::min(wmin, w - r),
					wmax = std::max(wmax, w + r);
				}
			}
			if (umin > umax) {
				if (o.shown)
					VROverlay()->HideOverlay(o.ov);
				o.shown = false;
				continue;
			}
			C = C + ax * ((umin + umax) * 0.5f) + ay * ((wmin + wmax) * 0.5f); // same plane, centred
			const float half = std::min(0.3f, std::max(std::max(umax - umin, wmax - wmin) * 0.5f + 0.01f, 0.04f));
			const float pxPerM = kIn / (2 * half);
			for (int e = 0; e < 2; e++) {
				target.Clear();
				pv.resize(me.nv);
				for (int v = 0; v < me.nv; v++) {
					PV &q = pv[v];
					float u, w, t;
					q.ok = toPlane(eye[e], vs[v], &u, &w, &t);
					if (!q.ok)
						continue;
					q.x = (u / (2 * half) + 0.5f) * kIn;
					q.y = (0.5f - w / (2 * half)) * kIn;
					q.z = Dot(n, eye[e] - vs[v]);
					// translucent grey, bright at the silhouette (fresnel), faded toward the wrist; the thumb and
					// index tips glow while pinched
					V3 toEye = Norm(eye[e] - vs[v]);
					const float facing = Dot(ns[v], toEye);
				q.front = facing > -0.05f;
				float ndv = fabsf(facing);
					float rim = powf(1 - ndv, 2.2f);
					float glow = c.pinch ? me.tipGlow[v] * 0.5f : 0;
					q.r = 0.30f + 0.62f * rim + glow * 0.4f;
					q.g = 0.31f + 0.62f * rim + glow * 0.6f;
					q.b = 0.34f + 0.62f * rim + glow;
					q.a = (0.42f + 0.5f * rim + glow * 0.3f) * me.fade[v];
				}
				for (int i = 0; i + 2 < me.ni; i += 3)
					Triangle(target, pv[me.idx[i]], pv[me.idx[i + 1]], pv[me.idx[i + 2]]);
				float u, w, t;
				if (c.palmFacing && toPlane(eye[e], btn, &u, &w, &t))
					Button(target, (u / (2 * half) + 0.5f) * kIn, (0.5f - w / (2 * half)) * kIn,
					       btnR * t * pxPerM * (c.buttonDown ? 0.9f : 1.0f), h == 1, c.buttonDown);
				Resolve(target, picture.data(), kOut * 2, e * kOut);
			}
			const double t1 = Now();
			o.next ^= 1;
			tx.place = {{{ax.x, ay.x, n.x, C.x}, {ax.y, ay.y, n.y, C.y}, {ax.z, ay.z, n.z, C.z}}};
			tx.width = 2 * half;
			Upload(g, tx, picture.data());
			drawMs += (t1 - t0) * 1e3;
			uploadMs += (Now() - t1) * 1e3;
			draws++;
		}
		if (draws && now - lastLog > 30) {
			fprintf(stderr, "q1handviz: %d hand pictures in %.0f s, each %.2f ms drawn + %.2f ms to submit\n", draws,
			        now - lastLog, drawMs / draws, uploadMs / draws);
			lastLog = now, drawMs = uploadMs = 0, draws = 0;
		}
	}
}
