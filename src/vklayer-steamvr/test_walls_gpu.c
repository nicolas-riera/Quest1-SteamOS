// test_walls_gpu.c: SteamVR's play area bounds over the copy of an app's picture (quest1_walls_draw.c) on any Vulkan driver: the lines are where
// they should be and as bright, the picture around them is the one that was copied, in both eyes; and over a stream's, in its wide views and in
// their sharp insets. Exits 77 without a driver. Built and run by
// tests/test_app_picture.py.
//
// With the folder of SteamVR's own shaders as its argument (resources/shaders/vulkan of an installed SteamVR 2.19.3, on no server of ours) it
// draws the same meshes with those too, puts them over the picture as Monado does, and compares the two pixel by pixel; DUMP=FOLDER in the
// environment keeps the pictures.
#define _GNU_SOURCE
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

struct device
{
	VkDevice handle;
	PFN_vkGetDeviceProcAddr gdpa;
	PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout;
	PFN_vkCreatePipelineLayout CreatePipelineLayout;
	PFN_vkCreateRenderPass CreateRenderPass;
	PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines;
	PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
};
static bool qs_enabled(void) { return true; }
static _Atomic uint64_t qs_app_ns;
static bool qs_pictured(void) { return true; }
static bool qs_streaming(void) { return false; }
static uint64_t now_ns(void) { return 1; }
#define LOG(...) printf(__VA_ARGS__)
static pthread_mutex_t rm_lock = PTHREAD_MUTEX_INITIALIZER;
struct rm_set
{
	VkDescriptorImageInfo app[3];
};
static struct rm_set *rm_set_find(VkDescriptorSet s) { return (struct rm_set *)s; }
#include "quest1_app_done.h"
#include "quest1_veil.h"
static struct q1_veil qs_veil;
#include "quest1_appcopy.c"

#define OK(x) \
	do { \
		VkResult r_ = (x); \
		if (r_ != VK_SUCCESS) { \
			printf("line %d: %s: %d\n", __LINE__, #x, r_); \
			exit(1); \
		} \
	} while (0)
static VkPhysicalDevice phys;
static VkDevice dev;
static VkQueue queue;
static VkCommandPool pool;
static VkDeviceMemory memory(VkMemoryRequirements mr, VkMemoryPropertyFlags want)
{
	VkPhysicalDeviceMemoryProperties p;
	vkGetPhysicalDeviceMemoryProperties(phys, &p);
	uint32_t i = 0;
	while (i < p.memoryTypeCount && (!(mr.memoryTypeBits & (1u << i)) || (p.memoryTypes[i].propertyFlags & want) != want))
		i++;
	const VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, i};
	VkDeviceMemory m;
	OK(vkAllocateMemory(dev, &ai, NULL, &m));
	return m;
}
static VkImage image(uint32_t w, uint32_t h, VkImageUsageFlags u)
{
	const VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, VK_IMAGE_TYPE_2D,
	                              VK_FORMAT_R8G8B8A8_UNORM, {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, u};
	VkImage img;
	OK(vkCreateImage(dev, &ci, NULL, &img));
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(dev, img, &mr);
	OK(vkBindImageMemory(dev, img, memory(mr, 0), 0));
	return img;
}
static VkImageView view(VkImage img, VkFormat f)
{
	const VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, img, VK_IMAGE_VIEW_TYPE_2D, f, {0},
	                                  {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	VkImageView v;
	OK(vkCreateImageView(dev, &vc, NULL, &v));
	return v;
}
static VkBuffer buffer(VkDeviceSize size, void **p)
{
	const VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size,
	                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
	                                   VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
	VkBuffer b;
	OK(vkCreateBuffer(dev, &bc, NULL, &b));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(dev, b, &mr);
	const VkDeviceMemory m = memory(mr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	OK(vkBindBufferMemory(dev, b, m, 0));
	OK(vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, p));
	return b;
}
static void barrier(VkCommandBuffer cb, VkImage i, VkImageLayout a, VkImageLayout b)
{
	const VkImageMemoryBarrier m = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT,
	                                VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, a, b, VK_QUEUE_FAMILY_IGNORED,
	                                VK_QUEUE_FAMILY_IGNORED, i, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &m);
}
static VkCommandBuffer commands(void)
{
	const VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	const VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	VkCommandBuffer cb;
	OK(vkAllocateCommandBuffers(dev, &ca, &cb));
	OK(vkBeginCommandBuffer(cb, &bi));
	return cb;
}
static void run(uint32_t n, const VkCommandBuffer *cb)
{
	const VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, n, cb};
	OK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
	OK(vkDeviceWaitIdle(dev));
}

enum { W = 640, H = 720, QUADS = 5, MESHES = 3 };
static const float colour[4] = {0, .8f, 1, .6f};

//! An eye's camera as SteamVR's uniforms have it (row-major, for column vectors): `x` its place, turned by `yaw`
static void camera(float u[156], float x, float yaw)
{
	const float c = cosf(yaw), s = sinf(yaw), y = 1.5f, z = .2f;
	const float model[16] = {1, 0, 0, 0, 0, 1, 0, .1f, 0, 0, 1, 0, 0, 0, 0, 1};
	const float v[16] = {c, 0, -s, -(c * x - s * z), 0, 1, 0, -y, s, 0, c, -(s * x + c * z), 0, 0, 0, 1};
	const float p[16] = {.95f, 0, .1f, 0, 0, .9f, -.05f, 0, 0, 0, -1.0001f, -.05f, 0, 0, -1, 0};
	const float eye[4] = {x, y, z, 1};
	memset(u, 0, 156 * sizeof(float));
	memcpy(u, model, sizeof(model));
	memcpy(u + 16, v, sizeof(v));
	memcpy(u + 32, p, sizeof(p));
	memcpy(u + 96, colour, sizeof(colour));
	u[106] = u[107] = 1;
	memcpy(u + 108, eye, sizeof(eye));
}
static void turned(const float *m, float r[16])
{
	for (int i = 0; i < 16; i++)
		r[i] = m[4 * (i % 4) + i / 4];
}
static float dec(float c) { return c <= .04045f ? c / 12.92f : powf((c + .055f) / 1.055f, 2.4f); }
static float enc(float c) { return c <= .0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - .055f; }

static void dump(const char *name, const uint8_t *p, uint32_t w, uint32_t h)
{
	char path[256];
	if (!getenv("DUMP"))
		return;
	snprintf(path, sizeof(path), "%s/%s.ppm", getenv("DUMP"), name);
	FILE *f = fopen(path, "wb");
	fprintf(f, "P6 %u %u 255\n", w, h);
	for (uint32_t i = 0; i < w * h; i++)
		fwrite(p + 4 * i, 1, 3, f);
	fclose(f);
}

static VkShaderModule steamvrs(const char *folder, const char *name)
{
	char path[512];
	snprintf(path, sizeof(path), "%s/%s.spv", folder, name);
	FILE *f = fopen(path, "rb");
	static uint32_t code[4096];
	const size_t n = f ? fread(code, 1, sizeof(code), f) : 0;
	if (!n)
		printf("%s: not there\n", path), exit(1);
	fclose(f);
	const VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, n, code};
	VkShaderModule m;
	OK(vkCreateShaderModule(dev, &mi, NULL, &m));
	return m;
}

//! The meshes of eye k as vrcompositor draws them, over nothing, into an image of the picture's size: read back into *out
static void as_steamvr(const char *folder, const float u[156], const VkBuffer vb[MESHES], const VkBuffer ib[MESHES], const uint32_t n[MESHES],
                       const int kind[MESHES], VkBuffer out)
{
	const VkImage img = image(W, H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
	const VkImageView iv = view(img, VK_FORMAT_R8G8B8A8_SRGB);
	const VkAttachmentDescription att = {0, VK_FORMAT_R8G8B8A8_SRGB, 1, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
	                                     VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
	                                     VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
	const VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	const VkSubpassDescription sub = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &ref};
	const VkRenderPassCreateInfo rc = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &att, 1, &sub};
	VkRenderPass rp;
	OK(vkCreateRenderPass(dev, &rc, NULL, &rp));
	const VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, 1, &iv, W, H, 1};
	VkFramebuffer fb;
	OK(vkCreateFramebuffer(dev, &fc, NULL, &fb));
	const VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL},
	                                           {4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL}};
	const VkDescriptorSetLayoutCreateInfo dc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 2, b};
	VkDescriptorSetLayout dl;
	OK(vkCreateDescriptorSetLayout(dev, &dc, NULL, &dl));
	const VkPipelineLayoutCreateInfo pc = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dl};
	VkPipelineLayout pl;
	OK(vkCreatePipelineLayout(dev, &pc, NULL, &pl));
	const VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2};
	const VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps};
	VkDescriptorPool dpool;
	OK(vkCreateDescriptorPool(dev, &dp, NULL, &dpool));
	const VkDescriptorSetAllocateInfo da = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dpool, 1, &dl};
	VkDescriptorSet set;
	OK(vkAllocateDescriptorSets(dev, &da, &set));
	void *up;
	const VkBuffer ub = buffer(624, &up);
	memcpy(up, u, 624);
	const VkDescriptorBufferInfo bi = {ub, 0, 624};
	const VkWriteDescriptorSet wr[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &bi},
	                                    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 4, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &bi}};
	vkUpdateDescriptorSets(dev, 2, wr, 0, NULL);
	const VkVertexInputBindingDescription vd = {0, 20, VK_VERTEX_INPUT_RATE_VERTEX};
	const VkVertexInputAttributeDescription va[2] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, 12}};
	const VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, NULL, 0, 1, &vd, 2, va};
	const VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0,
	                                                   VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	const VkViewport v = {0, H, W, -(float)H, 0, 1}; // (row 0 is the top of the view)
	const VkRect2D all = {{0, 0}, {W, H}};
	const VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, &v, 1, &all};
	VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	rs.lineWidth = 1;
	const VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, 1};
	const VkPipelineColorBlendAttachmentState ba = {VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
	                                                VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 0xf};
	const VkPipelineColorBlendStateCreateInfo bs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
	const VkShaderModule vs = steamvrs(folder, "distort_geom_hard_bounds_aa_lines_vs");
	VkPipeline pipe[2];
	for (int k = 0; k < 2; k++) {
		const VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "VS_GEOM"},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
		     steamvrs(folder, k ? "distort_geom_hard_bounds_aa_squares_ps" : "distort_geom_hard_bounds_aa_lines_ps"), "PS_GEOM"}};
		const VkGraphicsPipelineCreateInfo gp = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, NULL, 0, 2, st, &vi, &ia, NULL, &vp, &rs, &ms,
		                                         NULL, &bs, NULL, pl, rp};
		OK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gp, NULL, &pipe[k]));
	}
	const VkCommandBuffer cb = commands();
	const VkClearValue none = {0};
	const VkRenderPassBeginInfo ri = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, rp, fb, all, 1, &none};
	vkCmdBeginRenderPass(cb, &ri, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, NULL);
	for (int m = 0; m < MESHES; m++) {
		const VkDeviceSize zero = 0;
		vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe[kind[m] - 1]);
		vkCmdBindVertexBuffers(cb, 0, 1, &vb[m], &zero);
		vkCmdBindIndexBuffer(cb, ib[m], 0, VK_INDEX_TYPE_UINT16);
		vkCmdDrawIndexed(cb, n[m], 1, 0, 0, 0);
	}
	vkCmdEndRenderPass(cb);
	const VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0}, {W, H, 1}};
	vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out, 1, &c);
	OK(vkEndCommandBuffer(cb));
	run(1, &cb);
}

int main(int argc, char **argv)
{
	const VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "t", 0, "t", 0, VK_API_VERSION_1_1};
	const VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app};
	VkInstance inst;
	uint32_t n = 1;
	if (vkCreateInstance(&ic, NULL, &inst) != VK_SUCCESS || vkEnumeratePhysicalDevices(inst, &n, &phys) < 0 || !n)
		return 77;
	const float prio = 1;
	const VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio};
	const VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qc};
	OK(vkCreateDevice(phys, &dc, NULL, &dev));
	vkGetDeviceQueue(dev, 0, 0, &queue);
	const VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	OK(vkCreateCommandPool(dev, &pc, NULL, &pool));
	struct device d = {dev, vkGetDeviceProcAddr, vkCreateDescriptorSetLayout, vkCreatePipelineLayout, vkCreateRenderPass,
	                   vkCreateGraphicsPipelines, vkAllocateCommandBuffers};

	uint32_t eye[2], buf[2];
	q1_app_size(W, H, 1500, 1664, eye, buf);
	const VkImage out = image(buf[0], buf[1], VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
	const VkImageView ov = view(out, VK_FORMAT_R8G8B8A8_UNORM), osv = view(out, VK_FORMAT_R8G8B8A8_SRGB);
	void *map[5];
	const VkDeviceSize size = 4 * (VkDeviceSize)buf[0] * buf[1];
	const VkBuffer pix = buffer(size, &map[0]), got = buffer(size, &map[1]), theirs = buffer(size, &map[2]);
	uint8_t *p = map[0], *g = map[1], *s = map[2];
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			uint8_t *t = p + 4 * (y * W + x);
			t[0] = (uint8_t)(x * 255 / W), t[1] = (uint8_t)(y * 255 / H), t[2] = 90, t[3] = 0;
		}

	// a wall 1.2 m ahead, two lines high and three across, dashed or not; the same as squares, further; and lines on the floor that go on
	// behind the eye
	VkBuffer vb[MESHES], ib[MESHES];
	uint32_t count[MESHES];
	const int kind[MESHES] = {Q1W_LINES, Q1W_SQUARES, Q1W_LINES};
	float lo[MESHES][3], hi[MESHES][3];
	for (int m = 0; m < MESHES; m++) {
		void *vp, *ip;
		vb[m] = buffer(QUADS * 4 * 20, &vp);
		ib[m] = buffer(QUADS * 6 * 2, &ip);
		float *v = vp;
		uint16_t *ix = ip;
		for (int q = 0; q < QUADS; q++) {
			const float at = -1 + .5f * (float)q;
			const float from = q & 1 ? .5f : 0, dash = q & 1 ? 0 : 6; // (a line without dashes: the same all along)
			for (int c = 0; c < 4; c++, v += 5) {
				const float along = c & 2 ? 1 : 0, across = c & 1 ? 1 : 0;
				if (m == 1)
					v[0] = at + .4f * along, v[1] = 1.2f + .4f * across, v[2] = -1.6f, v[3] = along, v[4] = across;
				else if (m == 2)
					v[0] = at + .04f * across, v[1] = 0, v[2] = 1.5f - 3 * along, v[3] = from + along * dash, v[4] = across;
				else if (q < 3)
					v[0] = 2 * at + 1 + .04f * across, v[1] = .4f + 2 * along, v[2] = -1.2f, v[3] = from + along * dash, v[4] = across;
				else
					v[0] = -1 + 2 * along, v[1] = (float)q - 2.2f + .04f * across, v[2] = -1.2f, v[3] = from + along * dash, v[4] = across;
				for (int k = 0; k < 3; k++) {
					lo[m][k] = q + c && lo[m][k] < v[k] ? lo[m][k] : v[k];
					hi[m][k] = q + c && hi[m][k] > v[k] ? hi[m][k] : v[k];
				}
			}
			const uint16_t t[6] = {0, 1, 2, 2, 1, 3};
			for (int k = 0; k < 6; k++)
				*ix++ = (uint16_t)(4 * q + t[k]);
		}
		count[m] = QUADS * 6;
	}

	static struct q1w_list l;
	struct qwd_over over = {.l = &l}, link = {.l = &l};
	over.n = q1w_app_parts(over.part, eye);
	// Steam Link VR's buffer: each eye's inset over its wide view
	enum { LW = 512, LH = 4 * LW };
	const float place[4] = {.3f, .3f, .7f, .7f}; // of the wide view
	float uv[2][4], at[2][4], tile[2][4];
	for (int k = 0; k < 2; k++) {
		const float top = .25f + .5f * (float)k;
		const float u_[4] = {0, top, 1, top + .25f}, a_[4] = {place[0], top + .25f * place[1], place[2], top + .25f * place[3]}, t_[4] = {0, top - .25f, 1, top};
		memcpy(uv[k], u_, sizeof(u_)), memcpy(at[k], a_, sizeof(a_)), memcpy(tile[k], t_, sizeof(t_));
		link.n += q1w_link_parts(&link.part[link.n], k, uv[k], at[k], tile[k], LW, LH);
	}
	if (link.n != 4)
		return printf("no parts\n"), 1;
	const float one[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	float u[2][156];
	for (int k = 0; k < 2; k++) {
		camera(u[k], k ? .03f : -.03f, k ? .15f : .1f);
		struct q1w_pic pic = {.have = true, .uv = {0, 0, 1, 1}};
		turned(u[k] + 16, pic.view);
		turned(u[k] + 32, pic.proj);
		if (!q1w_view_from(&over.part[k], &pic, one, u[k][32] * .5f * W))
			return printf("no view\n"), 1;
		memcpy(pic.uv, uv[k], sizeof(pic.uv));
		if (!q1w_view_from(&link.part[2 * k], &pic, one, u[k][32] * .5f * W) || !q1w_view_from(&link.part[2 * k + 1], &pic, one, u[k][32] * .5f * W))
			return printf("no view\n"), 1;
		for (int m = 0; m < MESHES; m++) {
			struct q1w_draw w = {.vb = (uint64_t)vb[m], .ib = (uint64_t)ib[m], .index_type = VK_INDEX_TYPE_UINT16, .n = count[m],
			                     .kind = (uint8_t)kind[m], .boxed = true};
			memcpy(w.lo, lo[m], sizeof(w.lo));
			memcpy(w.hi, hi[m], sizeof(w.hi));
			if (!q1w_mesh_from(&w.m, u[k], u[k]))
				return printf("no mesh\n"), 1;
			l.d[k][l.n[k]++] = w;
		}
		for (int i = 0; i < 32; i++) // (out of the view)
			l.d[k][l.n[k]] = l.d[k][0], l.d[k][l.n[k]].boxed = i & 1, l.d[k][l.n[k]].m.model[3] = 100, l.n[k]++;
	}

	int failed = 0;
	const VkFormat fmt[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
	for (int f = 0; f < 2; f++) {
		VkCommandBuffer cb[3] = {commands()};
		const VkImage src = image(W, H, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
		barrier(cb[0], src, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		const VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0}, {W, H, 1}};
		vkCmdCopyBufferToImage(cb[0], pix, src, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
		barrier(cb[0], src, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		OK(vkEndCommandBuffer(cb[0]));
		const struct qap_tex tex = {view(src, fmt[f]), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, W, H}, two[2] = {tex, tex};
		const VkRenderPass rp = qap_pass(&d, dev);
		if (!rp || !qwd.ok)
			return printf("no copy\n"), 1;
		VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, 1, &ov, buf[0], buf[1], 1};
		VkFramebuffer fb;
		OK(vkCreateFramebuffer(dev, &fc, NULL, &fb));
		fc.renderPass = qwd.rp;
		fc.pAttachments = &osv;
		OK(vkCreateFramebuffer(dev, &fc, NULL, &over.fb));
		cb[1] = qap_record(&d, fb, buf[0], buf[1], eye, two, f == 1, &over);
		if (!cb[1])
			return printf("not recorded\n"), 1;
		cb[2] = commands();
		const VkBufferImageCopy o = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0}, {buf[0], buf[1], 1}};
		vkCmdCopyImageToBuffer(cb[2], out, VK_IMAGE_LAYOUT_GENERAL, got, 1, &o);
		OK(vkEndCommandBuffer(cb[2]));
		run(3, cb);
		dump(f ? "ours-linear" : "ours", g, buf[0], buf[1]);

		for (int k = 0; k < 2; k++) {
			const uint8_t *e = g + 4 * q1_app_row(k, H) * buf[0];
			int same = 0, alpha = 0;
			for (int i = 0; i < W * H; i++) {
				same += abs(e[4 * i] - p[4 * i]) <= 1 && abs(e[4 * i + 1] - p[4 * i + 1]) <= 1 && abs(e[4 * i + 2] - p[4 * i + 2]) <= 1;
				alpha += e[4 * i + 3] != 255;
			}
			// the middle of a line of the wall without dashes (x = 0, 1.2 m ahead; its quad is 4 cm wide) is as bright as the colour
			int bad = 0, seen = 0;
			for (float y = .5f; y < 2.4f; y += .1f) {
				const float q[4] = {.02f, y + .1f, -1.2f, 1};
				float a[4], b[4];
				for (int r = 0; r < 4; r++)
					a[r] = u[k][16 + 4 * r] * q[0] + u[k][17 + 4 * r] * q[1] + u[k][18 + 4 * r] * q[2] + u[k][19 + 4 * r];
				for (int r = 0; r < 4; r++)
					b[r] = u[k][32 + 4 * r] * a[0] + u[k][33 + 4 * r] * a[1] + u[k][34 + 4 * r] * a[2] + u[k][35 + 4 * r] * a[3];
				const int x = (int)((.5f + .5f * b[0] / b[3]) * W), row = (int)((.5f - .5f * b[1] / b[3]) * H);
				if (x < 1 || x >= W - 1 || row < 0 || row >= H)
					continue;
				seen++;
				const float al = colour[3] * sqrtf(1.4f / sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])); // (the wall is 1.4 m from the eye)
				float most[3] = {0}, want[3];
				for (int j = 0; j < 3; j++) {
					want[j] = 255 * enc(dec((float)p[4 * (row * W + x) + j] / 255) * (1 - al) + colour[j] * al);
					for (int i = -1; i < 2; i++) // (the pixel nearest to its middle)
						most[j] = fmaxf(most[j], (float)e[4 * (row * W + x + i) + j]);
				}
				bad += fabsf(most[1] - want[1]) > 12 || fabsf(most[2] - want[2]) > 12; // (three of the places have another line over it)
			}
			printf("%s, eye %d: %d of %d pixels the picture's, %d of %d places of the line another colour, %d alphas off\n",
			       f ? "linear light" : "sRGB values", k, same, W * H, bad, seen, alpha);
			failed |= same < W * H / 2 || same > W * H * 99 / 100 || bad > 3 || seen < 15 || alpha;
			if (argc < 2)
				continue;
			as_steamvr(argv[1], u[k], vb, ib, count, kind, theirs);
			int off = 0, worst = 0, lines = 0;
			for (int i = 0; i < W * H; i++) { // over the picture, as Monado's warp does it (quest1_compose_spv.h)
				uint8_t *t = s + 4 * i;
				const float al = (float)t[3] / 255;
				lines += t[3] > 0;
				int most = 0;
				for (int j = 0; j < 3; j++) {
					const float r = dec((float)p[4 * i + j] / 255) * (1 - al) + dec((float)t[j] / 255);
					t[j] = (uint8_t)(255 * enc(r > 1 ? 1 : r) + .5f);
					const int x = abs(t[j] - e[4 * i + j]);
					most = x > most ? x : most;
				}
				off += most > 4;
				worst = most > worst ? most : worst;
			}
			dump(k ? "steamvr-1" : "steamvr-0", s, W, H);
			printf("  SteamVR's own shaders: %d pixels of walls, %d of the picture differ by more than 4, the most by %d\n", lines, off, worst);
			failed |= off > lines / 100;
		}
	}

	// a stream's picture, grey, copied by somebody else: the middle of the line without dashes in the wide views and in the insets
	const VkImage lout = image(LW, LH, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	const VkImageView lv = view(lout, VK_FORMAT_R8G8B8A8_SRGB);
	const VkFramebufferCreateInfo lf = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, qwd.rp, 1, &lv, LW, LH, 1};
	OK(vkCreateFramebuffer(dev, &lf, NULL, &link.fb));
	void *lp;
	const VkBuffer lb = buffer(4 * LW * LH, &lp);
	// (then the same where the key was taken out of the picture: nothing there, for the room view to show)
	for (int gone = 0; gone < 2; gone++) {
		VkCommandBuffer cb[3] = {commands()};
		const VkClearColorValue grey = {{gone ? 0 : .25f, gone ? 0 : .25f, gone ? 0 : .25f, gone ? 0 : 1}};
		const int had = gone ? 0 : 64;
		const VkImageSubresourceRange whole = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		barrier(cb[0], lout, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
		vkCmdClearColorImage(cb[0], lout, VK_IMAGE_LAYOUT_GENERAL, &grey, 1, &whole);
		barrier(cb[0], lout, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
		OK(vkEndCommandBuffer(cb[0]));
		cb[1] = qap_over(&d, &link);
		if (!cb[1])
			return printf("a stream's: not recorded\n"), 1;
		cb[2] = commands();
		const VkBufferImageCopy lo_ = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0}, {LW, LH, 1}};
		vkCmdCopyImageToBuffer(cb[2], lout, VK_IMAGE_LAYOUT_GENERAL, lb, 1, &lo_);
		OK(vkEndCommandBuffer(cb[2]));
		run(3, cb);
		dump(gone ? "link-keyed" : "link", lp, LW, LH);
		for (uint32_t i = 0; i < link.n; i++) {
			const struct q1w_part *t = &link.part[i];
			const uint8_t *e = (const uint8_t *)lp + 4 * t->y * LW;
			const float *m = u[t->half];
			int plain = 0, bad = 0, seen = 0, wide = 0;
			for (uint32_t k = 0; k < t->w * t->h; k++)
				plain += abs(e[4 * k] - had) <= 1 && abs(e[4 * k + 1] - had) <= 1 && e[4 * k + 3] == (gone ? 0 : 255);
			for (float y = .5f; y < 2.4f; y += .03f) {
				const float q[4] = {.02f, y + .1f, -1.2f, 1};
				float a[4], b[4];
				for (int r = 0; r < 4; r++)
					a[r] = m[16 + 4 * r] * q[0] + m[17 + 4 * r] * q[1] + m[18 + 4 * r] * q[2] + m[19 + 4 * r];
				for (int r = 0; r < 4; r++)
					b[r] = m[32 + 4 * r] * a[0] + m[33 + 4 * r] * a[1] + m[34 + 4 * r] * a[2] + m[35 + 4 * r] * a[3];
				float x = .5f + .5f * b[0] / b[3], v = .5f - .5f * b[1] / b[3];
				if (i & 1)
					x = (x - place[0]) / (place[2] - place[0]), v = (v - place[1]) / (place[3] - place[1]);
				const int px = (int)(x * LW), row = (int)(v * LW);
				if (px < 8 || px >= LW - 8 || row < 0 || row >= LW)
					continue;
				seen++;
				const float al = colour[3] * sqrtf(1.4f / sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]));
				const float want = 255 * enc(dec((float)had / 255) * (1 - al) + colour[1] * al);
				float most = 0, alpha = 0;
				for (int j = -1; j < 2; j++)
					most = fmaxf(most, (float)e[4 * (row * LW + px + j) + 1]), alpha = fmaxf(alpha, (float)e[4 * (row * LW + px + j) + 3]);
				bad += fabsf(most - want) > 12 || fabsf(alpha - (gone ? 255 * al : 255)) > 12;
				for (int j = -8; j < 8; j++)
					wide += abs(e[4 * (row * LW + px + j) + 1] - had) > 8;
			}
			printf("a %sstream's %s, eye %d: %d of %u pixels the picture's, %d of %d places of the line another colour, %.1f pixels wide (%.2f of an eye's)\n",
			       gone ? "keyed " : "", i & 1 ? "inset" : "wide view", t->half, plain, t->w * t->h, bad, seen, seen ? (float)wide / (float)seen : 0, t->v.px);
			failed |= plain < (int)(t->w * t->h / 2) || plain == (int)(t->w * t->h) || bad * 3 > seen || seen < 15;
		}
	}
	return failed;
}
