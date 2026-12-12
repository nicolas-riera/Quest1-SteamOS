// quest1_modifier_copy: vrlink's frames in vrcompositor: the RGBA copy of each NV12 frame and its output, set up.
// Part of quest1_modifier.c (included by it, in this order: one translation unit).

// --- vrlink's frames in vrcompositor: an RGBA copy of each NV12 frame
//
// vrcompositor draws a frame of vrlink in its distortion pass (here distort_ps_layered: the Frame's
// distort_ps_achromatic_se2, which would blend the inset in, is not used), through a plain view of the NV12 image and
// a separate sampler. The blob samples NV12 only through a YCbCr conversion, which takes an
// immutable combined sampler, so nothing came out (black, 2026-11-11). Here each of vrcompositor's NV12 images has an
// RGBA8 copy, whose views vrcompositor gets instead of NV12 ones, filled right after vrcompositor's barrier on the NV12
// image, which comes each frame before its distortion pass reads it. The copy holds RGB (BT.709, full range):
// vrcompositor shows what it samples as it is, and raw YCbCr (R = Cr, G = Y, B = Cb) came out magenta.
// vrcompositor reads each eye's wide view only, so the copy goes on to an output at its eye buffers' size where each
// wide view gets its foveated inset blended in (nv12_inset.frag, the insets' places from vrlink: quest1_views.h).
// Without it the centre showed the wide view's, coded with few bits under the inset: blocks as soon as anything moved
// (user, 2026-11-12: "art abstrait"; sharp with it). It costs ~2.5 ms of GPU a frame (58-60 fps against ~69 with the
// dashboard open, panels forced on). Since 2026-12-03 the identity distortion pass blends the insets in itself, as
// Valve's shader for the Frame does (qcp_inset_in_distortion): the layer's one pass then copies the wide views and makes
// each inset smaller, to the size it is shown at, in the place of its own view (nv12_down.frag, qcp_tiles).
// The copies of a size share one memory, and their outputs are one image (qcp_out_get): each frame copies only the
// frame it then reads, after the reads of the frames before it (the passes' dependency), so one of each is all they
// need. vrlink shares 16 frame buffers: 16 copies of 16 MB each were made at once as the stream started, and the
// headset swapped hard (2026-11-12).

#include "quest1_nv12_spv.h"
#include "quest1_views.h"

enum { QCP_LEVELS = 3 }; //!< the copy and two halvings, for the inset that comes out smaller (see qcp_record)

static struct qnv_copy
{
	VkImage nv12; //!< vrcompositor's NV12 image
	VkImage img;  //!< the RGBA8 copy with its smaller levels, bound to the shared memory of its size
	VkImage out;  //!< what vrcompositor reads: the wide views with their insets, at its eye buffers' size (qcs.out)
	int mem;                   //!< the copy's memory (qcs.mem)
	VkImageView src, dst;      //!< the NV12 through the conversion, the copy as an attachment
	VkImageView all, out_view; //!< the copy with its levels, the output as an attachment
	VkFramebuffer fb, out_fb;
	VkDescriptorSet set, out_set;
	uint32_t w, h, ow, oh;
} qcp[128];
static atomic_int qcp_n;

static struct
{
	pthread_mutex_t lock;
	VkDevice device;
	bool tried, ok;
	uint64_t retry_ns; //!< after a failed setup: when the next one may be tried
	VkSamplerYcbcrConversion conv;
	VkSampler sampler;
	VkDescriptorSetLayout dsl;
	VkPipelineLayout pl;
	VkRenderPass rp;
	VkPipeline pipe;
	VkSampler sampler2; //!< the inset pass's: linear, with levels
	VkDescriptorSetLayout dsl2;
	VkPipelineLayout pl2;
	VkPipeline pipe2;
	VkRenderPass rp_out; //!< the output's render pass: qcs.rp, or its sRGB twin (qcp_srgb_out)
	VkPipelineLayout pl3; //!< the insets made smaller (nv12_down.frag): the copy's set, the inset in push constants
	VkPipeline pipe3;
	VkDescriptorPool pool;
	struct
	{
		VkDeviceMemory mem;
		VkDeviceSize size;
		uint32_t type;
		int users;
	} mem[4]; //!< the copies' and outputs' memories, one per size
	struct
	{
		uint32_t w, h;
		VkImage img;
		VkImageView view;
		VkFramebuffer fb;
		int mem, users;
	} out[4]; //!< the outputs, one per size, shared by the NV12 images of that size (qcp_out_get)
} qcs = {PTHREAD_MUTEX_INITIALIZER};

//! log2 of x >= 1 within 0.01 (0 below; the layer does without libm)
static float qcp_log2(float x)
{
	float e = 0;
	while (x >= 2.0f) {
		x *= 0.5f;
		e += 1.0f;
	}
	return x < 1.0f ? 0.0f : e + (x - 1.0f) * (1.4427f - 0.4427f * (x - 1.0f));
}

//! Whether vrcompositor takes the stream's frame as linear: with `steamvr/enableSimplifiedShaders` it draws through
//! its simplified (achromatic) distortion shaders, which sample the eye texture as linear light and encode it for
//! the display (2.2 ms of GPU a frame less than the full ones, docs/streaming.md "The distortion shader"); an RGBA8
//! output holding the stream's sRGB values then came out washed out. So the output is then an sRGB image, written
//! as linear light by nv12_inset.frag (LINEAR_OUT) and decoded by the sampler as vrcompositor reads it. Its own
//! format, not a view of another (mutable images lose UBWC compression: ~9 ms a frame, 2026-11-16). vrcompositor
//! reads the setting once at its start, as this is read once.
static bool qcp_srgb_out(void)
{
	static int v = -1;
	if (v >= 0)
		return v;
	v = 0;
	const char *home = getenv("HOME");
	char path[512];
	snprintf(path, sizeof(path), "%s/.local/share/Steam/config/steamvr.vrsettings", home ? home : "");
	FILE *f = fopen(path, "r");
	if (!f)
		return v;
	static char buf[65536];
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	const char *k = strstr(buf, "\"enableSimplifiedShaders\"");
	if (k) {
		k += strlen("\"enableSimplifiedShaders\"");
		while (*k == ' ' || *k == '\t' || *k == ':')
			k++;
		v = strncmp(k, "true", 4) == 0;
	}
	LOG("dma-buf: Steam Link VR frames for vrcompositor's %s shaders: %s output\n", v ? "simplified" : "full",
	    v ? "sRGB" : "RGBA8");
	return v;
}

static bool distort_is_identity(void); // quest1_compat_modules.c

//! Whether vrcompositor's distortion pass blends the insets in (2026-12-03): with the identity distortion
//! (distort_layered_identity.frag, which does it) and its full shaders. The copy is then the one image vrcompositor
//! reads (qcp_out_get, at the frame's size, the insets made smaller in it: qcp_tiles): no smaller levels, no output pass
//! (nv12_inset.frag), ~45 MB less, and the wide views resampled once instead of twice. Measured with the stream
//! simulator (tools/headset-dev/streamsim.cpp, dashboard shown, GPU at 710 MHz, 2026-12-03): vrcompositor 11.7 ->
//! 10.8 ms of GPU a frame (the layer's passes 2.6 -> 0.9 ms, the distortion pass 4.45 -> 5.25).
static bool qcp_inset_in_distortion(void)
{
	return !qcp_srgb_out() && distort_is_identity();
}

//! nv12_inset.frag's push constants
struct qcp_inset
{
	float place[4]; //!< the inset over the wide view, in the atlas (u1 <= u0: none)
	float view[4];  //!< the inset's own view
	float lod;
};

//! vrlink's shared views (quest1_views.h) in vrcompositor, mapped once vrlink made them; NULL before.
static const struct q1_views *qcp_views_map(void)
{
	static const struct q1_views *_Atomic v;
	static _Atomic uint64_t tried_ns;
	const struct q1_views *m = atomic_load(&v);
	if (m || strcmp(program_invocation_short_name, "vrcompositor") != 0) // (not test_modifier's frames)
		return m;
	uint64_t t = now_ns();
	if (t - atomic_load(&tried_ns) < 1000000000ull) // vrlink makes them at its first frame
		return NULL;
	atomic_store(&tried_ns, t);
	int fd = open(Q1_VIEWS_PATH, O_RDONLY | O_CLOEXEC);
	struct stat st;
	void *p = fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= (off_t)offsetof(struct q1_views, submit_flags)
	              ? mmap(NULL, sizeof(*m), PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;
	if (fd >= 0)
		close(fd);
	if (p == MAP_FAILED)
		return NULL;
	const struct q1_views *expected = NULL;
	if (!atomic_compare_exchange_strong(&v, &expected, (const struct q1_views *)p)) {
		munmap(p, sizeof(*m));
		return expected;
	}
	LOG("dma-buf: Steam Link VR's foveated insets from %s\n", Q1_VIEWS_PATH);
	return p;
}

//! When vrlink last said it runs (quest1_views.h), 0 if never.
static uint64_t qcp_vrlink_alive_ns(void)
{
	const struct q1_views *v = qcp_views_map();
	return v ? __atomic_load_n(&v->alive_ns, __ATOMIC_RELAXED) : 0;
}

//! Whether vrlink submitted its last picture, under 0.3 s ago, with the app's alpha blend (bit 19): the PC keys its frames
//! for the room view (quest1_views.h). A shim older than the flags leaves them at 0 (the views' file is shorter: the
//! rest of its page reads as zeros).
static bool qcp_stream_keyed(void)
{
	const struct q1_views *v = qcp_views_map();
	if (!v)
		return false;
	uint64_t t = __atomic_load_n(&v->submit_ns, __ATOMIC_ACQUIRE);
	return t && now_ns() - t < 300000000ull && (__atomic_load_n(&v->submit_flags, __ATOMIC_RELAXED) & 0x80000u);
}

//! nv12_down.frag's push constants
struct qcp_down
{
	float src[4]; //!< the inset's view in the frame
	float off[2]; //!< the taps' offset, in the frame's uv
};

static atomic_uint qcp_frame_w, qcp_frame_h; //!< the size of the stream's last frame copied for the distortion pass

//! Rows kept around each wide view in that copy: vrcompositor's bilinear reads at a wide view's edge take a row of the
//! view next to it, which must be the frame's own.
enum { QCP_EDGE = 2 };

//! The insets in the copy that vrcompositor reads (qcp_inset_in_distortion), per atlas half (0: the top one, vrlink's
//! left eye): each inset's view in the frame (uv), and its tile, x y w h in pixels. The inset views are read only made
//! smaller in that path, so each tile takes the place of its inset's own view, away from its edges (QCP_EDGE): the copy
//! keeps the frame's size and vrcompositor's coordinates. A tile is the inset's place over its wide view at the scale
//! of vrcompositor's eye buffers (1500x1664 over a 1024x1024 wide view: 1.5 times), so that the distortion pass reads
//! it about one texel a pixel (~1.8 times smaller than the inset was rendered); one that would not fit is made
//! smaller. False without insets.
static bool qcp_tiles(const struct q1_views *v, uint32_t w, uint32_t h, int32_t tile[2][4], float view[2][4])
{
	if (v->eyes != 2)
		return false;
	for (int e = 0; e < 2; e++) {
		const float *wd = v->wide[e], *r = v->inset[e];
		const int half = (wd[1] + wd[3]) * 0.5f < 0.5f ? 0 : 1;
		// the inset is the view just above its wide view, as large
		view[half][0] = wd[0], view[half][1] = wd[1] - (wd[3] - wd[1]), view[half][2] = wd[2], view[half][3] = wd[1];
		const float x0 = view[half][0] * (float)w, y0 = view[half][1] * (float)h, vw = (view[half][2] - view[half][0]) * (float)w,
		            vh = (view[half][3] - view[half][1]) * (float)h - 4 * QCP_EDGE;
		float tw = (r[2] - r[0]) * (float)w * 1.5f, th = (r[3] - r[1]) * (float)h * 1.5f;
		if (tw < 1 || th < 1 || vw < 1 || vh < 1 || y0 < 0)
			return false;
		float k = 1;
		if (tw * k > vw)
			k = vw / tw;
		if (th * k > vh)
			k = vh / th;
		tile[half][0] = (int32_t)x0;
		tile[half][1] = (int32_t)y0 + 2 * QCP_EDGE;
		tile[half][2] = (int32_t)(tw * k);
		tile[half][3] = (int32_t)(th * k);
	}
	return true;
}

// The views of the picture copied last (qsp_picture, from its own submit's entry in q1_poses), for everything that
// draws it after the copy: the copy's inset tiles, the distortion pass's insets, Monado's composition. 2026-12-08: the
// PC changes the insets' places as the headset's dashboard opens or closes (vrlink's submits say so ~0.8 s after the
// press), and the views were read where vrlink had last published them, at the copy, at the distortion pass's bind and
// at the submit: the one frame whose picture was drawn with the other picture's insets made the whole stream (and the
// PC's overlays in it) jump, at each open and each close (user, worn: "it spawns and despawns, the jump comes with
// it"); the same when the PC's compositor went back to the game after a freeze.
static pthread_mutex_t qcp_pic_views_lock = PTHREAD_MUTEX_INITIALIZER;
static struct q1_views qcp_pic_views;
static bool qcp_pic_views_set;

//! qsp_picture: the views of the picture just copied (eyes 2 when it has insets), or none known (v NULL: the last
//! published ones are used).
static void qcp_set_picture_views(const struct q1_views *v)
{
	static unsigned changes;
	pthread_mutex_lock(&qcp_pic_views_lock);
	const bool changed = v && qcp_pic_views_set &&
	                     (v->eyes != qcp_pic_views.eyes || memcmp(v->wide, qcp_pic_views.wide, sizeof(v->wide)) ||
	                      memcmp(v->inset, qcp_pic_views.inset, sizeof(v->inset)));
	qcp_pic_views_set = v != NULL;
	if (v)
		qcp_pic_views = *v;
	pthread_mutex_unlock(&qcp_pic_views_lock);
	if (changed && changes++ < 200) {
		time_t t = time(NULL);
		struct tm tm;
		localtime_r(&t, &tm);
		LOG("stream: %02d:%02d:%02d the pictures' insets moved (left eye's now %.3f %.3f %.3f %.3f)\n", tm.tm_hour,
		    tm.tm_min, tm.tm_sec, v->inset[0][0], v->inset[0][1], v->inset[0][2], v->inset[0][3]);
	}
}

static bool qcp_views_live(struct q1_views *out);

//! The views of the picture copied last (quest1_views.h), or false when it has none.
static bool qcp_views(struct q1_views *out)
{
	pthread_mutex_lock(&qcp_pic_views_lock);
	const bool set = qcp_pic_views_set;
	if (set)
		*out = qcp_pic_views;
	pthread_mutex_unlock(&qcp_pic_views_lock);
	return set ? out->eyes == 2 : qcp_views_live(out);
}

//! vrlink's views as it published them last (the newest submit's), or false when it published none: what the next
//! copy will most likely have (quest1_compose.c, qmc_want, before the copy).
static bool qcp_views_live(struct q1_views *out)
{
	const struct q1_views *v = qcp_views_map();
	if (!v)
		return false;
	for (int tries = 0; tries < 8; tries++) {
		uint32_t seq = __atomic_load_n(&v->seq, __ATOMIC_ACQUIRE);
		if (seq & 1)
			continue;
		memcpy(out, (const void *)v, sizeof(*out));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&v->seq, __ATOMIC_RELAXED) == seq)
			return out->eyes == 2;
	}
	return false;
}

//! Call with qcs.lock held: what a failed qcs_init made, destroyed, so that it can be tried again.
static void qcs_undo(struct device *d, VkDevice device)
{
#define QCS_DESTROY(fn, field)                                                                                         \
	do {                                                                                                           \
		if (qcs.field)                                                                                         \
			((PFN_vkDestroy##fn)d->gdpa(device, "vkDestroy" #fn))(device, qcs.field, NULL);                 \
		qcs.field = VK_NULL_HANDLE;                                                                            \
	} while (0)
	QCS_DESTROY(DescriptorPool, pool);
	QCS_DESTROY(Pipeline, pipe3);
	QCS_DESTROY(Pipeline, pipe2);
	QCS_DESTROY(Pipeline, pipe);
	QCS_DESTROY(PipelineLayout, pl3);
	QCS_DESTROY(PipelineLayout, pl2);
	QCS_DESTROY(PipelineLayout, pl);
	QCS_DESTROY(DescriptorSetLayout, dsl2);
	QCS_DESTROY(DescriptorSetLayout, dsl);
	QCS_DESTROY(Sampler, sampler2);
	QCS_DESTROY(Sampler, sampler);
	if (qcs.rp_out == qcs.rp)
		qcs.rp_out = VK_NULL_HANDLE; // the same render pass (no sRGB output)
	QCS_DESTROY(RenderPass, rp_out);
	QCS_DESTROY(RenderPass, rp);
	QCS_DESTROY(SamplerYcbcrConversion, conv);
#undef QCS_DESTROY
}

//! Call with qcs.lock held: the conversion, sampler, pipeline and pool, once per device. A setup that failed (memory
//! short as a stream starts, while Steam and SteamVR swap) is undone and tried again a second later at the earliest:
//! before 2026-12-12 one failure left the stream without pictures until vrcompositor restarted.
static bool qcs_init(struct device *d, VkDevice device)
{
	if (qcs.tried && (qcs.ok || now_ns() < qcs.retry_ns))
		return qcs.ok && qcs.device == device;
	qcs.tried = true;
	qcs.device = device;
	VkFormatFeatureFlags feat = 0;
	uint64_t xfmt = qnv_external_format(d, device, &feat);
	if (!xfmt) {
		qcs.retry_ns = now_ns() + 1000000000ull;
		return false;
	}
	VkExternalFormatANDROID xf = {VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID, NULL, xfmt};
	VkSamplerYcbcrConversionCreateInfo cc = {VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO, &xf,
	                                         VK_FORMAT_UNDEFINED, VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709,
	                                         VK_SAMPLER_YCBCR_RANGE_ITU_FULL, {0},
	                                         (feat & VK_FORMAT_FEATURE_COSITED_CHROMA_SAMPLES_BIT)
	                                             ? VK_CHROMA_LOCATION_COSITED_EVEN : VK_CHROMA_LOCATION_MIDPOINT,
	                                         VK_CHROMA_LOCATION_MIDPOINT, VK_FILTER_NEAREST, VK_FALSE};
	if (feat & VK_FORMAT_FEATURE_SAMPLED_IMAGE_YCBCR_CONVERSION_LINEAR_FILTER_BIT)
		cc.chromaFilter = VK_FILTER_LINEAR;
	VkResult r = d->CreateSamplerYcbcrConversion(device, &cc, NULL, &qcs.conv);
	VkSamplerYcbcrConversionInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO, NULL, qcs.conv};
	// the copy is the frame's size: each pixel is read where it is (the conversion wants its chroma filter here too)
	VkSamplerCreateInfo sc = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, &ci};
	sc.magFilter = sc.minFilter = cc.chromaFilter;
	sc.addressModeU = sc.addressModeV = sc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	if (r == VK_SUCCESS)
		r = ((PFN_vkCreateSampler)d->gdpa(device, "vkCreateSampler"))(device, &sc, NULL, &qcs.sampler);
	VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
	                                  &qcs.sampler};
	VkDescriptorSetLayoutCreateInfo dc = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &b};
	if (r == VK_SUCCESS)
		r = d->CreateDescriptorSetLayout(device, &dc, NULL, &qcs.dsl);
	VkPipelineLayoutCreateInfo plc = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &qcs.dsl};
	if (r == VK_SUCCESS)
		r = d->CreatePipelineLayout(device, &plc, NULL, &qcs.pl);
	VkAttachmentDescription att = {0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                               VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                               VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL};
	VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	VkSubpassDescription sub = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &ref};
	VkSubpassDependency dep[2] = {
	    // after the copy's last readers (the frames before), and the decoder's frame (vrcompositor waited for it)
	    {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
	     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
	     VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, 0},
	    // before vrcompositor reads the copy
	    {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
	     VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, 0},
	};
	VkRenderPassCreateInfo rc = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &att, 1, &sub, 2, dep};
	if (r == VK_SUCCESS)
		r = d->CreateRenderPass(device, &rc, NULL, &qcs.rp);
	qcs.rp_out = qcs.rp;
	if (r == VK_SUCCESS && qcp_srgb_out()) {
		att.format = VK_FORMAT_R8G8B8A8_SRGB;
		r = d->CreateRenderPass(device, &rc, NULL, &qcs.rp_out);
	}
	PFN_vkCreateShaderModule csm = (PFN_vkCreateShaderModule)d->gdpa(device, "vkCreateShaderModule");
	PFN_vkDestroyShaderModule dsm = (PFN_vkDestroyShaderModule)d->gdpa(device, "vkDestroyShaderModule");
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	VkShaderModuleCreateInfo mv = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(nv12_copy_vert),
	                               nv12_copy_vert};
	VkShaderModuleCreateInfo mf = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(nv12_copy_frag),
	                               nv12_copy_frag};
	if (r == VK_SUCCESS)
		r = csm(device, &mv, NULL, &vs);
	if (r == VK_SUCCESS)
		r = csm(device, &mf, NULL, &fs);
	VkPipelineShaderStageCreateInfo st[2] = {
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main"},
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main"},
	};
	VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0,
	                                             VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1};
	VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.lineWidth = 1.0f;
	VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineColorBlendAttachmentState ba = {0};
	ba.colorWriteMask = 0xf;
	VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	cb.attachmentCount = 1;
	cb.pAttachments = &ba;
	VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn};
	VkGraphicsPipelineCreateInfo gp = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
	gp.stageCount = 2;
	gp.pStages = st;
	gp.pVertexInputState = &vi;
	gp.pInputAssemblyState = &ia;
	gp.pViewportState = &vp;
	gp.pRasterizationState = &rs;
	gp.pMultisampleState = &ms;
	gp.pColorBlendState = &cb;
	gp.pDynamicState = &ds;
	gp.layout = qcs.pl;
	gp.renderPass = qcs.rp;
	if (r == VK_SUCCESS)
		r = d->CreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, NULL, &qcs.pipe);
	if (fs)
		dsm(device, fs, NULL);
	fs = VK_NULL_HANDLE;
	// the inset pass (nv12_inset.frag): the copy through a linear sampler with its levels, the inset in push constants
	VkSamplerCreateInfo sc2 = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	sc2.magFilter = sc2.minFilter = VK_FILTER_LINEAR;
	sc2.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	sc2.addressModeU = sc2.addressModeV = sc2.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	sc2.maxLod = QCP_LEVELS;
	if (r == VK_SUCCESS)
		r = ((PFN_vkCreateSampler)d->gdpa(device, "vkCreateSampler"))(device, &sc2, NULL, &qcs.sampler2);
	b.pImmutableSamplers = &qcs.sampler2;
	if (r == VK_SUCCESS)
		r = d->CreateDescriptorSetLayout(device, &dc, NULL, &qcs.dsl2);
	VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(struct qcp_inset)};
	VkPipelineLayoutCreateInfo plc2 = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &qcs.dsl2, 1, &pr};
	if (r == VK_SUCCESS)
		r = d->CreatePipelineLayout(device, &plc2, NULL, &qcs.pl2);
	VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(nv12_inset_frag),
	                               nv12_inset_frag};
	if (r == VK_SUCCESS)
		r = csm(device, &mi, NULL, &fs);
	st[1].module = fs;
	VkBool32 linear_out = qcp_srgb_out();
	VkSpecializationMapEntry se = {0, 0, sizeof(linear_out)};
	VkSpecializationInfo si = {1, &se, sizeof(linear_out), &linear_out};
	st[1].pSpecializationInfo = &si;
	gp.layout = qcs.pl2;
	gp.renderPass = qcs.rp_out;
	if (r == VK_SUCCESS)
		r = d->CreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, NULL, &qcs.pipe2);
	// the insets made smaller, in the copy's pass (nv12_down.frag)
	if (fs)
		dsm(device, fs, NULL);
	fs = VK_NULL_HANDLE;
	VkPushConstantRange pr3 = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(struct qcp_down)};
	VkPipelineLayoutCreateInfo plc3 = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &qcs.dsl, 1, &pr3};
	if (r == VK_SUCCESS)
		r = d->CreatePipelineLayout(device, &plc3, NULL, &qcs.pl3);
	VkShaderModuleCreateInfo md = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(nv12_down_frag),
	                               nv12_down_frag};
	if (r == VK_SUCCESS)
		r = csm(device, &md, NULL, &fs);
	st[1].module = fs;
	st[1].pSpecializationInfo = NULL;
	gp.layout = qcs.pl3;
	gp.renderPass = qcs.rp;
	if (r == VK_SUCCESS)
		r = d->CreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gp, NULL, &qcs.pipe3);
	if (vs)
		dsm(device, vs, NULL);
	if (fs)
		dsm(device, fs, NULL);
	VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 256};
	VkDescriptorPoolCreateInfo pc = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL,
	                                 VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, 256, 1, &ps};
	if (r == VK_SUCCESS)
		r = ((PFN_vkCreateDescriptorPool)d->gdpa(device, "vkCreateDescriptorPool"))(device, &pc, NULL, &qcs.pool);
	qcs.ok = r == VK_SUCCESS;
	LOG("dma-buf: NV12 frames copied as RGBA for vrcompositor (chroma %s, filter %s): %d\n",
	    cc.xChromaOffset == VK_CHROMA_LOCATION_COSITED_EVEN ? "co-sited" : "midpoint",
	    cc.chromaFilter == VK_FILTER_LINEAR ? "linear" : "nearest", r);
	if (!qcs.ok) {
		qcs_undo(d, device);
		qcs.retry_ns = now_ns() + 1000000000ull;
	}
	return qcs.ok;
}

static int qcp_find(VkImage nv12)
{
	if (!nv12 || !atomic_load(&qcp_n))
		return -1;
	int found = -1;
	pthread_mutex_lock(&qcs.lock);
	for (unsigned i = 0; i < sizeof(qcp) / sizeof(qcp[0]) && found < 0; i++)
		if (qcp[i].nv12 == nv12)
			found = (int)i;
	pthread_mutex_unlock(&qcs.lock);
	return found;
}

//! Call with qcs.lock held: an RGBA8 image bound to the shared memory of its size (one per size: see above).
static VkResult qcp_image(struct device *d, VkDevice device, uint32_t w, uint32_t h, uint32_t levels, VkFormat format,
                          VkImage *img, int *mem)
{
	VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	ic.imageType = VK_IMAGE_TYPE_2D;
	ic.format = format;
	ic.extent = (VkExtent3D){w, h, 1};
	ic.mipLevels = levels;
	ic.arrayLayers = 1;
	ic.samples = VK_SAMPLE_COUNT_1_BIT;
	ic.tiling = VK_IMAGE_TILING_OPTIMAL;
	ic.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
	           VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	*mem = -1;
	VkResult r = d->CreateImage(device, &ic, NULL, img);
	VkMemoryRequirements req = {0};
	if (r == VK_SUCCESS)
		d->GetImageMemoryRequirements(device, *img, &req);
	uint32_t type = UINT32_MAX;
	for (uint32_t t = 0; t < d->memprops.memoryTypeCount && type == UINT32_MAX; t++)
		if ((req.memoryTypeBits & (1u << t)) &&
		    (d->memprops.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
			type = t;
	if (r == VK_SUCCESS && type == UINT32_MAX)
		r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
	const int nmem = (int)(sizeof(qcs.mem) / sizeof(qcs.mem[0]));
	int m = 0;
	while (r == VK_SUCCESS && m < nmem && !(qcs.mem[m].mem && qcs.mem[m].size == req.size && qcs.mem[m].type == type))
		m++;
	if (r == VK_SUCCESS && m == nmem) {
		m = 0;
		while (m < nmem && qcs.mem[m].mem)
			m++;
		VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, type};
		r = m == nmem ? VK_ERROR_OUT_OF_DEVICE_MEMORY : d->AllocateMemory(device, &ai, NULL, &qcs.mem[m].mem);
		if (r == VK_SUCCESS) {
			qcs.mem[m].size = req.size;
			qcs.mem[m].type = type;
		}
	}
	if (r == VK_SUCCESS)
		r = d->BindImageMemory(device, *img, qcs.mem[m].mem, 0);
	if (r == VK_SUCCESS) {
		qcs.mem[m].users++;
		*mem = m;
	}
	return r;
}

//! Call with qcs.lock held: one user less of a shared memory; the memory to free when it was the last.
static VkDeviceMemory qcp_unref(int m)
{
	VkDeviceMemory unused = VK_NULL_HANDLE;
	if (m >= 0 && !--qcs.mem[m].users) {
		unused = qcs.mem[m].mem;
		qcs.mem[m].mem = VK_NULL_HANDLE;
	}
	return unused;
}

//! Call with qcs.lock held: the output of that size, made at its first user. One image for all the NV12 images of a size,
//! not one each over a shared memory: vrcompositor late-latches the app's newest frame (its distortion pass reads the
//! frame slot the app's last submit filled, which can be newer than the frame its commands were recorded for, and the
//! pass copied), and the view it then read was of an output image the pass had not rendered: it read black, though
//! the memory held the copy (the driver keeps per-image state: UBWC). The stream flashed black on ~5 % of the frames
//! with the headset still, more under load (2026-11-12). With one image any view reads the pass's last output.
static VkResult qcp_out_get(struct device *d, VkDevice device, struct qnv_copy *c)
{
	const unsigned n = sizeof(qcs.out) / sizeof(qcs.out[0]);
	for (unsigned s = 0; s < n; s++)
		if (qcs.out[s].users && qcs.out[s].w == c->ow && qcs.out[s].h == c->oh) {
			qcs.out[s].users++;
			c->out = qcs.out[s].img;
			c->out_view = qcs.out[s].view;
			c->out_fb = qcs.out[s].fb;
			return VK_SUCCESS;
		}
	unsigned s = 0;
	while (s < n && qcs.out[s].users)
		s++;
	if (s == n)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	VkImage img = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	VkFramebuffer fb = VK_NULL_HANDLE;
	int mem = -1;
	const VkFormat format = qcp_srgb_out() ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
	VkResult r = qcp_image(d, device, c->ow, c->oh, 1, format, &img, &mem);
	VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, img, VK_IMAGE_VIEW_TYPE_2D,
	                            format, {0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	if (r == VK_SUCCESS)
		r = d->CreateImageView(device, &vc, NULL, &view);
	VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, qcs.rp_out, 1, &view, c->ow, c->oh, 1};
	if (r == VK_SUCCESS)
		r = ((PFN_vkCreateFramebuffer)d->gdpa(device, "vkCreateFramebuffer"))(device, &fc, NULL, &fb);
	if (r != VK_SUCCESS) {
		((PFN_vkDestroyFramebuffer)d->gdpa(device, "vkDestroyFramebuffer"))(device, fb, NULL);
		((PFN_vkDestroyImageView)d->gdpa(device, "vkDestroyImageView"))(device, view, NULL);
		((PFN_vkDestroyImage)d->gdpa(device, "vkDestroyImage"))(device, img, NULL);
		VkDeviceMemory m = qcp_unref(mem);
		if (m)
			d->FreeMemory(device, m, NULL);
		return r;
	}
	qcs.out[s].w = c->ow;
	qcs.out[s].h = c->oh;
	qcs.out[s].img = c->out = img;
	qcs.out[s].view = c->out_view = view;
	qcs.out[s].fb = c->out_fb = fb;
	qcs.out[s].mem = mem;
	qcs.out[s].users = 1;
	return VK_SUCCESS;
}

static void qcp_destroy(struct device *d, VkDevice device, const struct qnv_copy *c)
{
	PFN_vkFreeDescriptorSets fs = (PFN_vkFreeDescriptorSets)d->gdpa(device, "vkFreeDescriptorSets");
	PFN_vkDestroyFramebuffer df = (PFN_vkDestroyFramebuffer)d->gdpa(device, "vkDestroyFramebuffer");
	PFN_vkDestroyImageView dv = (PFN_vkDestroyImageView)d->gdpa(device, "vkDestroyImageView");
	PFN_vkDestroyImage di = (PFN_vkDestroyImage)d->gdpa(device, "vkDestroyImage");
	// under the lock qcp_get allocates from the pool with: a pool needs its calls one at a time (2026-12-12 review: a
	// decoder reset destroys the old images while vrcompositor makes views of the new ones)
	pthread_mutex_lock(&qcs.lock);
	if (c->set)
		fs(device, qcs.pool, 1, &c->set);
	if (c->out_set)
		fs(device, qcs.pool, 1, &c->out_set);
	pthread_mutex_unlock(&qcs.lock);
	df(device, c->fb, NULL);
	dv(device, c->dst, NULL);
	dv(device, c->src, NULL);
	dv(device, c->all, NULL);
	di(device, c->img, NULL);
	pthread_mutex_lock(&qcs.lock);
	VkDeviceMemory m1 = qcp_unref(c->mem), m2 = VK_NULL_HANDLE;
	// the output, when this was its last user
	VkFramebuffer ofb = VK_NULL_HANDLE;
	VkImageView oview = VK_NULL_HANDLE;
	VkImage oimg = VK_NULL_HANDLE;
	for (unsigned s = 0; c->out && s < sizeof(qcs.out) / sizeof(qcs.out[0]); s++)
		if (qcs.out[s].users && qcs.out[s].img == c->out && !--qcs.out[s].users) {
			ofb = qcs.out[s].fb;
			oview = qcs.out[s].view;
			oimg = qcs.out[s].img;
			m2 = qcp_unref(qcs.out[s].mem);
			memset(&qcs.out[s], 0, sizeof(qcs.out[s]));
		}
	pthread_mutex_unlock(&qcs.lock);
	df(device, ofb, NULL);
	dv(device, oview, NULL);
	di(device, oimg, NULL);
	if (m1)
		d->FreeMemory(device, m1, NULL);
	if (m2)
		d->FreeMemory(device, m2, NULL);
}

//! The RGBA copy of vrcompositor's NV12 image `n` and its output (made at its first view): its index, -1 if they
//! cannot be made. The output is 1.5 times the frame: vrcompositor's eye buffers are 1500x1664 here, over the field
//! of a 1024x1024 wide view (Steam Link VR's for a Frame), and the inset keeps that much of its detail. With the insets
//! blended in vrcompositor's distortion pass (qcp_inset_in_distortion) the output is the copy itself, with the insets
//! made smaller in it.
static int qcp_get(struct device *d, VkDevice device, int n)
{
	int k = qcp_find(qnv[n].image);
	if (k >= 0)
		return k;
	pthread_mutex_lock(&qcs.lock);
	// again under the lock: two first views of one image on two threads made two copies, and only one was ever
	// forgotten (2026-12-12 review)
	for (unsigned j = 0; j < sizeof(qcp) / sizeof(qcp[0]); j++)
		if (qcp[j].nv12 == qnv[n].image) {
			pthread_mutex_unlock(&qcs.lock);
			return (int)j;
		}
	unsigned i = 0;
	while (i < sizeof(qcp) / sizeof(qcp[0]) && qcp[i].nv12)
		i++;
	if (i == sizeof(qcp) / sizeof(qcp[0]) || !qcs_init(d, device)) {
		pthread_mutex_unlock(&qcs.lock);
		return -1;
	}
	struct qnv_copy c = {.nv12 = qnv[n].image, .mem = -1, .w = qnv[n].w, .h = qnv[n].h};
	// with the insets blended in vrcompositor's distortion pass, the copy goes straight into the output, at its size,
	// the insets made smaller in it (qcp_tiles)
	const bool fused = qcp_inset_in_distortion();
	c.ow = fused ? c.w : c.w * 3 / 2;
	c.oh = fused ? c.h : c.h * 3 / 2;
	VkResult r = fused ? VK_SUCCESS : qcp_image(d, device, c.w, c.h, QCP_LEVELS, VK_FORMAT_R8G8B8A8_UNORM, &c.img, &c.mem);
	if (r == VK_SUCCESS)
		r = qcp_out_get(d, device, &c);
	VkSamplerYcbcrConversionInfo cinfo = {VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO, NULL, qcs.conv};
	VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &cinfo, 0, c.nv12, VK_IMAGE_VIEW_TYPE_2D,
	                            VK_FORMAT_UNDEFINED, {0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	if (r == VK_SUCCESS)
		r = d->CreateImageView(device, &vc, NULL, &c.src);
	vc.pNext = NULL;
	vc.image = c.img;
	vc.format = VK_FORMAT_R8G8B8A8_UNORM;
	if (r == VK_SUCCESS && !fused)
		r = d->CreateImageView(device, &vc, NULL, &c.dst);
	vc.subresourceRange.levelCount = QCP_LEVELS;
	if (r == VK_SUCCESS && !fused)
		r = d->CreateImageView(device, &vc, NULL, &c.all);
	PFN_vkCreateFramebuffer cf = (PFN_vkCreateFramebuffer)d->gdpa(device, "vkCreateFramebuffer");
	VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, qcs.rp, 1, &c.dst, c.w, c.h, 1};
	if (r == VK_SUCCESS && !fused)
		r = cf(device, &fc, NULL, &c.fb);
	PFN_vkAllocateDescriptorSets as = (PFN_vkAllocateDescriptorSets)d->gdpa(device, "vkAllocateDescriptorSets");
	VkDescriptorSetAllocateInfo sa = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, qcs.pool, 1, &qcs.dsl};
	if (r == VK_SUCCESS)
		r = as(device, &sa, &c.set);
	sa.pSetLayouts = &qcs.dsl2;
	if (r == VK_SUCCESS && !fused)
		r = as(device, &sa, &c.out_set);
	if (r == VK_SUCCESS) {
		VkDescriptorImageInfo ii[2] = {{VK_NULL_HANDLE, c.src, VK_IMAGE_LAYOUT_GENERAL},
		                               {VK_NULL_HANDLE, c.all, VK_IMAGE_LAYOUT_GENERAL}};
		VkWriteDescriptorSet w[2] = {
		    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, c.set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[0]},
		    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, c.out_set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		     &ii[1]},
		};
		((PFN_vkUpdateDescriptorSets)d->gdpa(device, "vkUpdateDescriptorSets"))(device, fused ? 1 : 2, w, 0, NULL);
		qcp[i] = c;
		atomic_fetch_add(&qcp_n, 1);
	}
	pthread_mutex_unlock(&qcs.lock);
	if (r != VK_SUCCESS)
		qcp_destroy(d, device, &c);
	static atomic_int logs;
	if (atomic_fetch_add(&logs, 1) < 4 || r != VK_SUCCESS)
		LOG("dma-buf: RGBA copy %ux%u of NV12 image %p, output %ux%u%s: %d\n", c.w, c.h, (void *)c.nv12, c.ow, c.oh,
		    fused ? " (the wide views, the insets made smaller: blended in the distortion pass)" : "", r);
	return r == VK_SUCCESS ? (int)i : -1;
}

//! After vkDestroyImage of an NV12 image: its copy goes too (vrcompositor destroyed its views of it first).
static void qcp_forget(VkDevice device, VkImage nv12)
{
	int k = qcp_find(nv12);
	if (k < 0)
		return;
	pthread_mutex_lock(&qcs.lock);
	struct qnv_copy c = qcp[k];
	memset(&qcp[k], 0, sizeof(qcp[k]));
	atomic_fetch_sub(&qcp_n, 1);
	pthread_mutex_unlock(&qcs.lock);
	qcp_destroy(device_of(device), device, &c);
}

// The PC sends a black picture now and then: one frame (sometimes a few) with nothing but what its compositor draws
// last, the chaperone, the controllers and the laser, on black, cut in and out with no fade. It is in the PC's own
// mirror window (2026-11-12, 33 in 68 s of a capture; ~3% of the snapshots here, with or without the dashboard, the
// headset's tracking steady as the PC saw it), so it is not made here. The output is one image (qcp_out_get): without
// a copy it keeps the last picture, so a frame that is suddenly almost all black after a picture is not copied. A
// black that lasts is the app's own (a fade, a loading screen) and goes through after QCP_HOLD_MAX frames.
// 2026-12-03: 4 frames left most of them visible. A worn PCVR session (65 min, a game running on the PC) had 1006
// runs: 717 of 1-4 frames, 227 of 5-16, 62 longer; the user saw black flashes covering the whole stream, mostly with
// the headset's dashboard open and used. The PC's compositor logged at the same minutes "WaitForAcquire timed out;
// rendering the next frame before the driver took the sync texture": the black is the PC's target overwritten
// before vrlink's host took it. 16 frames (222 ms) holds 944 of the 1006 runs; a real cut to black shows 222 ms later.
// 2026-12-03: still some flashes, "mostly with the dashboard open" (user, worn). The PC draws its dashboard after the
// black, so such a frame can be well under 80 % black: a frame where QCP_FRESH_DARK of the 512 samples went black
// since the last picture, and whose other samples are mostly as they were (the dashboard), counts as black too.
// 2026-12-03 afternoon: still flashes of the whole stream (user, worn), and only 11 frames held in 5 minutes. Runs
// longer than 16 frames (62 of the 1006 runs above) showed their end: the last picture now stays up to QCP_HOLD_MAX
// frames (1 s; it is re-projected like any frame, so it stays in place), a game's own cut to black shows 1 s later.
// Each run over 16 frames is logged with the time of day. Fresh black alone (without the rest unchanged) was tried
// the same afternoon: turning the room view off froze the stream on the PC's key green for half a second (user),
// the scene that came back after the green being darker; so the rest must still be as it was. Partly black frames
// whose rest changed are logged with the time of day instead (the suspects if flashes are still seen).
// 2026-12-03 evening: the 80 %-dark rule froze the stream on dark scenes: each time the room view went off, SteamVR's
// dark void came back and was held up to a second (four runs of 23-109 frames in 6 s, user: "the stream freezes when
// I turn the passthrough off"). A frame is now held only for fresh black holes (qcp_hold): QCP_FRESH_DARK of the
// samples newly black, QCP_PURE_BLACK of those at the decoder's black (16), not a dark scene's 17-28 with its noise; the
// rest of the picture may change (a frame 55-66 % black with the dashboard moving under the cursor was shown before).
// A picture that is mostly one flat bright colour (the PC's key green with the room view on: QCP_FLAT of the samples
// within 2 of one luma >= 100) is held QCP_HOLD_KEYED frames at most: as the room view goes off it is stale.
enum { QCP_HOLD_MAX = 72, QCP_FRESH_DARK = 205 /* 40 % */, QCP_HOLD_KEYED = 4 };
#define QCP_PURE_BLACK 0.95f
#define QCP_FLAT 0.4f
#define QCP_PICTURE_AGE_NS 1200000000ull // the last picture is not shown again after this
static struct
{
	pthread_mutex_t lock;
	VkImage last; //!< the frame decided last (vrcompositor copies a frame again until there is a new one)
	bool last_held;
	int run;              //!< black frames in a row
	uint64_t picture;     //!< when the last frame with a picture came
	uint64_t pic_mask[8]; //!< its black samples (qnv_dark)
	uint8_t pic_luma[512]; //!< its samples' luma
	bool pic_keyed;        //!< it is mostly one flat bright colour (the PC's key green)
	unsigned held, held_partly, shown, runs, runs_long, partly_moved, logged;
	uint64_t log_ns, moved_log_ns;
} qhold = {PTHREAD_MUTEX_INITIALIZER};
