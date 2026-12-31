// quest1_ctrls_draw: the controllers and their laser drawn by the layer at each of the panels' vsyncs, for Monado to put over vrcompositor's frames
// (quest1_ctrls.c says why, and what is drawn). Part of quest1_compose.c (included at its end, after quest1_live.c: one translation unit with
// quest1_compat.c).
//
// A thread wakes a little before each of Monado's ticks. It takes the newest pose of each hand and of the head, predicted for the moment
// that the panels show the picture; draws the parts of vrcompositor's last frame there, with its meshes and textures; and gives the picture to Monado
// with a sync file, as quest1_live.c does the stream's. On the same queue, which has the GPU's top ring: behind vrcompositor's work it would come when that is
// done. Before the stream's picture, whose copy ends as the warp begins: the two then interrupt the rings below once, not twice (each time costs
// these 0.5 ms, docs/performance.md 2026-12-25).
//
// Both eyes are in one buffer, half 0 above half 1, as large as vrcompositor's, so the controllers are as sharp as before.
//
// It has to cost next to nothing: with the room view, the warp and the stream's copy leave 1.5 ms of a period at 104 Hz. The first one took 2.1 ms, none of it for
// the controllers: a million pixels cleared are 0.6. So the colour is cleared only in the squares where that buffer still holds something; the depth hardly
// ever, as each picture has a slice of its range nearer than the last one's (q1k_slice); and a pass goes no further than its eye's squares. And when it is
// too much all the same, they give way: the stream comes first (q1k_give).

#include "../steamvr-quest1/quest1_hmd_pose.h"
#include "quest1_ctrls_draw_spv.h"

#define QKD_OLD_NS 700000000ull    //!< no frame of vrcompositor's with them for so long: none are drawn (it may have 2 a second for a moment)
#define QKD_IDLE_NS 10000000000ull //!< and after so long the buffers go
#define QKD_PIPES 12
#define QKD_SETS 32

static struct
{
	pthread_mutex_t use; //!< held while the GPU reads vrcompositor's meshes and textures, or the thread uses the swapchain: who destroys one waits for it
	bool started, gone;  //!< gone: the device was destroyed
	struct device *d;
	VkQueue queue;
	VkCommandPool pool;
	VkCommandBuffer cb;
	VkFence fence;
	VkSemaphore done;
	VkQueryPool times;
	VkRenderPass rp;
	VkDescriptorSetLayout dsl;
	VkPipelineLayout pl;
	VkSampler smp;
	VkDescriptorPool sets;
	struct
	{
		_Atomic uint64_t view; //!< (written with `use` held)
		VkDescriptorSet set;
	} set[QKD_SETS];
	unsigned nset;
	struct
	{
		struct qk_look look;
		VkPipeline pipe;
	} pipe[QKD_PIPES];
	unsigned npipe;
	// the buffers, of the swapchain `sc`
	struct qd_swapchain *sc;
	struct
	{
		AHardwareBuffer *ahb;
		VkImage img;
		VkDeviceMemory mem;
		VkImageView view;
		VkFramebuffer fb;
		int fd;
		uint32_t stride_px;
		bool ubwc;
		int sent_sock;             //!< Monado has it, on socket sent_sock - 1
		struct qer_cells held[2];  //!< where it holds something
	} b[Q1D_CTRLS_BUFS];
	uint32_t w, h; //!< of one eye
	VkImage depth;
	VkDeviceMemory depth_mem;
	VkImageView depth_view;
	bool depth_new;     //!< in no layout yet
	unsigned slice;     //!< pictures since its last clear
	int slice_way;      //!< q1k_slice_way of those
	uint64_t used_ns, failed_ns;
	_Atomic uint32_t lent;    //!< the buffers that Monado has, or that are drawn into: a bit each
	// the last seconds'
	unsigned pictures, waited, missed, yielded;
	float gpu_ms, lead_ms;    //!< averages
	uint64_t gpu, age, log_ns;
} qkd = {PTHREAD_MUTEX_INITIALIZER};

//! There is a descriptor set for this view (qkd_set). Without the lock: a picture holds it for as long as the GPU takes
static bool qkd_has_set(uint64_t view)
{
	for (unsigned i = 0; i < QKD_SETS; i++)
		if (atomic_load(&qkd.set[i].view) == view)
			return view != 0;
	return false;
}

//! A buffer or a view of vrcompositor's is written again, or goes: not while the GPU reads it here, and no more after it.
//! A view's set outlives the frames that had it. Until 2026-12-26 it was only looked for when the last frames read the view: SteamVR loads the
//! laser again each time its dashboard opens, and drops the old one after frames without a laser. Its set stayed, for a texture that was gone, and
//! was taken for the next one that got the same handle: the laser was there every other time (seen by the owner).
static void qkd_gone(uint64_t handle)
{
	if (!qkd.started || (!(atomic_load(&qk_reads) & qk_bit(handle)) && !qkd_has_set(handle)))
		return;
	bool ours = false;
	pthread_mutex_lock(&qk.lock);
	for (uint32_t i = 0; i < qk.now.n && !ours; i++)
		ours = qk.now.p[i].vb == handle || qk.now.p[i].ib == handle || qk.now.p[i].view == handle;
	for (uint32_t i = 0; i < qk.now.covers && !ours; i++)
		ours = qk.now.c[i].vb == handle || qk.now.c[i].ib == handle || qk.now.c[i].view == handle;
	if (ours) {
		qk.now.n = 0;
		qk.ready = false;
	}
	pthread_mutex_unlock(&qk.lock);
	pthread_mutex_lock(&qkd.use);
	for (unsigned i = 0; i < qkd.nset; i++)
		if (qkd.set[i].view == handle)
			qkd.set[i].view = 0; // (its place is used again when all are taken: qkd_set)
	pthread_mutex_unlock(&qkd.use);
}

//! Fence thread: Monado reads buffer i no more.
static void qkd_released(uint32_t i) { atomic_fetch_and(&qkd.lent, ~(1u << i)); }

//! A new connection to Monado, sc->mutex held: it has none of the buffers, and they go to it again.
static void qkd_mon_connected(void)
{
	for (int i = 0; i < Q1D_CTRLS_BUFS; i++)
		qkd.b[i].sent_sock = 0;
	atomic_store(&qkd.lent, 0);
}

#define QKD(n) ((PFN_vk##n)d->gdpa(d->handle, "vk" #n))

static bool qkd_init(void)
{
	if (qkd.pl)
		return true;
	if (qkd.failed_ns)
		return false;
	struct device *d = qkd.d;
	const VkDevice device = d->handle;
	qkd.failed_ns = 1; // (once)
	QKD(GetDeviceQueue)(device, d->q0_family, 1, &qkd.queue);
	const VkCommandPoolCreateInfo cp = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, d->q0_family};
	const VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VkResult r = QKD(CreateCommandPool)(device, &cp, NULL, &qkd.pool);
	if (r == VK_SUCCESS)
		r = d->CreateFence(device, &fc, NULL, &qkd.fence);
	const VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, qkd.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	if (r == VK_SUCCESS)
		r = d->AllocateCommandBuffers(device, &ca, &qkd.cb);
	const VkExportSemaphoreCreateInfo ex = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, NULL, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
	const VkSemaphoreCreateInfo se = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &ex, 0};
	if (r == VK_SUCCESS)
		r = d->GetSemaphoreFdKHR ? d->CreateSemaphore(device, &se, NULL, &qkd.done) : VK_ERROR_EXTENSION_NOT_PRESENT;
	const VkQueryPoolCreateInfo qc = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_TIMESTAMP, 2, 0};
	if (QKD(CreateQueryPool)(device, &qc, NULL, &qkd.times) != VK_SUCCESS)
		qkd.times = VK_NULL_HANDLE;
	// what is drawn over stays, what has to go is cleared by hand
	const VkAttachmentDescription att[2] = {
	    {0, VK_FORMAT_R8G8B8A8_SRGB, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	     VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL},
	    {0, VK_FORMAT_D24_UNORM_S8_UINT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_LOAD,
	     VK_ATTACHMENT_STORE_OP_STORE, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
	     VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
	const VkAttachmentReference cr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, zr = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
	const VkSubpassDescription sub = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &cr, NULL, &zr, 0, NULL};
	const VkSubpassDependency dep[2] = {
	    {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
	     VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, 0},
	    {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
	     VK_ACCESS_MEMORY_READ_BIT, 0}};
	const VkRenderPassCreateInfo rc = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 2, att, 1, &sub, 2, dep};
	if (r == VK_SUCCESS)
		r = d->CreateRenderPass(device, &rc, NULL, &qkd.rp);
	const VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
	const VkDescriptorSetLayoutCreateInfo dc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &b};
	if (r == VK_SUCCESS)
		r = d->CreateDescriptorSetLayout(device, &dc, NULL, &qkd.dsl);
	const VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, QKD_SETS};
	const VkDescriptorPoolCreateInfo pc = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, QKD_SETS, 1, &ps};
	if (r == VK_SUCCESS)
		r = QKD(CreateDescriptorPool)(device, &pc, NULL, &qkd.sets);
	VkSamplerCreateInfo sc = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	sc.magFilter = sc.minFilter = VK_FILTER_LINEAR;
	sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sc.maxLod = VK_LOD_CLAMP_NONE;
	if (r == VK_SUCCESS)
		r = QKD(CreateSampler)(device, &sc, NULL, &qkd.smp);
	const VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof(float)};
	const VkPipelineLayoutCreateInfo plc = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &qkd.dsl, 1, &pr};
	if (r == VK_SUCCESS)
		r = d->CreatePipelineLayout(device, &plc, NULL, &qkd.pl);
	qkd.failed_ns = 0;
	if (r != VK_SUCCESS) {
		qkd.pl = VK_NULL_HANDLE;
		qkd.failed_ns = now_ns();
	}
	LOG("the controllers: on the layer's queue: %d\n", r);
	return r == VK_SUCCESS;
}

//! The layer's pipeline that puts its result into the picture as `look` says. VK_NULL_HANDLE: none can be made
static VkPipeline qkd_pipe(const struct qk_look *look)
{
	for (unsigned i = 0; i < qkd.npipe; i++)
		if (memcmp(&qkd.pipe[i].look, look, sizeof(*look)) == 0)
			return qkd.pipe[i].pipe;
	if (qkd.npipe == QKD_PIPES)
		return VK_NULL_HANDLE;
	struct device *d = qkd.d;
	const VkShaderModuleCreateInfo mc[2] = {{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(ctrls_vert), ctrls_vert},
	                                        {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(ctrls_frag), ctrls_frag}};
	VkShaderModule m[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
	VkResult r = QKD(CreateShaderModule)(d->handle, &mc[0], NULL, &m[0]);
	if (r == VK_SUCCESS)
		r = QKD(CreateShaderModule)(d->handle, &mc[1], NULL, &m[1]);
	const VkPipelineShaderStageCreateInfo st[2] = {
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, m[0], "main", NULL},
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, m[1], "main", NULL}};
	const VkVertexInputBindingDescription vb = {0, look->stride, VK_VERTEX_INPUT_RATE_VERTEX};
	const VkVertexInputAttributeDescription va[2] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, look->uv_at}};
	const VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, NULL, 0, 1, &vb, 2, va};
	const VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	const VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1};
	VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	rs.cullMode = look->cull;
	rs.frontFace = look->front;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineDepthStencilStateCreateInfo zs = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	zs.depthTestEnable = look->z_test;
	zs.depthWriteEnable = look->z_write;
	zs.depthCompareOp = look->z_op;
	const VkPipelineColorBlendAttachmentState ba = {look->blend, look->src, look->dst, VK_BLEND_OP_ADD, look->src_a, look->dst_a, VK_BLEND_OP_ADD, look->hides ? 0 : 0xf};
	VkPipelineColorBlendStateCreateInfo bs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	bs.attachmentCount = 1;
	bs.pAttachments = &ba;
	const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	const VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
	VkGraphicsPipelineCreateInfo gp = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
	gp.stageCount = 2;
	gp.pStages = st;
	gp.pVertexInputState = &vi;
	gp.pInputAssemblyState = &ia;
	gp.pViewportState = &vp;
	gp.pRasterizationState = &rs;
	gp.pMultisampleState = &ms;
	gp.pDepthStencilState = &zs;
	gp.pColorBlendState = &bs;
	gp.pDynamicState = &ds;
	gp.layout = qkd.pl;
	gp.renderPass = qkd.rp;
	VkPipeline pipe = VK_NULL_HANDLE;
	if (r == VK_SUCCESS)
		r = d->CreateGraphicsPipelines(d->handle, VK_NULL_HANDLE, 1, &gp, NULL, &pipe);
	for (int k = 0; k < 2; k++)
		if (m[k])
			QKD(DestroyShaderModule)(d->handle, m[k], NULL);
	LOG("the controllers: a pipeline (vertices of %u bytes, cull %u, depth %u %u %u, blend %u: %u %u / %u %u): %d\n", look->stride, look->cull, look->z_test, look->z_write, look->z_op,
	    look->blend, look->src, look->dst, look->src_a, look->dst_a, r);
	qkd.pipe[qkd.npipe].look = *look;
	qkd.pipe[qkd.npipe++].pipe = r == VK_SUCCESS ? pipe : VK_NULL_HANDLE; // (one that cannot be made is not tried again)
	return qkd.pipe[qkd.npipe - 1].pipe;
}

//! A descriptor set for a texture of vrcompositor's. Call with qkd.use held, the GPU done with the last picture
static VkDescriptorSet qkd_set(uint64_t view)
{
	struct device *d = qkd.d;
	int at = -1;
	for (unsigned i = 0; i < qkd.nset; i++) {
		if (qkd.set[i].view == view)
			return qkd.set[i].set;
		if (!qkd.set[i].view)
			at = (int)i;
	}
	if (at < 0 && qkd.nset < QKD_SETS) {
		const VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, qkd.sets, 1, &qkd.dsl};
		if (QKD(AllocateDescriptorSets)(d->handle, &ai, &qkd.set[qkd.nset].set) == VK_SUCCESS)
			at = (int)qkd.nset++;
	}
	if (at < 0) {
		static unsigned next;
		at = (int)(next++ % QKD_SETS); // (more textures than places in one picture cannot be: QK_PARTS)
	}
	qkd.set[at].view = view;
	const VkDescriptorImageInfo ii = {qkd.smp, (VkImageView)view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	const VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, qkd.set[at].set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, NULL, NULL};
	QKD(UpdateDescriptorSets)(d->handle, 1, &w, 0, NULL);
	return qkd.set[at].set;
}
_Static_assert(QK_PARTS + QK_COVERS <= QKD_SETS, "a set for each part");

//! All that belongs to the swapchain goes. Call with qkd.use held, sc->mutex too when Monado is to be told
static void qkd_free(bool tell)
{
	struct device *d = qkd.d;
	struct qd_swapchain *sc = qkd.sc;
	if (!sc)
		return;
	for (uint32_t k = 0; k < Q1D_CTRLS_BUFS; k++) {
		typeof(qkd.b[0]) *b = &qkd.b[k];
		if (tell && b->sent_sock && b->sent_sock == sc->mon_sock + 1) {
			struct q1d_msg m;
			memset(&m, 0, sizeof(m));
			m.type = Q1D_BUFFER;
			m.index = Q1D_CTRLS_BUFS_AT + k;
			m.half = Q1D_STREAM_HALF;
			m.stream.buf = -1;
			send(sc->mon_sock, &m, sizeof(m), MSG_NOSIGNAL);
		}
		if (b->fb)
			QKD(DestroyFramebuffer)(d->handle, b->fb, NULL);
		if (b->view)
			QKD(DestroyImageView)(d->handle, b->view, NULL);
		if (b->img)
			sc->DestroyImage(d->handle, b->img, NULL);
		if (b->mem)
			sc->FreeMemory(d->handle, b->mem, NULL);
		if (b->ahb)
			qs_ahb.release(b->ahb);
		memset(b, 0, sizeof(*b));
	}
	if (qkd.depth_view)
		QKD(DestroyImageView)(d->handle, qkd.depth_view, NULL);
	if (qkd.depth)
		sc->DestroyImage(d->handle, qkd.depth, NULL);
	if (qkd.depth_mem)
		sc->FreeMemory(d->handle, qkd.depth_mem, NULL);
	qkd.depth_view = VK_NULL_HANDLE, qkd.depth = VK_NULL_HANDLE, qkd.depth_mem = VK_NULL_HANDLE;
	qkd.sc = NULL;
	atomic_store(&qkd.lent, 0);
}

//! vkDestroySwapchainKHR, its threads stopped (qs_destroy)
static void qkd_swapchain_gone(const struct qd_swapchain *sc)
{
	if (!qkd.started)
		return;
	pthread_mutex_lock(&qkd.use);
	if (qkd.sc == sc)
		qkd_free(false);
	pthread_mutex_unlock(&qkd.use);
}

//! vkDestroyDevice: the thread has nothing to work with any more
static void qkd_device_gone(const struct device *d)
{
	if (!qkd.started || qkd.d != d)
		return;
	pthread_mutex_lock(&qkd.use);
	qkd.gone = true;
	pthread_mutex_unlock(&qkd.use);
}

//! Buffer k of the swapchain's, made when it is not there. Call with qkd.use held
static bool qkd_make(struct qd_swapchain *sc, uint32_t k)
{
	struct device *d = qkd.d;
	typeof(qkd.b[0]) *b = &qkd.b[k];
	if (b->fb)
		return true;
	if (qkd.failed_ns && now_ns() - qkd.failed_ns < QH_AGAIN_NS)
		return false;
	qkd.sc = sc;
	qkd.w = qs_scene_w, qkd.h = qs_scene_h;
	const uint32_t w = qkd.w, h = 2 * qkd.h;
	VkResult r = VK_SUCCESS;
	if (!qkd.depth) {
		const VkImageCreateInfo zi = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, {w, h, 1}, 1, 1,
		                              VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL,
		                              VK_IMAGE_LAYOUT_UNDEFINED};
		VkMemoryRequirements mr;
		r = QKD(CreateImage)(d->handle, &zi, NULL, &qkd.depth);
		if (r == VK_SUCCESS) {
			QKD(GetImageMemoryRequirements)(d->handle, qkd.depth, &mr);
			const VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, (uint32_t)__builtin_ctz(mr.memoryTypeBits)};
			r = QKD(AllocateMemory)(d->handle, &ma, NULL, &qkd.depth_mem);
		}
		if (r == VK_SUCCESS)
			r = QKD(BindImageMemory)(d->handle, qkd.depth, qkd.depth_mem, 0);
		const VkImageViewCreateInfo zv = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, qkd.depth, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, {0},
		                                  {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1}};
		if (r == VK_SUCCESS)
			r = d->CreateImageView(d->handle, &zv, NULL, &qkd.depth_view);
		qkd.depth_new = true;
		qkd.slice = 0;
	}
	const VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
	const VkImageFormatListCreateInfo fl = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, NULL, 2, formats};
	VkExternalMemoryImageCreateInfo emi = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &fl};
	emi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
	const VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &emi, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM,
	                               {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
	                               VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED};
	b->fd = -1;
	if (r == VK_SUCCESS)
		r = qs_import(sc, &ici, &b->ahb, &b->img, &b->mem, &b->fd, &b->stride_px, &b->ubwc);
	const VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, b->img, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_SRGB, {0},
	                                  {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	if (r == VK_SUCCESS)
		r = d->CreateImageView(d->handle, &vc, NULL, &b->view);
	const VkImageView both[2] = {b->view, qkd.depth_view};
	const VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, qkd.rp, 2, both, w, h, 1};
	if (r == VK_SUCCESS)
		r = QKD(CreateFramebuffer)(d->handle, &fc, NULL, &b->fb);
	for (int e = 0; e < 2; e++) { // (whatever the memory held)
		b->held[e] = qer_none();
		qer_add(&b->held[e], (struct qhr){0, 0, (int)qkd.w, (int)qkd.h}, (int)qkd.w, (int)qkd.h);
	}
	qkd.failed_ns = r == VK_SUCCESS ? 0 : now_ns();
	LOG("the controllers: buffer %u, %ux%u (%s): %d\n", k, w, h, b->ubwc ? "UBWC" : "linear", r);
	return r == VK_SUCCESS;
}

//! Where a pose of the head's (quest1_hmd_pose.h) is at `when`, q as w, x, y, z. False: none lately
static bool qkd_head(int64_t when, float q[4], float pos[3])
{
	static struct q1_hmd_pose *page;
	static uint64_t tried;
	const uint64_t now = now_ns();
	if (!page && (!tried || now - tried > 1000000000ull)) {
		tried = now;
		const int fd = open(Q1_HMD_POSE_PATH, O_RDWR | O_CLOEXEC);
		struct stat st;
		if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(*page)) {
			void *m = mmap(NULL, sizeof(*page), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
			page = m == MAP_FAILED ? NULL : m;
		}
		if (fd >= 0)
			close(fd);
	}
	if (page) // (the driver writes it for who reads it)
		__atomic_store_n(&page->layer_ns, (int64_t)now, __ATOMIC_RELAXED);
	struct q1_hmd_pose p;
	bool ok = false;
	for (int i = 0; page && i < 20 && !ok; i++) {
		const uint32_t s = __atomic_load_n(&page->seq, __ATOMIC_ACQUIRE);
		if (s & 1)
			continue;
		memcpy(&p, (const void *)page, sizeof(p));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		ok = __atomic_load_n(&page->seq, __ATOMIC_RELAXED) == s;
	}
	if (!ok || !p.valid || (int64_t)now - p.time_ns > 50000000)
		return false;
	struct q1_ctrl_pose h;
	memset(&h, 0, sizeof(h));
	h.at_ns = p.time_ns;
	for (int i = 0; i < 4; i++)
		h.q[i] = (float)p.q[i];
	for (int i = 0; i < 3; i++)
		h.pos[i] = (float)p.pos[i], h.vel[i] = (float)p.vel[i], h.ang[i] = (float)p.ang[i];
	q1_ctrl_ahead(&h, when, q, pos);
	return true;
}

//! Buffer k's picture, drawn for the head turned by q, to Monado; fd: its sync file (closed here). False: Monado is gone.
static bool qkd_send(struct qd_swapchain *sc, uint32_t k, const float q[4], const struct qer_cells at[2], bool moved, int fd)
{
	typeof(qkd.b[0]) *b = &qkd.b[k];
	struct q1d_msg m;
	memset(&m, 0, sizeof(m));
	m.stream.buf = -1;
	m.index = Q1D_CTRLS_BUFS_AT + k;
	pthread_mutex_lock(&sc->mutex);
	bool ok = sc->mon_sock >= 0;
	if (ok && b->sent_sock != sc->mon_sock + 1) {
		m.type = Q1D_BUFFER;
		m.half = Q1D_STREAM_HALF;
		m.width = qkd.w;
		m.height = 2 * qkd.h;
		m.stride_px = b->stride_px;
		m.ubwc = b->ubwc;
		ok = send(sc->mon_sock, &m, sizeof(m), MSG_NOSIGNAL) == (ssize_t)sizeof(m) && qs_ahb.send_handle(b->ahb, sc->mon_sock) == 0;
		b->sent_sock = ok ? sc->mon_sock + 1 : 0;
		m.half = m.width = m.height = m.stride_px = m.ubwc = 0;
	}
	if (ok) {
		m.type = Q1D_CTRLS;
		m.count = moved;
		m.pose[0] = q[1], m.pose[1] = q[2], m.pose[2] = q[3], m.pose[3] = q[0];
		for (int h = 0; h < 2; h++)
			memcpy(m.stream.half[h].cells, at[h].row, sizeof(m.stream.half[h].cells));
		union
		{
			struct cmsghdr h;
			char b[CMSG_SPACE(sizeof(int))];
		} c = {{0}};
		struct iovec io = {&m, sizeof(m)};
		struct msghdr mh = {.msg_iov = &io, .msg_iovlen = 1};
		if (fd >= 0) {
			mh.msg_control = &c;
			mh.msg_controllen = sizeof(c);
			c.h = (struct cmsghdr){.cmsg_len = CMSG_LEN(sizeof(int)), .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS};
			memcpy(CMSG_DATA(&c.h), &fd, sizeof(fd));
		}
		ok = sendmsg(sc->mon_sock, &mh, MSG_NOSIGNAL) == (ssize_t)sizeof(m);
	}
	pthread_mutex_unlock(&sc->mutex);
	if (fd >= 0)
		close(fd);
	return ok;
}

//! One picture, for the moment `shown` (CLOCK_MONOTONIC). Call with qkd.use held. False: none was made
static bool qkd_picture(int64_t shown)
{
	struct device *d = qkd.d;
	static struct qk_list l; // (this thread's)
	float eye[2][3];
	pthread_mutex_lock(&qk.lock);
	l = qk.now;
	memcpy(eye, qk.eye, sizeof(eye));
	pthread_mutex_unlock(&qk.lock);
	struct q1_ctrl_poses *t = qk_poses();
	struct q1_ctrl_pose pose[2];
	float hq[4], hp[3], head[12], hand[2][12];
	if (!l.n || !t || !qkd_head(shown, hq, hp))
		return false;
	q1_ctrl_mat(hq, hp, head);
	bool have[2];
	for (int k = 0; k < 2; k++) {
		have[k] = q1_ctrl_get(t, k, 0, &pose[k]) && pose[k].valid;
		if (have[k])
			q1_ctrl_at(&pose[k], shown, hand[k]);
	}
	static float was[2][12];
	bool moved = false;
	for (int k = 0; k < 2; k++)
		if (have[k]) {
			moved |= memcmp(was[k], hand[k], sizeof(was[k])) != 0;
			memcpy(was[k], hand[k], sizeof(was[k]));
		}
	pthread_mutex_lock(&qs_twin_lock);
	struct qd_swapchain *sc = qs_direct_scs[0];
	pthread_mutex_unlock(&qs_twin_lock);
	if (!sc || sc->mon_sock < 0 || (qkd.sc && (qkd.sc != sc || qkd.w != qs_scene_w || qkd.h != qs_scene_h)))
		return false;
	// a buffer that Monado does not read: of those there are, before one more is made
	int k = -1;
	const uint32_t lent = atomic_load(&qkd.lent);
	for (int i = 0; i < Q1D_CTRLS_BUFS && k < 0; i++)
		if (!(lent & (1u << i)) && qkd.b[i].fb)
			k = i;
	for (int i = 0; i < Q1D_CTRLS_BUFS && k < 0; i++)
		if (!(lent & (1u << i)) && qkd_make(sc, (uint32_t)i))
			k = i;
	if (k < 0) {
		qkd.waited++;
		return false;
	}
	typeof(qkd.b[0]) *b = &qkd.b[k];
	// where each part goes
	static float clip[QK_PARTS][2][16];
	static bool drawn[QK_PARTS][2];
	const int w = (int)qkd.w, h = (int)qkd.h;
	struct qer_cells at[2] = {qer_none(), qer_none()};
	// the lasers as long as they are now, each dot where its own ends
	float dot_at[2][3], share[2] = {1, 1};
	bool dotted[2] = {false, false};
	for (uint32_t i = 0; i < l.n; i++)
		for (uint32_t j = 0; l.p[i].kind == QK_DOT && j < l.n; j++) {
			const int s = l.p[i].hand;
			float beam[12];
			if (l.p[j].kind != QK_BEAM || l.p[j].hand != s || !have[s])
				continue;
			q1k_mul(hand[s], l.p[j].model, beam);
			dotted[s] = q1k_beam(beam, l.p[i].model, &share[s], dot_at[s]);
		}
	for (uint32_t i = 0; i < l.n; i++) {
		struct qk_part *p = &l.p[i];
		if (p->kind == QK_BEAM)
			p->model[2] *= share[p->hand], p->model[6] *= share[p->hand], p->model[10] *= share[p->hand];
		else if (p->kind == QK_DOT && dotted[p->hand])
			p->model[3] = dot_at[p->hand][0], p->model[7] = dot_at[p->hand][1], p->model[11] = dot_at[p->hand][2];
	}
	static const float still[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
	for (uint32_t i = 0; i < l.n; i++) {
		const struct qk_part *p = &l.p[i];
		float ray[12];
		const bool face = p->kind == QK_BEAM && have[p->hand] && q1k_seen(head, (const float[3]){0, 0, 0}, hand[p->hand], p->model, ray) && q1k_in_face(ray, eye);
		if (face)
			qk_face("the layer's picture", ray);
		for (int e = 0; e < 2; e++) {
			float u[48] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, rect[4];
			drawn[i][e] = !face && have[p->hand] && q1k_seen(head, eye[e], p->kind == QK_DOT ? still : hand[p->hand], p->model, u);
			memcpy(u + 32, l.proj[e], 16 * sizeof(float));
			drawn[i][e] = drawn[i][e] && q1k_clip(l.proj[e], u, clip[i][e]) && qbd_rect(u, p->lo, p->hi, rect);
			if (drawn[i][e]) {
				const struct qer_cells c = qbd_cells(u, p->lo, p->hi, rect);
				qer_or(&at[e], &c);
			}
		}
	}
	// what hides some of them: their depth alone, first, a little further away than it is (QK_COVER_BACK). Its place in the view stays: it is moved from the eye
	static float hide[QK_COVERS][2][16];
	bool hides[QK_COVERS][2];
	for (uint32_t i = 0; i < l.covers; i++)
		for (int e = 0; e < 2; e++) {
			float u[12];
			hides[i][e] = q1k_seen(head, eye[e], still, l.c[i].model, u);
			for (int r = 0; r < 12; r++)
				u[r] *= QK_COVER_BACK;
			hides[i][e] = hides[i][e] && q1k_clip(l.proj[e], u, hide[i][e]);
		}
	if (!qer_count(&at[0]) && !qer_count(&at[1])) { // (none of them in view: no work for the GPU, neither here nor in the warp)
		atomic_fetch_or(&qkd.lent, 1u << k);
		const bool told = qkd_send(sc, (uint32_t)k, hq, at, moved, -1);
		if (!told)
			qkd_released((uint32_t)k);
		qkd.used_ns = now_ns();
		return told;
	}
	static PFN_vkCmdBeginRenderPass begin;
	static PFN_vkCmdEndRenderPass end;
	static PFN_vkCmdClearAttachments clear;
	static PFN_vkCmdBindPipeline bind;
	static PFN_vkCmdSetViewport viewport;
	static PFN_vkCmdSetScissor scissor;
	static PFN_vkCmdPushConstants push;
	static PFN_vkCmdBindVertexBuffers vertices;
	static PFN_vkCmdBindIndexBuffer indices;
	static PFN_vkCmdBindDescriptorSets sets;
	static PFN_vkCmdDrawIndexed draw;
	static PFN_vkEndCommandBuffer cb_end;
	static PFN_vkCmdWriteTimestamp stamp;
	static PFN_vkCmdResetQueryPool reset;
	if (!cb_end) {
		begin = QKD(CmdBeginRenderPass), end = QKD(CmdEndRenderPass), clear = QKD(CmdClearAttachments), bind = QKD(CmdBindPipeline);
		viewport = QKD(CmdSetViewport), scissor = QKD(CmdSetScissor), push = QKD(CmdPushConstants), vertices = QKD(CmdBindVertexBuffers);
		indices = QKD(CmdBindIndexBuffer), sets = QKD(CmdBindDescriptorSets), draw = QKD(CmdDrawIndexed);
		stamp = QKD(CmdWriteTimestamp), reset = QKD(CmdResetQueryPool), cb_end = QKD(EndCommandBuffer);
	}
	const VkCommandBuffer cb = qkd.cb;
	const VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
	d->BeginCommandBuffer(cb, &bi);
	if (qkd.times) {
		reset(cb, qkd.times, 0, 2);
		stamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qkd.times, 0);
	}
	int side = 0; // which way is nearer, for all of them; 0: they do not agree
	for (uint32_t i = 0; i < l.n; i++) {
		const int s = l.p[i].look.z_test || l.p[i].look.z_write ? q1k_slice_way(l.p[i].look.z_op) : 0;
		side = !l.p[i].look.z_test && !l.p[i].look.z_write ? side : !s || (side && s != side) ? 2 : side == 2 ? 2 : s;
	}
	const bool sliced = side == 1 || side == -1;
	const bool depth_clear = !sliced || side != qkd.slice_way || qkd.slice % Q1K_SLICES == 0;
	qkd.slice = depth_clear ? 0 : qkd.slice;
	qkd.slice_way = sliced ? side : 0;
	float z0 = 0, z1 = 1;
	if (sliced)
		q1k_slice(qkd.slice, side, &z0, &z1);
	qkd.slice++;
	pthread_mutex_lock(&qer.lock);
	const VkClearValue far = sliced ? (VkClearValue){.depthStencil = {side > 0 ? 1.0f : 0.0f, 0}} : qer.depth;
	pthread_mutex_unlock(&qer.lock);
	const VkClearAttachment none = {VK_IMAGE_ASPECT_COLOR_BIT, 0, {.color = {.float32 = {0, 0, 0, 0}}}};
	const VkClearAttachment deep = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, far};
	if (qkd.depth_new) {
		qkd.depth_new = false;
		const VkImageMemoryBarrier zb = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
		                                 VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, qkd.depth,
		                                 {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1}};
		QKD(CmdPipelineBarrier)(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, 0, NULL, 0, NULL, 1, &zb);
	}
	uint8_t tests = VK_COMPARE_OP_ALWAYS; // how a model's depth is compared
	for (uint32_t i = 0; i < l.n; i++)
		if (l.p[i].kind == QK_MODEL && l.p[i].look.z_test)
			tests = l.p[i].look.z_op;
	// a pass for each eye, over what it touches of it
	VkPipeline bound = VK_NULL_HANDLE;
	for (int e = 0; e < 2; e++) {
		struct qer_cells old = b->held[e], c = old;
		qer_or(&c, &at[e]);
		struct qhr whole = {0, 0, 0, 0}, r[32];
		for (unsigned n; (n = qer_take(&c, w, h, r, 32)) > 0;)
			for (unsigned i = 0; i < n; i++)
				whole = qhr_none(whole) ? r[i] : qhr_union(whole, r[i]);
		b->held[e] = at[e];
		if (depth_clear) // (all of it that this eye has: the next pictures' squares are elsewhere)
			whole = (struct qhr){0, 0, w, h};
		if (qhr_none(whole))
			continue;
		const VkRenderPassBeginInfo ri = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, qkd.rp, b->fb,
		                                  {{whole.x0, whole.y0 + e * h}, {(uint32_t)(whole.x1 - whole.x0), (uint32_t)(whole.y1 - whole.y0)}}, 0, NULL};
		begin(cb, &ri, VK_SUBPASS_CONTENTS_INLINE);
		if (depth_clear) {
			const VkClearRect all = {{{0, e * h}, {(uint32_t)w, (uint32_t)h}}, 0, 1};
			clear(cb, 1, &deep, 1, &all);
		}
		for (unsigned n; (n = qer_take(&old, w, h, r, 32)) > 0;) {
			VkClearRect cr[32];
			for (unsigned i = 0; i < n; i++)
				cr[i] = (VkClearRect){{{r[i].x0, r[i].y0 + e * h}, {(uint32_t)(r[i].x1 - r[i].x0), (uint32_t)(r[i].y1 - r[i].y0)}}, 0, 1};
			clear(cb, 1, &none, n, cr);
		}
		// (row 0 at the top of the view, as vrcompositor's viewport has it)
		const VkViewport v = {0, (float)((e + 1) * h), (float)w, (float)-h, z0, z1};
		const VkRect2D area = {{0, e * h}, {(uint32_t)w, (uint32_t)h}};
		viewport(cb, 0, 1, &v);
		const VkRect2D near = {{whole.x0, whole.y0 + e * h}, {(uint32_t)(whole.x1 - whole.x0), (uint32_t)(whole.y1 - whole.y0)}};
		scissor(cb, 0, 1, l.covers ? &near : &area);
		for (uint32_t i = 0; i < l.covers + l.n; i++) {
			const bool cover = i < l.covers;
			const uint32_t of = cover ? i : i - l.covers;
			const struct qk_part *p = cover ? &l.c[of] : &l.p[of];
			struct qk_look look = p->look;
			if (cover) { // (against the depth that the controllers go by)
				look.cull = VK_CULL_MODE_NONE, look.blend = 0, look.z_test = look.z_write = 1, look.z_op = tests;
				look.src = look.dst = look.src_a = look.dst_a = 0;
			}
			const VkPipeline pipe = (cover ? hides[of][e] : drawn[of][e]) ? qkd_pipe(&look) : VK_NULL_HANDLE;
			const VkDescriptorSet set = pipe ? qkd_set(p->view) : VK_NULL_HANDLE;
			if (cover && hides[of][e] && !pipe)
				atomic_store(&qk_no_covers, true);
			if (!set)
				continue;
			if (pipe != bound)
				bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
			bound = pipe;
			float pc[32];
			memcpy(pc, cover ? hide[of][e] : clip[of][e], 16 * sizeof(float));
			memcpy(pc + 16, p->colour, sizeof(p->colour));
			memcpy(pc + 20, p->uv, sizeof(p->uv));
			memcpy(pc + 24, p->how, sizeof(p->how));
			memcpy(pc + 28, p->fade, sizeof(p->fade));
			const VkBuffer vb = (VkBuffer)p->vb;
			const VkDeviceSize off = p->vb_off;
			sets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qkd.pl, 0, 1, &set, 0, NULL);
			vertices(cb, 0, 1, &vb, &off);
			indices(cb, (VkBuffer)p->ib, p->ib_off, (VkIndexType)p->index_type);
			push(cb, qkd.pl, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), pc);
			draw(cb, p->n, 1, p->first, p->base, 0);
		}
		end(cb);
	}
	if (qkd.times)
		stamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qkd.times, 1);
	cb_end(cb);
	const VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb, 1, &qkd.done};
	pthread_mutex_lock(&d->queue_mutex);
	VkResult r = d->QueueSubmit(qkd.queue, 1, &si, qkd.fence);
	pthread_mutex_unlock(&d->queue_mutex);
	if (r != VK_SUCCESS) {
		static int logged;
		if (logged++ < 4)
			LOG("the controllers: their picture failed (%d)\n", r);
		return false;
	}
	int fd = -1;
	const VkSemaphoreGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, NULL, qkd.done, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
	const bool ahead = d->GetSemaphoreFdKHR(d->handle, &gi, &fd) == VK_SUCCESS;
	atomic_fetch_or(&qkd.lent, 1u << k);
	bool sent = ahead && qkd_send(sc, (uint32_t)k, hq, at, moved, fd);
	do { // (however long: it reads vrcompositor's meshes)
		r = d->WaitForFences(d->handle, 1, &qkd.fence, VK_TRUE, 1000000000ull);
	} while (r == VK_TIMEOUT);
	d->ResetFences(d->handle, 1, &qkd.fence);
	uint64_t ts[2];
	if (qkd.times && d->GetQueryPoolResults(d->handle, qkd.times, 0, 2, sizeof(ts), ts, sizeof(ts[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
		qkd.gpu_ms += ((float)(ts[1] - ts[0]) * 52.0833e-6f - qkd.gpu_ms) / 16; // (the 540's clock: 19.2 MHz)
	if (!ahead) { // (its signal is not taken: it cannot be given again)
		static int logged;
		if (!logged++)
			LOG("the controllers: no sync file from the driver: vrcompositor draws them\n");
		qkd.failed_ns = now_ns();
		atomic_store(&qk_is_off, true);
	}
	if (!sent) {
		qkd_released((uint32_t)k);
		return false;
	}
	qkd.used_ns = now_ns();
	return true;
}

//! How long before Monado's tick the picture is begun: so that it is done when the stream's picture, which comes next on the queue, is submitted
static int64_t qkd_lead(void)
{
	const float ms = qkd.gpu_ms + (ql_live() ? ql.lead_ms : 0) + 0.3f; // (no stream: until just before the tick)
	return (int64_t)(fminf(5.0f, fmaxf(1.5f, ms)) * 1e6f);
}

static void *qkd_thread(void *arg)
{
	(void)arg;
	pthread_setname_np(pthread_self(), "q1 ctrls");
	// (by the kernel's own call: see ql_thread)
	const struct sched_param sp = {.sched_priority = Q1_RT_MAX + 1};
	const long err = syscall(SYS_sched_setscheduler, 0, SCHED_RR, &sp);
	LOG("the controllers' thread: SCHED_RR %d: %s\n", sp.sched_priority, err ? strerror(errno) : "ok");
	int64_t last = 0; // the tick of the last picture
	struct q1k_give give = {0};
	for (;;) {
		int64_t vs, per;
		const uint64_t now = now_ns();
		// (none while vrcompositor draws them because of something in front: until just before it may leave them out again)
		if (ns_since(&qk_wanted_ns) > QKD_OLD_NS || ns_since(&qk_hold_ns) < QK_HOLD_NS - 60000000ull || !q1k_may(qs_streaming(), ql_live()) || !qd_ctrls_shown() || atomic_load(&qk_is_off) || !qd_real_vsync(&vs, &per) ||
		    (int64_t)now - vs > 100000000) { // (no vsyncs: the panels are off)
			last = 0;
			give.counted = false;
			pthread_mutex_lock(&qkd.use);
			struct qd_swapchain *sc = qkd.sc;
			if (sc && !qkd.gone && now - qkd.used_ns > QKD_IDLE_NS) { // ~50 MB
				pthread_mutex_lock(&sc->mutex);
				qkd_free(true);
				pthread_mutex_unlock(&sc->mutex);
				LOG("the controllers: none for %llu s: their buffers freed\n", QKD_IDLE_NS / 1000000000ull);
			}
			pthread_mutex_unlock(&qkd.use);
			nanosleep(&(struct timespec){0, 20000000}, NULL);
			continue;
		}
		// the next tick that is far enough away, and is not the last one's
		const int64_t lead = qkd_lead(), off = vs - qd_tick_lead();
		int64_t tick = off + ((int64_t)now + lead - off + per - 1) / per * per;
		if (last && tick - last < per / 2)
			tick += per;
		qkd.missed += last && tick - last > per * 3 / 2;
		last = tick;
		const int64_t at = tick - lead;
		const struct timespec until = {at / 1000000000, at % 1000000000};
		while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, NULL) == EINTR)
			;
		struct q1_ctrl_poses *t = qk_poses();
		if (t) { // (the driver has the next pose ready for then)
			__atomic_store_n(&t->reader_ns, at, __ATOMIC_RELAXED);
			__atomic_store_n(&t->next_ns, at + per, __ATOMIC_RELAXED);
		}
		// does the stream leave room for it?
		static _Atomic uint64_t gave_ns;
		uint32_t warp_us, late;
		qd_warp_said(&warp_us, &late);
		const bool did = give.gives;
		// (no picture of theirs yet: about what one takes, or the room view would have them for a moment)
		const float left = (float)per * 1e-6f - (float)warp_us * 1e-3f - (ql_live() ? ql.gpu_ms : 0) - (qkd.gpu_ms > 0 ? qkd.gpu_ms : 1.0f);
		const bool gives = q1k_give_look(&give, left, late, (float)per * 1e-6f, now_ns());
		if (gives != did) {
			LOG("the controllers: %s, after %.1f s (%.1f ms of a vsync left, %.1f late commits a second without them)\n",
			    gives ? give.asking ? "commits come late: vrcompositor draws them for a moment, to see whether these are why" : "no room for them beside the stream: vrcompositor draws them" : "a picture each vsync again",
			    gave_ns ? (double)ns_since(&gave_ns) / 1e9 : 0.0, give.room, give.usual);
			gave_ns = now_ns();
		}
		atomic_store(&qk_gives, gives);
		// (gone from here only once vrcompositor's frames have them again)
		if (gives && now_ns() - gave_ns > 300000000ull) {
			qkd.yielded++;
			continue;
		}
		pthread_mutex_lock(&qkd.use);
		const bool ok = !qkd.gone && qkd_init() && qkd_picture(tick + qd_tick_lead() - per + qd_shown_after());
		pthread_mutex_unlock(&qkd.use);
		if (ok) {
			atomic_store(&qk_shown_ns, now_ns());
			qkd.pictures++;
		}
		if (now - qkd.log_ns > 10000000000ull) {
			if (qkd.log_ns && qkd.pictures)
				LOG("the controllers: %.1f pictures a second, begun %.2f ms before Monado's tick, the GPU at each %.2f ms; %u vsyncs passed over, %u left to the stream, %u without a buffer\n",
				    qkd.pictures / ((now - qkd.log_ns) / 1e9), lead / 1e6, qkd.gpu_ms, qkd.missed, qkd.yielded, qkd.waited);
			qkd.log_ns = now;
			qkd.pictures = qkd.missed = qkd.waited = qkd.yielded = 0;
		}
	}
	return NULL;
}

//! A frame of vrcompositor's over a stream had controllers in it (qk_submit)
static void qk_wanted(struct device *d)
{
	if (qkd.started || !d->second_queue)
		return;
	qkd.d = d;
	qkd.started = true;
	pthread_t t;
	if (pthread_create(&t, NULL, qkd_thread, NULL) == 0)
		pthread_detach(t);
	else
		qkd.started = false;
}
#undef QKD
