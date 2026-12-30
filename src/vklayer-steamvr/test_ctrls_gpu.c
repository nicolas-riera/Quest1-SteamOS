// test_ctrls_gpu.c: the controllers and their laser from vrcompositor's draws to the layer's picture (quest1_ctrls.c, quest1_ctrls_draw.c), on any Vulkan
// driver. A made-up world has a hand with a controller (a box whose six sides have a colour each), its laser and a panel with the laser's dot. Its draws
// are noted as vrcompositor's are, with the hand still; then hand and head are somewhere else, and each pixel of the picture is
// compared with what a ray from the eye meets there. Exits 77 without a driver. Built and run by tests/test_app_picture.py.
#include "quest1_compat.c"

#include <assert.h>
#include <sys/socket.h>

#define OK(x) \
	do { \
		const VkResult r_ = (x); \
		if (r_ != VK_SUCCESS) { \
			printf("line %d: %s: %d\n", __LINE__, #x, r_); \
			exit(1); \
		} \
	} while (0)

static VkDevice dev;
static VkPhysicalDevice phys;
static VkQueue queue;
static struct device *D;
enum { W = 600, H = 664 };

static VkResult real_submit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f) { return vkQueueSubmit(q, n, s, f); }
static void get_queue(VkDevice d, uint32_t f, uint32_t i, VkQueue *q) { *q = queue; }
//! (this driver may have no sync files: the signal is taken by an empty submission, and any file stands for it)
static VkResult get_fd(VkDevice d, const VkSemaphoreGetFdInfoKHR *i, int *fd)
{
	const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	const VkSubmitInfo s = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 1, &i->semaphore, &all};
	*fd = open("/dev/null", O_RDONLY);
	return vkQueueSubmit(queue, 1, &s, VK_NULL_HANDLE);
}
static VkResult plain_semaphore(VkDevice d, const VkSemaphoreCreateInfo *ci, const VkAllocationCallbacks *a, VkSemaphore *out)
{
	const VkSemaphoreCreateInfo c = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
	return vkCreateSemaphore(d, &c, a, out);
}
static PFN_vkVoidFunction gdpa(VkDevice d, const char *name)
{
	return !strcmp(name, "vkGetDeviceQueue") ? (PFN_vkVoidFunction)get_queue : vkGetDeviceProcAddr(d, name);
}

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
static VkBuffer buffer(VkDeviceSize size, void **p)
{
	const VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size,
	                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT};
	VkBuffer b;
	OK(vkCreateBuffer(dev, &bc, NULL, &b));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(dev, b, &mr);
	const VkDeviceMemory m = memory(mr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	OK(vkBindBufferMemory(dev, b, m, 0));
	OK(vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, p));
	return b;
}
static VkImage image(VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags u, VkImageAspectFlags a, VkFormat vf, VkImageView *v)
{
	const VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, a == VK_IMAGE_ASPECT_COLOR_BIT ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0, VK_IMAGE_TYPE_2D, f,
	                              {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, u};
	VkImage img;
	OK(vkCreateImage(dev, &ci, NULL, &img));
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(dev, img, &mr);
	OK(vkBindImageMemory(dev, img, memory(mr, 0), 0));
	const VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, img, VK_IMAGE_VIEW_TYPE_2D, vf, {0}, {a, 0, 1, 0, 1}};
	OK(vkCreateImageView(dev, &vc, NULL, v));
	return img;
}
static VkCommandPool pool;
static void barrier(VkCommandBuffer cb, VkImage i, VkImageLayout a, VkImageLayout b)
{
	const VkImageMemoryBarrier m = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, a, b,
	                                VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, i, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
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
static void run(VkCommandBuffer cb)
{
	OK(vkEndCommandBuffer(cb));
	const VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb};
	OK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
	OK(vkDeviceWaitIdle(dev));
}
//! A texture of n colours in a row
static VkImageView texture(const uint8_t (*c)[4], uint32_t n)
{
	void *p;
	VkImageView v;
	const VkBuffer b = buffer(4 * n, &p);
	memcpy(p, c, 4 * n);
	const VkImage i = image(VK_FORMAT_R8G8B8A8_SRGB, n, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, VK_FORMAT_R8G8B8A8_SRGB, &v);
	const VkCommandBuffer cb = commands();
	barrier(cb, i, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	const VkBufferImageCopy r = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0}, {n, 1, 1}};
	vkCmdCopyBufferToImage(cb, b, i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
	barrier(cb, i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	run(cb);
	return v;
}

// --- the world: all of it in the driver's space ---------------------------------------------------------------------------------------------

static const uint8_t sides[7][4] = {{250, 20, 20, 255}, {20, 250, 20, 255}, {30, 30, 250, 255}, {240, 240, 20, 255}, {240, 20, 240, 255}, {20, 240, 240, 255}, {255, 255, 255, 255}};
static const uint8_t dot_is[1][4] = {{200, 120, 40, 255}};
static const float proj[16] = {0.95f, 0, 0.05f, 0, 0, 0.85f, -0.1f, 0, 0, 0, 0, 0.02f, 0, 0, -1, 0}; // (near is 1, far 0)
static const float half_ipd = 0.0326f;
static const float body_box[3] = {0.03f, 0.02f, 0.07f};
static float panel[12]; //!< its middle, its z axis towards the user

static void any_pose(float m[12], const float at[3], float off, float turn)
{
	float q[4] = {1, 0, 0, 0}, p[3];
	for (int i = 0; i < 3; i++) {
		q[i + 1] = turn * (2.0f * (float)rand() / RAND_MAX - 1);
		p[i] = at[i] + off * (2.0f * (float)rand() / RAND_MAX - 1);
	}
	q1_ctrl_mat(q, p, m);
}

//! Where a ray meets the box -b..b (z from z0 to z1) placed by m, and through which side. Infinity: nowhere
static float meets(const float m[12], const float b[3], float z0, float z1, const float o[3], const float d[3], int *side)
{
	float inv[12], a[3], v[3], from = 0, to = INFINITY;
	q1k_inv(m, inv);
	for (int r = 0; r < 3; r++) {
		a[r] = inv[4 * r] * o[0] + inv[4 * r + 1] * o[1] + inv[4 * r + 2] * o[2] + inv[4 * r + 3];
		v[r] = inv[4 * r] * d[0] + inv[4 * r + 1] * d[1] + inv[4 * r + 2] * d[2];
	}
	*side = -1;
	for (int r = 0; r < 3; r++) {
		const float lo = r < 2 ? -b[r] : z0, hi = r < 2 ? b[r] : z1;
		float s = (lo - a[r]) / v[r], e = (hi - a[r]) / v[r];
		int k = 2 * r;
		if (s > e) {
			const float t = s;
			s = e, e = t, k++;
		}
		if (s > from)
			from = s, *side = k;
		to = e < to ? e : to;
	}
	return from < to && *side >= 0 ? from : INFINITY;
}

struct mesh
{
	VkBuffer vb, ib;
	uint32_t n, stride;
	float lo[3], hi[3];
};

//! A box with a colour of the texture's on each side, all its triangles seen from outside alike
static struct mesh box(const float b[3], float z0, float z1, int only)
{
	struct mesh m = {.n = 36, .stride = 32};
	void *vp, *ip;
	m.vb = buffer(24 * 32, &vp);
	m.ib = buffer(36 * 2, &ip);
	float *v = vp;
	uint16_t *x = ip;
	for (int s = 0; s < 6; s++) {
		const int r = s / 2, up = s & 1, a = (r + 1) % 3, c = (r + 2) % 3;
		for (int k = 0; k < 4; k++, v += 8) {
			float at[3];
			at[r] = (float)up, at[a] = (float)(k & 1), at[c] = (float)(k >> 1);
			for (int i = 0; i < 3; i++) {
				const float lo = i < 2 ? -b[i] : z0, hi = i < 2 ? b[i] : z1;
				v[i] = at[i] > 0.5f ? hi : lo;
				m.lo[i] = lo, m.hi[i] = hi;
			}
			v[3] = v[4] = v[5] = 0;
			v[6] = ((float)(only >= 0 ? only : s) + 0.5f) / 7, v[7] = 0.5f;
		}
		static const uint16_t t[2][6] = {{0, 2, 1, 1, 2, 3}, {0, 1, 2, 2, 1, 3}};
		for (int k = 0; k < 6; k++)
			*x++ = (uint16_t)(4 * s + t[up][k]);
	}
	return m;
}

static struct mesh quad(void)
{
	struct mesh m = {.n = 6, .stride = 20, .lo = {-0.5f, -0.5f, 0}, .hi = {0.5f, 0.5f, 0}};
	void *vp, *ip;
	m.vb = buffer(4 * 20, &vp);
	m.ib = buffer(12, &ip);
	float *v = vp;
	for (int k = 0; k < 4; k++, v += 5)
		v[0] = (float)(k & 1) - 0.5f, v[1] = (float)(k >> 1) - 0.5f, v[2] = 0, v[3] = (float)(k & 1), v[4] = (float)(k >> 1);
	static const uint16_t t[6] = {0, 1, 2, 2, 1, 3};
	memcpy(ip, t, sizeof(t));
	return m;
}

static void part(struct qk_part *p, const struct mesh *m, VkImageView v, const float model[12], int kind)
{
	memset(p, 0, sizeof(*p));
	p->vb = (uint64_t)m->vb, p->ib = (uint64_t)m->ib, p->view = (uint64_t)v;
	p->index_type = VK_INDEX_TYPE_UINT16, p->n = m->n;
	p->look = (struct qk_look){(uint8_t)m->stride, m->stride == 32 ? 24 : 12, 0, m->stride == 32 ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE, 1, 1,
	                           VK_COMPARE_OP_GREATER_OR_EQUAL, 1, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_ONE,
	                           VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA};
	for (int i = 0; i < 4; i++)
		p->colour[i] = 1;
	p->uv[2] = p->uv[3] = 1;
	p->how[1] = kind == QK_DOT ? -0.2f : -3.2f;
	p->how[3] = 4;
	memcpy(p->lo, m->lo, sizeof(p->lo));
	memcpy(p->hi, m->hi, sizeof(p->hi));
	memcpy(p->model, model, sizeof(p->model));
	p->kind = (uint8_t)kind;
	p->eyes = 3;
}

//! A panel 1 wide and high in SteamVR's way, in 32 strips (it may be bent)
static struct mesh sheet(void)
{
	struct mesh m = {.n = 32 * 6, .stride = 20, .lo = {-0.5f, -0.5f, 0}, .hi = {0.5f, 0.5f, 0}};
	void *vp, *ip;
	m.vb = buffer(33 * 2 * 20, &vp);
	m.ib = buffer(m.n * 2, &ip);
	float *v = vp;
	for (int k = 0; k < 66; k++, v += 5)
		v[3] = (float)(k / 2) / 32, v[4] = (float)(k & 1), v[0] = v[3] - 0.5f, v[1] = v[4] - 0.5f, v[2] = 0;
	uint16_t *x = ip;
	for (int s = 0; s < 32; s++) {
		static const uint16_t t[6] = {0, 2, 1, 1, 2, 3};
		for (int k = 0; k < 6; k++)
			*x++ = (uint16_t)(2 * s + t[k]);
	}
	return m;
}

static struct mesh body, beam, spot, screen;
static VkImageView screen_tex; //!< its left half is there, its right half is not
static float screen_at[12];    //!< in the driver's space
#define SCREEN_W 0.16f
#define SCREEN_H 0.10f
#define SCREEN_R 0.12f

//! Whether a ray that goes on for `far` meets the screen's left half before (well before: a panel is drawn 2 % further away)
static bool hidden(bool bent, const float o[3], const float d[3], float far)
{
	float a[3], v[3];
	for (int r = 0; r < 3; r++) {
		a[r] = v[r] = 0;
		for (int k = 0; k < 3; k++)
			a[r] += screen_at[4 * k + r] * (o[k] - screen_at[4 * k + 3]), v[r] += screen_at[4 * k + r] * d[k];
	}
	float t[2] = {INFINITY, INFINITY};
	if (!bent) {
		t[0] = -a[2] / v[2];
	} else { // the cylinder round (0, SCREEN_R)
		const float z = a[2] - SCREEN_R, A = v[0] * v[0] + v[2] * v[2], b = a[0] * v[0] + z * v[2], q = b * b - A * (a[0] * a[0] + z * z - SCREEN_R * SCREEN_R);
		if (q < 0)
			return false;
		t[0] = (-b - sqrtf(q)) / A, t[1] = (-b + sqrtf(q)) / A;
	}
	for (int i = 0; i < 2; i++) {
		const float x = a[0] + t[i] * v[0], y = a[1] + t[i] * v[1], z = a[2] + t[i] * v[2];
		const float along = bent ? atan2f(x, SCREEN_R - z) * SCREEN_R : x;
		if (t[i] > 0 && t[i] * 1.02f < far && fabsf(y) < SCREEN_H / 2 && along > -SCREEN_W / 2 && along < 0)
			return true;
	}
	return false;
}
static VkImageView body_tex, dot_tex;
static float way_back[12]; //!< from the driver's space to SteamVR's room
static struct q1_ctrl_poses *poses;
static struct q1_hmd_pose *hmd;

//! The laser of the hand h: from its tip, 2 mm thick, to the panel; and the dot there
static void laser(const float hand[12], const float tip[12], float b[12], float dot[12])
{
	q1k_mul(hand, tip, b);
	const float d[3] = {-b[2], -b[6], -b[10]}, n[3] = {panel[2], panel[6], panel[10]};
	const float far = ((panel[3] - b[3]) * n[0] + (panel[7] - b[7]) * n[1] + (panel[11] - b[11]) * n[2]) / (d[0] * n[0] + d[1] * n[1] + d[2] * n[2]);
	memcpy(dot, panel, 12 * sizeof(float));
	for (int r = 0; r < 3; r++) {
		dot[4 * r + 3] = b[4 * r + 3] + far * d[r];
		for (int c = 0; c < 3; c++)
			dot[4 * r + c] *= 0.03f;
		b[4 * r] *= 0.004f, b[4 * r + 1] *= 0.004f, b[4 * r + 2] *= far;
	}
}

static void put_poses(uint64_t frame, const float hq[4], const float hp[3], const struct q1_ctrl_pose *hand)
{
	struct q1_frame_pose f = {.frame = frame, .at_ns = (int64_t)now_ns()};
	memcpy(f.q, hq, sizeof(f.q));
	memcpy(f.pos, hp, sizeof(f.pos));
	q1_frame_put(poses, &f);
	q1_ctrl_put(poses, 1, hand);
	hmd->seq = 2, hmd->valid = 1, hmd->time_ns = (int64_t)now_ns();
	for (int i = 0; i < 4; i++)
		hmd->q[i] = hq[i];
	for (int i = 0; i < 3; i++)
		hmd->pos[i] = hp[i], hmd->vel[i] = hmd->ang[i] = 0;
}

//! What vrcompositor's frame would have noted (qk_draw, qk_other), `take`: left out of it
static void frame(VkCommandBuffer cb, const float head[12], const float hand[12], const float tip[12], const float seat[12], bool dot_known, bool in_front, int with)
{
	struct qk_list *l = &qk.l[0];
	memset(l, 0, sizeof(*l));
	l->cb = (uint64_t)cb;
	l->ns = now_ns();
	l->cams = 3;
	l->hands = 0;
	atomic_store(&qk_noted, 1);
	float room[12], m[12], b[12], dot[12];
	q1k_mul(way_back, head, room);
	for (int e = 0; e < 2; e++) {
		float eye[12];
		memcpy(eye, room, sizeof(eye));
		for (int r = 0; r < 3; r++)
			eye[4 * r + 3] += eye[4 * r] * (e ? -half_ipd : half_ipd); // (half 0 is the right eye's)
		q1k_inv(eye, l->view[e]);
		memcpy(l->proj[e], proj, sizeof(proj));
	}
	q1k_mul(hand, seat, m);
	q1k_mul(way_back, m, m);
	part(&l->p[l->n++], &body, body_tex, m, QK_MODEL);
	laser(hand, tip, b, dot);
	q1k_mul(way_back, b, m);
	part(&l->p[l->n++], &beam, body_tex, m, QK_BEAM);
	q1k_mul(way_back, dot, m);
	part(dot_known ? &l->p[l->n++] : &l->q[l->quads++], &spot, dot_tex, m, QK_DOT);
	float u[48] = {0}, v[12];
	memcpy(v, l->view[0], sizeof(v));
	memcpy(u, l->p[0].model, sizeof(v));
	memcpy(u + 16, v, sizeof(v));
	memcpy(u + 32, proj, sizeof(proj));
	u[15] = u[31] = 1;
	const bool seen = qbd_rect(u, body.lo, body.hi, l->p[0].rect);
	assert(seen || !in_front);
	l->p[0].far = 1;
	l->other[0].near = in_front ? 0.2f : 1.4f;
	for (int i = 0; i < 4; i++)
		l->other[0].rect[i] = i < 2 ? 0 : 1;
	l->other[0].pipe = 5;
	l->others = 1;
	if (!with)
		return;
	// a panel in front of a part of it (1: flat, 2: bent), as its draw's uniforms have it
	struct qk_part d = {.view = (uint64_t)screen_tex, .vb = (uint64_t)screen.vb, .ib = (uint64_t)screen.ib, .index_type = VK_INDEX_TYPE_UINT16, .n = screen.n,
	                    .look = {.stride = 20, .uv_at = 12, .bent = with == 2, .z_op = VK_COMPARE_OP_ALWAYS}, .uv = {0, 0, 1, 1}, .how = {1, -0.5f, 1, 4}};
	float vs[Q1W_UNIFORMS] = {0}, fs[Q1W_UNIFORMS] = {0};
	q1k_mul(way_back, screen_at, vs);
	if (with == 1)
		for (int r = 0; r < 3; r++)
			vs[4 * r] *= SCREEN_W, vs[4 * r + 1] *= SCREEN_H;
	vs[15] = vs[31] = vs[63] = 1;
	memcpy(vs + 16, l->view[0], sizeof(l->view[0]));
	memcpy(vs + 32, proj, sizeof(proj));
	vs[48] = 1, vs[53] = SCREEN_H, vs[58] = 1;
	vs[121] = SCREEN_R, vs[122] = SCREEN_W / SCREEN_R, vs[123] = SCREEN_W / SCREEN_R / 2;
	fs[99] = 1;
	memcpy(d.model, vs, sizeof(d.model));
	memcpy(d.lo, screen.lo, sizeof(d.lo));
	memcpy(d.hi, screen.hi, sizeof(d.hi));
	qk_panel(cb, &d, vs, fs);
	assert(l->panels == 1);
	const float *r = l->panel[0].rect;
	qk_other(cb, 0, (float[4]){r[0] - 0.004f, r[1] - 0.004f, r[2] + 0.004f, r[3] + 0.004f}, l->panel[0].far, (VkPipeline)7);
}

int main(void)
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
	D = calloc(1, sizeof(*D));
	D->handle = dev, D->gdpa = gdpa, D->QueueSubmit = real_submit, D->GetSemaphoreFdKHR = get_fd, D->CreateSemaphore = plain_semaphore;
	D->CreateFence = vkCreateFence, D->WaitForFences = vkWaitForFences, D->ResetFences = vkResetFences, D->GetQueryPoolResults = vkGetQueryPoolResults;
	D->AllocateCommandBuffers = vkAllocateCommandBuffers, D->BeginCommandBuffer = vkBeginCommandBuffer, D->CreateRenderPass = vkCreateRenderPass;
	D->CreateDescriptorSetLayout = vkCreateDescriptorSetLayout, D->CreatePipelineLayout = vkCreatePipelineLayout, D->CreateImageView = vkCreateImageView;
	D->CreateGraphicsPipelines = vkCreateGraphicsPipelines;
	pthread_mutex_init(&D->queue_mutex, NULL);

	// the pages of the driver's, and Monado's end of the socket
	const int pf = open(Q1_CTRL_POSE_PATH, O_RDWR | O_CREAT | O_EXCL, 0600), hf = open(Q1_HMD_POSE_PATH, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (pf < 0 || hf < 0) {
		printf("%s or %s is there already\n", Q1_CTRL_POSE_PATH, Q1_HMD_POSE_PATH);
		return 77;
	}
	assert(ftruncate(pf, sizeof(*poses)) == 0 && ftruncate(hf, sizeof(*hmd)) == 0);
	poses = mmap(NULL, sizeof(*poses), PROT_READ | PROT_WRITE, MAP_SHARED, pf, 0);
	hmd = mmap(NULL, sizeof(*hmd), PROT_READ | PROT_WRITE, MAP_SHARED, hf, 0);
	poses->version = Q1_CTRL_POSE_VERSION;
	assert(qk_poses());
	unlink(Q1_CTRL_POSE_PATH);
	int sock[2];
	assert(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sock) == 0);
	static struct qd_swapchain sc;
	pthread_mutex_init(&sc.mutex, NULL);
	sc.d = D, sc.device = dev, sc.mon_sock = sock[0];
	qs_direct_scs[0] = &sc;
	qs_scene_w = W, qs_scene_h = H;
	qer.depth = (VkClearValue){.depthStencil = {0, 0}};

	qkd.d = D, qkd.started = true; // (no thread: called from here)
	assert(qkd_init());
	qkd.sc = &sc, qkd.w = W, qkd.h = H;
	VkImage img[2];
	qkd.depth_new = true;
	qkd.depth = image(VK_FORMAT_D24_UNORM_S8_UINT, W, 2 * H, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, VK_FORMAT_D24_UNORM_S8_UINT,
	            &qkd.depth_view);
	for (int k = 0; k < 2; k++) {
		img[k] = image(VK_FORMAT_R8G8B8A8_UNORM, W, 2 * H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, VK_FORMAT_R8G8B8A8_SRGB,
		               &qkd.b[k].view);
		const VkImageView both[2] = {qkd.b[k].view, qkd.depth_view};
		const VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, qkd.rp, 2, both, W, 2 * H, 1};
		OK(vkCreateFramebuffer(dev, &fc, NULL, &qkd.b[k].fb));
		qkd.b[k].sent_sock = sock[0] + 1; // (Monado has it)
		for (int e = 0; e < 2; e++)
			qer_add(&qkd.b[k].held[e], (struct qhr){0, 0, W, H}, W, H);
		const VkCommandBuffer cb = commands();
		barrier(cb, img[k], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
		run(cb);
	}
	void *gp;
	const VkBuffer got = buffer(W * 2 * H * 4, &gp);

	static const float unit[3] = {0.5f, 0.5f, 0};
	body = box(body_box, -body_box[2], body_box[2], -1);
	beam = box(unit, -1, 0, 6);
	spot = quad();
	screen = sheet();
	static const uint8_t half[2][4] = {{9, 9, 9, 255}, {0, 0, 0, 0}};
	screen_tex = texture(half, 2);
	assert(q1k_is_beam(beam.lo, beam.hi));
	body_tex = texture(sides, 7);
	dot_tex = texture(dot_is, 1);
	const VkCommandBuffer cb = (VkCommandBuffer)0x1000;

	int fails = 0;
	unsigned hits[3] = {0}, behind = 0;
	uint64_t f = 0;
	for (int run_ = 0; run_ < 18; run_++) {
		const int with = run_ < 6 ? 0 : 1 + run_ % 2;
		srand(100 + (unsigned)run_);
		float seat[12], tip[12], way[12], head[12], hand[12];
		static const float zero[3] = {0, 0, 0}, ahead[3] = {0, 1.2f, -1.6f};
		any_pose(way, zero, 1, 1);
		q1k_inv(way, way_back);
		any_pose(seat, zero, 0.02f, 0.1f);
		any_pose(tip, (float[3]){0, 0.01f, -0.07f}, 0, 0.05f);
		any_pose(panel, ahead, 0.1f, 0.1f);
		memset(&qk.way, 0, sizeof(qk.way));
		memset(qk.seat, 0, sizeof(qk.seat));
		for (int k = 0; k < 2; k++) { // (the laser has been there for long)
			qk.ray[k] = (struct q1k_ray){.have = true, .deg = Q1K_SAME_DEG, .m = Q1K_SAME_M, .seen_ns = now_ns()};
			memcpy(qk.ray[k].in, tip, sizeof(tip));
		}
		memset(qk.dot, 0, sizeof(qk.dot));
		struct q1_ctrl_pose h = {.valid = 1, .q = {1, 0.05f, 0.1f, -0.05f}, .pos = {0.15f, 1.05f, -0.45f}, .dq = {1, 0.3f, 0, 0}, .dt = {0, 0.01f, 0.02f}};
		float hq[4] = {1, -0.02f, 0.03f, 0}, hp[3] = {0, 1.3f, 0};
		for (int i = 0; i < 3; i++)
			h.pos[i] += 0.05f * (2.0f * (float)rand() / RAND_MAX - 1), h.q[i + 1] += 0.15f * (2.0f * (float)rand() / RAND_MAX - 1);
		for (int i = 0; i < 8; i++) { // vrcompositor's frames: the head moves, the hand does not
			hq[2] += 0.01f, hp[0] += 0.004f;
			h.at_ns = (int64_t)now_ns();
			put_poses(++f, hq, hp, &h);
			q1_ctrl_mat(hq, hp, head);
			q1_ctrl_at(&h, h.at_ns, hand);
			// (a hand's breadth in front of it, towards the eyes, turned a little)
			q1_ctrl_mat((float[4]){1, 0.1f, -0.15f, 0.05f}, (float[3]){0.6f * h.pos[0] + 0.4f * hp[0] + 0.03f, 0.6f * h.pos[1] + 0.4f * hp[1], 0.6f * h.pos[2] + 0.4f * hp[2]}, screen_at);
			frame(cb, head, hand, tip, seat, qk.dot[0] != 0, with ? false : run_ == 0 ? i >= 6 : i == 7, with);
			qk_submit(D, cb);
			if (qk.ready != (i >= Q1K_AGREE - 1)) {
				printf("run %d, frame %d: ready %d: %s\n", run_, i, qk.ready, qk.why ? qk.why : "as known");
				fails++;
			}
		}
		if (qk.now.covers != (with != 0))
			printf("run %d: %u panels in front\n", run_, qk.now.covers), fails++;
		if (qk.dot[0] != (uint64_t)dot_tex || qk.now.n != 3)
			printf("run %d: the dot is not known (%u parts)\n", run_, qk.now.n), fails++;
		if ((atomic_load(&qk_hold_ns) != 0) != (run_ == 0))
			printf("run %d: something in front, or not\n", run_), fails++;
		atomic_store(&qk_hold_ns, 0);

		// SteamVR recentres its room: the models are gone from a frame or two, the laser alone is there. It stays the thin one in its hand (it was put where the
		// model sits, a metre wide, until 2026-12-30: #303)
		{
			const struct qk_list before = qk.now;
			const struct q1k_seat seats[2] = {qk.seat[0], qk.seat[1]};
			frame(cb, head, hand, tip, seat, false, false, 0);
			qk.l[0].p[0] = qk.l[0].p[1];
			qk.l[0].n = 1, qk.l[0].quads = 0;
			qk_submit(D, cb);
			const float *at = qk.now.p[0].model, wide = sqrtf(at[0] * at[0] + at[4] * at[4] + at[8] * at[8]);
			const float off = sqrtf((at[3] - tip[3]) * (at[3] - tip[3]) + (at[7] - tip[7]) * (at[7] - tip[7]) + (at[11] - tip[11]) * (at[11] - tip[11]));
			if (qk.now.n != 1 || !(wide < 0.005f) || !(off < 0.005f))
				printf("run %d: a laser without its model: %u parts, %.0f mm wide, %.0f mm off\n", run_, qk.now.n, wide * 1e3f, off * 1e3f), fails++;
			if (memcmp(seats, qk.seat, sizeof(seats)) != 0)
				printf("run %d: a laser moved the model's seat\n", run_), fails++;
			qk.now = before;
		}

		// a vsync later: both elsewhere, and the hand on its way
		h.pos[0] -= 0.12f, h.pos[1] += 0.06f, h.q[2] += 0.12f, h.q[1] -= 0.08f;
		h.vel[0] = 0.5f, h.vel[1] = -0.3f, h.ang[1] = 2;
		hq[2] -= 0.1f, hp[1] += 0.02f, hp[2] += 0.03f;
		h.at_ns = (int64_t)now_ns();
		put_poses(f, hq, hp, &h);
		const int64_t shown = h.at_ns + 20000000;
		if (!qkd_picture(shown)) {
			printf("run %d: no picture\n", run_);
			fails++;
			continue;
		}
		struct q1d_msg m;
		assert(recv(sock[1], &m, sizeof(m), 0) == sizeof(m) && m.type == Q1D_CTRLS && m.count == 1);
		const uint32_t k = m.index - Q1D_CTRLS_BUFS_AT;
		assert(k < 2 && fabsf(m.pose[1] * hq[0] - m.pose[3] * hq[2]) < 1e-4f);
		qkd_released(k);
		const VkCommandBuffer rb = commands();
		const VkBufferImageCopy r = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0}, {W, 2 * H, 1}};
		vkCmdCopyImageToBuffer(rb, img[k], VK_IMAGE_LAYOUT_GENERAL, got, 1, &r);
		run(rb);

		// what is really there then
		float at[12], bm[12], dm[12], bd[12];
		q1_ctrl_mat(hq, hp, head);
		q1_ctrl_at(&h, shown, at);
		q1k_mul(at, seat, bd);
		laser(at, tip, bm, dm);
		unsigned bad = 0, uncovered = 0;
		for (int e = 0; e < 2; e++)
			for (int y = 0; y < H; y += 2)
				for (int x = 0; x < W; x += 2) {
					const float cx = 2 * ((float)x + 0.5f) / W - 1, cy = 1 - 2 * ((float)y + 0.5f) / H;
					const float v[3] = {(cx + proj[2]) / proj[0], (cy + proj[6]) / proj[5], -1};
					float o[3], d[3];
					for (int i = 0; i < 3; i++) {
						o[i] = head[4 * i + 3] + head[4 * i] * (e ? -half_ipd : half_ipd);
						d[i] = head[4 * i] * v[0] + head[4 * i + 1] * v[1] + head[4 * i + 2] * v[2];
					}
					int side[3];
					const float far[3] = {meets(bd, body_box, -body_box[2], body_box[2], o, d, &side[0]), meets(bm, unit, -1, 0, o, d, &side[1]),
					                      meets(dm, unit, -1e-4f, 1e-4f, o, d, &side[2])};
					int what = -1;
					for (int i = 0; i < 3; i++)
						if (isfinite(far[i]) && (what < 0 || far[i] < far[what]))
							what = i;
					if (what >= 0 && with && hidden(with == 2, o, d, far[what]))
						what = -1, behind++;
					static const uint8_t none[4] = {0};
					const uint8_t *want = what < 0 ? none : what == 0 ? sides[side[0]] : what == 1 ? sides[6] : dot_is[0], *is = (uint8_t *)gp + 4 * ((e * H + y) * W + x);
					hits[what < 0 ? 0 : what] += what >= 0;
					bool same = true;
					for (int i = 0; i < 4; i++)
						same = same && abs(is[i] - want[i]) <= 2;
					bad += !same;
					uncovered += is[3] && !(m.stream.half[e].cells[y / 32] >> (x / 32) & 1);
				}
		// (edges: a pixel's middle is on one side or the other by a hair, and the laser is hardly wider than one)
		if (bad > 60 || uncovered) {
			printf("run %d: %u pixels are not what is there, %u drawn where Monado is told of nothing\n", run_, bad, uncovered);
			fails++;
			if (getenv("DUMP")) {
				char path[256];
				snprintf(path, sizeof(path), "%s/ctrls%d.ppm", getenv("DUMP"), run_);
				FILE *o = fopen(path, "wb");
				fprintf(o, "P6 %d %d 255\n", W, 2 * H);
				for (int i = 0; i < W * 2 * H; i++)
					fwrite((uint8_t *)gp + 4 * i, 1, 3, o);
				fclose(o);
			}
		}
	}
	unlink(Q1_HMD_POSE_PATH);
	// (a test that sees nothing proves nothing)
	if (hits[0] < 20000 || hits[1] < 500 || hits[2] < 100 || behind < 3000)
		printf("only %u, %u and %u places of the body, the laser and the dot in view, %u behind a panel\n", hits[0], hits[1], hits[2], behind), fails++;
	// a texture goes long after the last frame that had it (the laser's, its dashboard closed): its set must not be the next one's with that handle
	const uint64_t old = qkd.set[0].view, reads = atomic_exchange(&qk_reads, 0);
	qkd_gone(old);
	if (!old || qkd_has_set(old))
		printf("a texture that is gone keeps its descriptor set\n"), fails++;
	atomic_store(&qk_reads, reads);
	// a mesh goes: no part of it is drawn any more
	qkd_gone((uint64_t)body.vb);
	if (qk.now.n || qk.ready || qkd_picture((int64_t)now_ns()))
		printf("a mesh that is gone is drawn\n"), fails++;
	printf("%u places of the body, %u of the laser, %u of the dot, %u behind a panel: %s\n", hits[0], hits[1], hits[2], behind, fails ? "FAILED" : "ok");
	return fails != 0;
}
