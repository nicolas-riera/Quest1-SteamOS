// quest1_compat_pipelines: pipeline creation: a refused pipeline retried, logged and dumped.
// Part of quest1_compat.c (included by it, in this order: one translation unit).

//! What a refused graphics pipeline asked for (logged on every failure: they are rare and vrcompositor then binds the
//! null pipeline and crashes, e.g. its camera roomview on 2026-11-03).
static void log_failed_pipeline(const VkGraphicsPipelineCreateInfo *c)
{
	LOG("failed graphics pipeline: flags 0x%x pNext %s, %u stages, layout %p, render pass %p subpass %u\n", c->flags,
	    c->pNext ? "set" : "none", c->stageCount, (void *)c->layout, (void *)c->renderPass, c->subpass);
	obj_desc_log("pipeline layout", (uint64_t)c->layout);
	pthread_mutex_lock(&g_lock);
	char sets[480] = "";
	for (unsigned i = 0; i < OBJ_DESCS; i++)
		if (obj_descs[i].handle == (uint64_t)c->layout && c->layout)
			snprintf(sets, sizeof(sets), "%s", obj_descs[i].text);
	pthread_mutex_unlock(&g_lock);
	for (char *p = strstr(sets, "0x"); p; p = strstr(p + 2, "0x"))
		obj_desc_log("set layout", strtoull(p, NULL, 16));
	obj_desc_log("render pass", (uint64_t)c->renderPass);
	for (uint32_t s = 0; s < c->stageCount; s++) {
		const VkPipelineShaderStageCreateInfo *st = &c->pStages[s];
		LOG("  stage 0x%x '%s' flags 0x%x pNext %s, specialization %u constants\n", st->stage, st->pName, st->flags,
		    st->pNext ? "set" : "none", st->pSpecializationInfo ? st->pSpecializationInfo->mapEntryCount : 0);
	}
	const VkPipelineVertexInputStateCreateInfo *vi = c->pVertexInputState;
	if (vi) {
		LOG("  vertex input: %u bindings, %u attributes\n", vi->vertexBindingDescriptionCount,
		    vi->vertexAttributeDescriptionCount);
		for (uint32_t i = 0; i < vi->vertexBindingDescriptionCount; i++)
			LOG("    binding %u stride %u rate %d\n", vi->pVertexBindingDescriptions[i].binding,
			    vi->pVertexBindingDescriptions[i].stride, vi->pVertexBindingDescriptions[i].inputRate);
		for (uint32_t i = 0; i < vi->vertexAttributeDescriptionCount; i++)
			LOG("    attribute loc %u binding %u format %d offset %u\n", vi->pVertexAttributeDescriptions[i].location,
			    vi->pVertexAttributeDescriptions[i].binding, vi->pVertexAttributeDescriptions[i].format,
			    vi->pVertexAttributeDescriptions[i].offset);
	}
	if (c->pInputAssemblyState)
		LOG("  topology %d restart %u\n", c->pInputAssemblyState->topology, c->pInputAssemblyState->primitiveRestartEnable);
	if (c->pTessellationState)
		LOG("  tessellation state set\n");
	if (c->pViewportState)
		LOG("  viewports %u scissors %u pNext %s\n", c->pViewportState->viewportCount, c->pViewportState->scissorCount,
		    c->pViewportState->pNext ? "set" : "none");
	const VkPipelineRasterizationStateCreateInfo *rs = c->pRasterizationState;
	if (rs)
		LOG("  raster: clamp %u discard %u polygon %d cull %d front %d bias %u width %.1f pNext %s\n", rs->depthClampEnable,
		    rs->rasterizerDiscardEnable, rs->polygonMode, rs->cullMode, rs->frontFace, rs->depthBiasEnable, rs->lineWidth,
		    rs->pNext ? "set" : "none");
	const VkPipelineMultisampleStateCreateInfo *ms = c->pMultisampleState;
	if (ms)
		LOG("  multisample: %d samples, sample shading %u (%.2f), mask %s, alpha to coverage %u, to one %u\n",
		    ms->rasterizationSamples, ms->sampleShadingEnable, ms->minSampleShading, ms->pSampleMask ? "set" : "none",
		    ms->alphaToCoverageEnable, ms->alphaToOneEnable);
	const VkPipelineDepthStencilStateCreateInfo *dss = c->pDepthStencilState;
	if (dss)
		LOG("  depth test %u write %u op %d bounds %u stencil %u (front fail %d pass %d depthfail %d op %d, back op %d)\n",
		    dss->depthTestEnable, dss->depthWriteEnable, dss->depthCompareOp, dss->depthBoundsTestEnable,
		    dss->stencilTestEnable, dss->front.failOp, dss->front.passOp, dss->front.depthFailOp, dss->front.compareOp,
		    dss->back.compareOp);
	const VkPipelineColorBlendStateCreateInfo *cb = c->pColorBlendState;
	if (cb) {
		LOG("  colour blend: logic op %u, %u attachments\n", cb->logicOpEnable, cb->attachmentCount);
		for (uint32_t i = 0; i < cb->attachmentCount; i++)
			LOG("    blend %u src %d/%d dst %d/%d op %d/%d mask 0x%x\n", cb->pAttachments[i].blendEnable,
			    cb->pAttachments[i].srcColorBlendFactor, cb->pAttachments[i].srcAlphaBlendFactor,
			    cb->pAttachments[i].dstColorBlendFactor, cb->pAttachments[i].dstAlphaBlendFactor,
			    cb->pAttachments[i].colorBlendOp, cb->pAttachments[i].alphaBlendOp, cb->pAttachments[i].colorWriteMask);
	}
	const VkPipelineDynamicStateCreateInfo *dyn = c->pDynamicState;
	if (dyn) {
		char buf[256] = "";
		size_t len = 0;
		for (uint32_t i = 0; i < dyn->dynamicStateCount && len < sizeof(buf) - 16; i++)
			len += snprintf(buf + len, sizeof(buf) - len, " %d", dyn->pDynamicStates[i]);
		LOG("  dynamic states:%s\n", buf);
	}
}

// vrcompositor's camera roomview vertex shader (2026-11-03) samples images and samplers its pipeline layout does not give
// to the vertex stage (bindings 11/27 not in the set layout, sampler 26 fragment-only), in branches its uniforms never
// take here. The Steam Frame's driver accepts that; the Adreno 540 blob refuses the pipeline (-13) and vrcompositor then
// binds a null pipeline and crashes. So, when a pipeline is refused, its modules are rewritten for the layout: every
// image or sampler variable the layout lacks for that stage is removed, and what sampled or read it gives 0
// (OpConstantNull). Same for buffers: its headset view's vertex shader (2026-11-09, asked for by Remote Play's
// spectator) loads a uniform of a buffer (binding 0) its layout has not got, into a variable it never reads; the
// access chains into such a buffer are removed and their loads give 0. Returns a malloc'ed module or NULL (nothing to
// do, or a use this does not handle).
static uint32_t *null_missing_descriptors(const uint32_t *w, uint32_t words, uint64_t layout, uint32_t stage,
                                          uint32_t *out_words, unsigned *nnull)
{
	enum { NAME = 5, ENTRY = 15, DECORATE = 71, VARIABLE = 59, LOAD = 61, SAMPLED_IMAGE = 86, IMAGE = 100, COPY = 83 };
	enum { CONST_NULL = 46, FUNCTION = 54, FUNCTION_CALL = 57, DEC_BINDING = 33, DEC_SET = 34, UNIFORM_CONSTANT = 0 };
	enum { ACCESS_CHAIN = 65, IN_BOUNDS_ACCESS_CHAIN = 66, UNIFORM = 2, STORAGE_BUFFER = 12 };
	// MISSING: an image or sampler variable, DERIVED: loaded or combined from one, NULLED: read through one (now 0),
	// MISSING_BUF: a buffer variable, CHAIN: a pointer into one
	enum { MISSING = 1, DERIVED = 2, NULLED = 3, MISSING_BUF = 4, CHAIN = 5 };
	uint32_t bound = w[3];
	if (bound == 0 || bound > (1u << 20))
		return NULL;
	uint32_t *set = malloc(bound * sizeof(uint32_t)), *bind = malloc(bound * sizeof(uint32_t));
	uint8_t *mark = calloc(bound, 1);
	uint32_t types[16], null_id[16], ntypes = 0, nmissing = 0, *o = NULL;
	bool ok = set && bind && mark;
	if (ok) {
		memset(set, 0xff, bound * sizeof(uint32_t));
		memset(bind, 0xff, bound * sizeof(uint32_t));
	}
	*nnull = 0;
	// pass 1: descriptor variables the layout lacks for this stage; what is loaded or sampled from them
	for (uint32_t i = 5; ok && i < words;) {
		uint32_t op = w[i] & 0xffff, wc = w[i] >> 16;
		if (wc == 0 || i + wc > words) {
			ok = false;
			break;
		}
		const uint32_t *in = &w[i];
		i += wc;
		if (op == DECORATE && wc >= 4 && in[1] < bound && (in[2] == DEC_SET || in[2] == DEC_BINDING)) {
			(in[2] == DEC_SET ? set : bind)[in[1]] = in[3];
		} else if (op == VARIABLE && wc >= 4 && in[2] < bound && set[in[2]] != UINT32_MAX &&
		           bind[in[2]] != UINT32_MAX && !layout_has(layout, set[in[2]], bind[in[2]], stage)) {
			if (in[3] == UNIFORM_CONSTANT)
				mark[in[2]] = MISSING;
			else if (in[3] == UNIFORM || in[3] == STORAGE_BUFFER)
				mark[in[2]] = MISSING_BUF;
			else { // push constants, ...: not handled
				ok = false;
				break;
			}
			nmissing++;
		} else if (nmissing && (op == ACCESS_CHAIN || op == IN_BOUNDS_ACCESS_CHAIN) && wc >= 4 && in[2] < bound &&
		           in[3] < bound && (mark[in[3]] == MISSING_BUF || mark[in[3]] == CHAIN)) {
			mark[in[2]] = CHAIN;
		} else if (nmissing && op == LOAD && wc >= 4 && in[2] < bound && in[3] < bound &&
		           (mark[in[3]] == MISSING_BUF || mark[in[3]] == CHAIN)) {
			mark[in[2]] = NULLED;
			uint32_t t = 0;
			while (t < ntypes && types[t] != in[1])
				t++;
			if (t == ntypes) {
				if (ntypes == 16) {
					ok = false;
					break;
				}
				types[ntypes++] = in[1];
			}
			(*nnull)++;
		} else if (nmissing && (op == LOAD || op == IMAGE) && wc >= 4 && in[2] < bound && in[3] < bound && mark[in[3]]) {
			mark[in[2]] = DERIVED;
		} else if (nmissing && op == SAMPLED_IMAGE && wc >= 5 && in[2] < bound && in[3] < bound && in[4] < bound &&
		           (mark[in[3]] || mark[in[4]])) {
			mark[in[2]] = DERIVED;
		} else if (nmissing && ((op >= 87 && op <= 99) || (op >= 103 && op <= 107) || (op >= 305 && op <= 315)) &&
		           wc >= 4 && in[2] < bound && in[3] < bound && mark[in[3]]) { // sample, fetch, gather, read, query
			mark[in[2]] = NULLED;
			uint32_t t = 0;
			while (t < ntypes && types[t] != in[1])
				t++;
			if (t == ntypes) {
				if (ntypes == 16) {
					ok = false;
					break;
				}
				types[ntypes++] = in[1];
			}
			(*nnull)++;
		} else if (nmissing && op == FUNCTION_CALL) {
			for (uint32_t k = 4; k < wc; k++)
				if (in[k] < bound && mark[in[k]] && mark[in[k]] != NULLED)
					ok = false; // an image passed to a function: not handled
		} else if (nmissing && op != NAME && op != DECORATE && op != ENTRY) {
			for (uint32_t k = 1; k < wc; k++) // a buffer pointer used otherwise (store, copy, array length): not handled
				if (in[k] < bound && (mark[in[k]] == MISSING_BUF || mark[in[k]] == CHAIN))
					ok = false;
		}
	}
	if (ok && nmissing) {
		o = malloc((words + 3 * ntypes) * sizeof(uint32_t));
		ok = o != NULL;
	}
	if (ok && nmissing) {
		memcpy(o, w, 5 * sizeof(uint32_t));
		for (uint32_t t = 0; t < ntypes; t++)
			null_id[t] = bound + t;
		o[3] = bound + ntypes;
		uint32_t n = 5;
		bool nulls_out = false;
		for (uint32_t i = 5; i < words;) {
			uint32_t op = w[i] & 0xffff, wc = w[i] >> 16;
			const uint32_t *in = &w[i];
			i += wc;
			if ((op == NAME || op == DECORATE) && wc >= 2 && in[1] < bound &&
			    (mark[in[1]] == MISSING || mark[in[1]] == MISSING_BUF))
				continue;
			if ((op == VARIABLE || op == LOAD || op == IMAGE || op == SAMPLED_IMAGE || op == ACCESS_CHAIN ||
			     op == IN_BOUNDS_ACCESS_CHAIN) && wc >= 3 && in[2] < bound &&
			    (mark[in[2]] == MISSING || mark[in[2]] == DERIVED || mark[in[2]] == MISSING_BUF || mark[in[2]] == CHAIN))
				continue;
			if (op == FUNCTION && !nulls_out) {
				for (uint32_t t = 0; t < ntypes; t++) {
					o[n++] = (3u << 16) | CONST_NULL;
					o[n++] = types[t];
					o[n++] = null_id[t];
				}
				nulls_out = true;
			}
			if (op == ENTRY) { // [model, id, name..., interface ids]: drop the removed variables
				uint32_t s = 3;
				while (s < wc && memchr(&in[s], 0, 4) == NULL)
					s++;
				s = s + 1 < wc ? s + 1 : wc;
				uint32_t start = n;
				memcpy(&o[n], in, s * sizeof(uint32_t));
				n += s;
				for (uint32_t k = s; k < wc; k++)
					if (in[k] >= bound || (mark[in[k]] != MISSING && mark[in[k]] != MISSING_BUF))
						o[n++] = in[k];
				o[start] = ((n - start) << 16) | ENTRY;
				continue;
			}
			// the instruction that gave the nulled value (in[2] is its result; an OpStore of it has it there too)
			bool producer = op == LOAD || (op >= 87 && op <= 99) || (op >= 103 && op <= 107) || (op >= 305 && op <= 315);
			if (producer && wc >= 3 && in[2] < bound && mark[in[2]] == NULLED) {
				uint32_t t = 0;
				while (types[t] != in[1])
					t++;
				o[n++] = (4u << 16) | COPY;
				o[n++] = in[1];
				o[n++] = in[2];
				o[n++] = null_id[t];
				continue;
			}
			memcpy(&o[n], in, wc * sizeof(uint32_t));
			n += wc;
		}
		*out_words = n;
	} else {
		free(o);
		o = NULL;
	}
	free(set);
	free(bind);
	free(mark);
	return o;
}

//! A pipeline still refused after retry_pipeline: its modules for spirv-dis, /tmp/quest1-failed-pipeline-<stage>.spv
static void dump_failed_modules(const VkGraphicsPipelineCreateInfo *c)
{
	for (uint32_t s = 0; s < c->stageCount; s++) {
		uint32_t words = 0;
		uint32_t *code = mod_code_get(c->pStages[s].module, &words);
		char path[64];
		snprintf(path, sizeof(path), "/tmp/quest1-failed-pipeline-%x.spv", c->pStages[s].stage);
		FILE *f = code ? fopen(path, "wb") : NULL;
		if (f) {
			fwrite(code, 4, words, f);
			fclose(f);
			LOG("  module of stage 0x%x written to %s\n", c->pStages[s].stage, path);
		}
		free(code);
	}
}

//! Modules (by hash of their code) that a pipeline using them was refused for, and then accepted once rewritten for its
//! layout: the next pipeline built from such a module is created rewritten straight away. A refused compile costs ~30 ms
//! on the Adreno and vrcompositor's camera roomview builds a dozen of them in a row at its first activation (a 0.5 s stall
//! of the view, 2026-11-17: half of it was the refused attempts).
static uint64_t fixed_hashes[64];
static unsigned fixed_count;

static uint64_t code_hash(const uint32_t *w, uint32_t words)
{
	uint64_t h = 1469598103934665603ull;
	for (uint32_t i = 0; i < words; i++)
		h = (h ^ w[i]) * 1099511628211ull;
	return h ? h : 1;
}

static bool hash_known(uint64_t h)
{
	pthread_mutex_lock(&g_lock);
	bool k = false;
	for (unsigned i = 0; i < fixed_count && !k; i++)
		k = fixed_hashes[i] == h;
	pthread_mutex_unlock(&g_lock);
	return k;
}

static void hash_remember(uint64_t h)
{
	if (hash_known(h))
		return;
	pthread_mutex_lock(&g_lock);
	if (fixed_count < 64)
		fixed_hashes[fixed_count++] = h;
	pthread_mutex_unlock(&g_lock);
}

// the pipeline cache on disk, and these hashes with it (2026-12-01)
#include "quest1_compat_pcache.c"

//! Retry of a refused graphics pipeline with its modules rewritten for its layout (null_missing_descriptors).
static VkResult retry_pipeline(VkDevice device, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo *c,
                               const VkAllocationCallbacks *alloc, VkPipeline *out, bool quiet)
{
	struct device *d = device_of(device);
	VkPipelineShaderStageCreateInfo st[8];
	VkShaderModule tmp[8] = {0};
	unsigned changed = 0, nulled = 0;
	uint64_t hashes[8] = {0};
	if (c->stageCount > 8)
		return VK_ERROR_INITIALIZATION_FAILED;
	for (uint32_t s = 0; s < c->stageCount; s++) {
		st[s] = c->pStages[s];
		uint32_t words = 0, out_words = 0;
		unsigned nn = 0;
		uint32_t *code = mod_code_get(st[s].module, &words);
		if (code)
			hashes[s] = code_hash(code, words);
		if (quiet && code && !hash_known(hashes[s])) {
			free(code);
			continue;
		}
		uint32_t *fixed =
		    code ? null_missing_descriptors(code, words, (uint64_t)c->layout, st[s].stage, &out_words, &nn) : NULL;
		free(code);
		if (!fixed)
			continue;
		VkShaderModuleCreateInfo smci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		                                 .codeSize = out_words * 4, .pCode = fixed};
		VkResult r = d->CreateShaderModule(device, &smci, alloc, &tmp[s]);
		free(fixed);
		if (r == VK_SUCCESS) {
			st[s].module = tmp[s];
			changed++;
			nulled += nn;
		}
	}
	VkResult r = VK_ERROR_INITIALIZATION_FAILED;
	if (changed) {
		VkGraphicsPipelineCreateInfo c2 = *c;
		c2.pStages = st;
		r = d->CreateGraphicsPipelines(device, cache, 1, &c2, alloc, out);
		if (r == VK_SUCCESS) {
			unsigned before = fixed_count;
			for (uint32_t s = 0; s < c->stageCount; s++)
				if (tmp[s] && hashes[s])
					hash_remember(hashes[s]);
			if (fixed_count != before)
				pc_refused_save(); // the next start builds these rewritten at once too
		}
		if (!quiet)
		LOG("graphics pipeline retried with %u descriptor reads the layout lacks turned into 0 (%u stages): %d, "
		    "pipeline %p\n", nulled, changed, r, r == VK_SUCCESS ? (void *)*out : NULL);
	}
	for (uint32_t s = 0; s < c->stageCount; s++)
		if (tmp[s])
			d->DestroyShaderModule(device, tmp[s], alloc);
	return r;
}

// The room view under a keyed Steam Link VR stream (2026-12-03). With the room view on during a stream, the PC draws a
// key colour where the room should show, and vrcompositor here draws the room view into its system layer (the overlays'
// texture), which the distortion pass lays over the app's eye: the room covered the whole stream, the PC's dashboard
// included (user, worn; with the system layer left out of the pass while keyed: the PC's dashboard showed, the room and
// the headset's own overlays did not). The Steam Frame draws its system layer in the distortion pass
// (renderSystemLayerInDistortPass), under the scene; here that crashes vrcompositor at its first frame (a null render
// target while drawing the sky, 2026-11-08 and 2026-12-03 on 2.19.3) and Facet, which the Frame uses with it, runs at
// ~30 fps. So while vrlink's pictures are keyed (its submits' alpha blend bit, quest1_views.h) the room view's pipelines
// are swapped as they are bound for twins that write no alpha: the system layer's alpha is then the headset's overlays'
// alone, its colour the overlays over the room, and distort_layered_identity.frag puts the keyed stream between them.
static VkResult create_graphics_pipelines(VkDevice device, VkPipelineCache cache, uint32_t n,
                                         const VkGraphicsPipelineCreateInfo *ci, const VkAllocationCallbacks *alloc,
                                         VkPipeline *out);

#include "quest1_twin.h" // ... and the stars of SteamVR's home, with any stream (issue #271)

#define QD_ROOM_PIPES 128
static struct
{
	VkPipeline pipe, under, small; //!< small: into a picture of its own (quest1_roomview.c), or none
	enum q1_twin kind;
} qd_room_pipes[QD_ROOM_PIPES];
static _Atomic unsigned qd_room_count;
static bool qs_streaming(void); // quest1_scanout.c

static VkRenderPass qrv_pass(struct device *d, VkDevice device); // quest1_roomview.c

static void qd_room_note(VkDevice device, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo *ci,
                         const VkAllocationCallbacks *alloc, VkPipeline p)
{
	const char *name = NULL;
	for (uint32_t s = 0; s < ci->stageCount && !name; s++)
		if (ci->pStages[s].stage == VK_SHADER_STAGE_FRAGMENT_BIT)
			name = module_file_name(ci->pStages[s].module);
	const enum q1_twin kind = q1_twin_of(name);
	if (kind == Q1_TWIN_NONE || !p)
		return;
	const VkPipelineColorBlendStateCreateInfo *cb = ci->pColorBlendState;
	const VkPipelineMultisampleStateCreateInfo *ms = ci->pMultisampleState;
	bool alpha = false;
	for (uint32_t a = 0; cb && cb->pAttachments && a < cb->attachmentCount; a++)
		alpha |= (cb->pAttachments[a].colorWriteMask & VK_COLOR_COMPONENT_A_BIT) != 0;
	LOG("without alpha over a stream: pipeline %p of %s: %d samples, %u attachments, blend %u (%d %d / %d %d), mask 0x%x\n", (void *)p,
	    name, ms ? (int)ms->rasterizationSamples : 0, cb ? cb->attachmentCount : 0,
	    cb && cb->attachmentCount ? cb->pAttachments[0].blendEnable : 0,
	    cb && cb->attachmentCount ? cb->pAttachments[0].srcColorBlendFactor : 0,
	    cb && cb->attachmentCount ? cb->pAttachments[0].dstColorBlendFactor : 0,
	    cb && cb->attachmentCount ? cb->pAttachments[0].srcAlphaBlendFactor : 0,
	    cb && cb->attachmentCount ? cb->pAttachments[0].dstAlphaBlendFactor : 0,
	    cb && cb->attachmentCount ? cb->pAttachments[0].colorWriteMask : 0);
	if (!alpha || cb->attachmentCount > 4)
		return;
	VkGraphicsPipelineCreateInfo v = *ci;
	VkPipelineColorBlendStateCreateInfo vcb = *cb;
	VkPipelineColorBlendAttachmentState att[4];
	for (uint32_t a = 0; a < cb->attachmentCount; a++) {
		att[a] = cb->pAttachments[a];
		att[a].colorWriteMask &= ~VK_COLOR_COMPONENT_A_BIT;
	}
	vcb.pAttachments = att;
	v.pColorBlendState = &vcb;
	v.flags &= ~VK_PIPELINE_CREATE_DERIVATIVE_BIT;
	v.basePipelineHandle = VK_NULL_HANDLE;
	v.basePipelineIndex = -1;
	VkPipeline under = VK_NULL_HANDLE;
	// through the layer's own path, as its original (made 1-sample, its modules rewritten when the blob needs it)
	VkResult r = create_graphics_pipelines(device, cache, 1, &v, alloc, &under);
	if (r != VK_SUCCESS || !under) {
		LOG("%s: its twin without alpha refused: %d\n", name, r);
		return;
	}
	// ... and one into a picture of its own (quest1_roomview.c): a colour alone, opaque, its viewport set there
	VkPipeline small = VK_NULL_HANDLE;
	const VkPipelineDepthStencilStateCreateInfo nodepth = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
	                                                       .depthCompareOp = VK_COMPARE_OP_ALWAYS, .maxDepthBounds = 1};
	const VkDynamicState dynamic[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	const VkPipelineDynamicStateCreateInfo dyn = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dynamic};
	const VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL};
	att[0] = (VkPipelineColorBlendAttachmentState){.colorWriteMask = 0xf};
	vcb.attachmentCount = 1;
	v.pDepthStencilState = &nodepth;
	v.pDynamicState = &dyn;
	v.pViewportState = &vps;
	v.renderPass = qrv_pass(device_of(device), device);
	v.subpass = 0;
	if (kind != Q1_TWIN_ROOM || !v.renderPass || create_graphics_pipelines(device, cache, 1, &v, alloc, &small) != VK_SUCCESS)
		small = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	unsigned i = 0;
	while (i < QD_ROOM_PIPES && qd_room_pipes[i].pipe)
		i++;
	if (i < QD_ROOM_PIPES) {
		qd_room_pipes[i].pipe = p;
		qd_room_pipes[i].under = under;
		qd_room_pipes[i].small = small;
		qd_room_pipes[i].kind = kind;
		atomic_fetch_add(&qd_room_count, 1);
	}
	pthread_mutex_unlock(&g_lock);
	if (i == QD_ROOM_PIPES) {
		LOG("without alpha over a stream: more than %d pipelines: the newer ones stay over it\n", QD_ROOM_PIPES);
		device_of(device)->DestroyPipeline(device, under, alloc);
		if (small)
			device_of(device)->DestroyPipeline(device, small, alloc);
	}
}

//! vkDestroyPipeline: a room view pipeline's twin goes with it
static void qd_room_forget(VkDevice device, VkPipeline p, const VkAllocationCallbacks *alloc)
{
	VkPipeline under = VK_NULL_HANDLE, small = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < QD_ROOM_PIPES && !under; i++)
		if (p && qd_room_pipes[i].pipe == p) {
			under = qd_room_pipes[i].under;
			small = qd_room_pipes[i].small;
			qd_room_pipes[i].pipe = qd_room_pipes[i].under = qd_room_pipes[i].small = VK_NULL_HANDLE;
			atomic_fetch_sub(&qd_room_count, 1);
		}
	pthread_mutex_unlock(&g_lock);
	if (under)
		device_of(device)->DestroyPipeline(device, under, alloc);
	if (small)
		device_of(device)->DestroyPipeline(device, small, alloc);
}

//! The twin of a room view's pipeline that draws into a picture of its own, none: NULL
static VkPipeline qd_room_small(VkPipeline p)
{
	VkPipeline r = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < QD_ROOM_PIPES && !r; i++)
		if (p && qd_room_pipes[i].pipe == p)
			r = qd_room_pipes[i].small;
	pthread_mutex_unlock(&g_lock);
	return r;
}

//! vkCmdBindPipeline (quest1_scanout_cmds.c): the pipeline to bind instead of p, its twin without alpha over a stream (quest1_twin.h)
static VkPipeline qd_room_pipeline(VkPipeline p)
{
	if (!atomic_load(&qd_room_count))
		return p;
	const bool keyed = qcp_stream_keyed(), streaming = qs_streaming();
	static _Atomic int was = -1;
	if (atomic_exchange(&was, keyed) != keyed)
		LOG("room view: %s\n", keyed ? "the stream is keyed: the room view drawn without alpha, under it"
		                             : "the stream is not keyed: the room view drawn as SteamVR does");
	if (!keyed && !streaming)
		return p;
	VkPipeline r = p;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < QD_ROOM_PIPES; i++)
		if (qd_room_pipes[i].pipe == p) {
			if (q1_twin_drawn(qd_room_pipes[i].kind, keyed, streaming))
				r = qd_room_pipes[i].under;
			break;
		}
	pthread_mutex_unlock(&g_lock);
	return r;
}

static VkResult create_graphics_pipelines(VkDevice device, VkPipelineCache cache, uint32_t n,
                                          const VkGraphicsPipelineCreateInfo *ci, const VkAllocationCallbacks *alloc,
                                          VkPipeline *out)
{
	if (spirv_debug())
		for (uint32_t i = 0; i < n; i++)
			log_stages("graphics pipeline", ci[i].pStages, ci[i].stageCount);
	// scene mode: the 4x MSAA system layer made 1-sample (qs_scene_single_sample, quest1_scanout.c)
	VkGraphicsPipelineCreateInfo single[16];
	VkPipelineMultisampleStateCreateInfo ms[16];
	bool msaa = false;
	for (uint32_t i = 0; i < n; i++)
		msaa |= ci[i].pMultisampleState && qs_scene_single_sample(ci[i].pMultisampleState->rasterizationSamples);
	if (msaa && n <= 16) {
		for (uint32_t i = 0; i < n; i++) {
			single[i] = ci[i];
			if (ci[i].pMultisampleState && ci[i].pMultisampleState->rasterizationSamples != VK_SAMPLE_COUNT_1_BIT) {
				ms[i] = *ci[i].pMultisampleState;
				ms[i].rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
				ms[i].sampleShadingEnable = VK_FALSE;
				single[i].pMultisampleState = &ms[i];
			}
		}
		ci = single;
	}
	// distort_layered_identity.frag's pipelines: premultiplied colour and alpha blended over what is in the target (the
	// room view, drawn before the scene: the PC's chroma key, 2026-12-02). vrcompositor makes them opaque; the shader
	// gives alpha 1 unless a key colour is set, so the picture is the same without the key.
	VkGraphicsPipelineCreateInfo blended[16];
	VkPipelineColorBlendStateCreateInfo cbs[16];
	VkPipelineColorBlendAttachmentState att[16][4];
	bool keyed = false;
	for (uint32_t i = 0; i < n && n <= 16; i++)
		for (uint32_t s = 0; s < ci[i].stageCount; s++)
			keyed |= ci[i].pStages[s].stage == VK_SHADER_STAGE_FRAGMENT_BIT && module_is_keyed(ci[i].pStages[s].module) &&
			         ci[i].pColorBlendState && ci[i].pColorBlendState->attachmentCount <= 4;
	if (keyed) {
		for (uint32_t i = 0; i < n; i++) {
			blended[i] = ci[i];
			bool k = false;
			for (uint32_t s = 0; s < ci[i].stageCount; s++)
				k |= ci[i].pStages[s].stage == VK_SHADER_STAGE_FRAGMENT_BIT && module_is_keyed(ci[i].pStages[s].module);
			const VkPipelineColorBlendStateCreateInfo *cb = ci[i].pColorBlendState;
			if (!k || !cb || cb->attachmentCount > 4)
				continue;
			cbs[i] = *cb;
			for (uint32_t a = 0; a < cb->attachmentCount; a++) {
				att[i][a] = cb->pAttachments[a];
				att[i][a].blendEnable = VK_TRUE;
				att[i][a].srcColorBlendFactor = att[i][a].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				att[i][a].dstColorBlendFactor = att[i][a].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				att[i][a].colorBlendOp = att[i][a].alphaBlendOp = VK_BLEND_OP_ADD;
			}
			cbs[i].pAttachments = att[i];
			blended[i].pColorBlendState = &cbs[i];
		}
		ci = blended;
		LOG("graphics pipeline: distort_ps_layered blends (the chroma key)\n");
	}
	struct device *dev = device_of(device);
	cache = pc_cache(dev, cache);
	// a module that was refused before, and made to work by the rewrite: build it rewritten at once
	if (n == 1 && fixed_count && ci[0].stageCount <= 8 && retry_pipeline(device, cache, &ci[0], alloc, &out[0], true) == VK_SUCCESS) {
		pc_touch(dev);
		return VK_SUCCESS;
	}
	VkResult r = dev->CreateGraphicsPipelines(device, cache, n, ci, alloc, out);
	pc_touch(dev);
	if (spirv_debug())
		LOG("  -> %d, pipeline %p\n", r, n ? (void *)out[0] : NULL);
	if (r != VK_SUCCESS) {
		bool all = true;
		for (uint32_t i = 0; i < n; i++)
			if (!out[i]) {
				LOG("graphics pipeline %u of %u refused: %d\n", i, n, r);
				log_failed_pipeline(&ci[i]);
				if (retry_pipeline(device, cache, &ci[i], alloc, &out[i], false) != VK_SUCCESS) {
					dump_failed_modules(&ci[i]);
					all = false;
				}
			}
		if (all)
			r = VK_SUCCESS;
	}
	return r;
}

// Steam Link VR's insets, blended in by distort_layered_identity.frag (2026-12-03, qcp_inset_in_distortion): their
// places reach it as push constants, set as vrcompositor binds that shader's pipelines. vrcompositor's pipeline layouts
// have no push constants, so the layer gives each one it makes a fragment range for them (CreatePipelineLayout,
// quest1_compat_modules.c): all of vrcompositor's layouts get the same, so the ones it binds its descriptor sets with
// stay compatible with the pipelines'. The places came first from texels of the copy, read in every pixel: 2.4 ms of
// GPU a frame more than this (streambench.c).
struct qd_insets
{
	float place[2][4]; //!< per atlas half (top: the left eye), the inset over the wide view (u1 <= u0: none)
	float tile[2][4];  //!< the inset, in the copy (its uv: u0 v0 u1 v1; qcp_inset_views)
};

//! the distortion pass's pipelines and their twins without the chroma key (qd_plain_note). 128: vrcompositor keeps
//! more than 32 distortion pipelines alive once Steam's VR pages have been opened in the dashboard (2026-12-04, worn:
//! "more than 32 distortion pipelines" logged as the pages came up, the newer ones then without the insets and
//! without their twin, the key's code back in the pass)
#define QD_PLAIN_PIPES 128
static struct
{
	VkPipeline pipe, plain;
} qd_plain_pipes[QD_PLAIN_PIPES];

#define QD_INSET_PIPES 128
static struct
{
	VkPipeline pipe;
	VkPipelineLayout layout;
} qd_inset_pipes[QD_INSET_PIPES];

//! Whether p is one of the distortion pass's pipelines (quest1_compose.c).
static bool qd_is_distortion(VkPipeline p)
{
	bool r = false;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < QD_INSET_PIPES && !r && p; i++)
		r = qd_inset_pipes[i].pipe == p;
	pthread_mutex_unlock(&g_lock);
	return r;
}

//! Whether the layer gives vrcompositor's pipeline layouts the insets' push constants.
static bool qd_insets_pushed(void)
{
	static int on = -1;
	if (on < 0)
		on = strcmp(program_invocation_short_name, "vrcompositor") == 0 && qcp_inset_in_distortion();
	return on;
}

static void qd_insets_note(const VkGraphicsPipelineCreateInfo *ci, VkPipeline p)
{
	bool keyed = false;
	for (uint32_t s = 0; s < ci->stageCount; s++)
		keyed |= ci->pStages[s].stage == VK_SHADER_STAGE_FRAGMENT_BIT && module_is_keyed(ci->pStages[s].module);
	if (!keyed || !p || !qd_insets_pushed())
		return;
	pthread_mutex_lock(&g_lock);
	unsigned i = 0;
	while (i < QD_INSET_PIPES && qd_inset_pipes[i].pipe)
		i++;
	if (i < QD_INSET_PIPES) {
		qd_inset_pipes[i].pipe = p;
		qd_inset_pipes[i].layout = ci->layout;
	}
	pthread_mutex_unlock(&g_lock);
	if (i == QD_INSET_PIPES)
		LOG("stream: more than %d distortion pipelines: the insets are left out of the newer ones\n", QD_INSET_PIPES);
}

// The fragment shader's file of each of vrcompositor's pipelines (quest1_backdrop.c, and the trace of quest1_scanout_cmds.c)
#define QD_NAMED_PIPES 256
static struct
{
	VkPipeline pipe;
	const char *name;
	uint32_t stride; //!< its vertices', when their position comes first as three floats (0: not so)
	bool curved;     //!< its vertex shader bends the mesh
	uint8_t walls;   //!< enum q1w_kind
	bool ctrls;      //!< it can draw a controller as quest1_ctrls.c knows them, as `look` says
	struct qk_look look;
} qd_named_pipes[QD_NAMED_PIPES];
static pthread_mutex_t qd_named_lock = PTHREAD_MUTEX_INITIALIZER;

static void qd_named_put(VkPipeline p, const char *name, uint32_t stride, bool curved, uint8_t walls, const struct qk_look *look)
{
	if (!p)
		return;
	pthread_mutex_lock(&qd_named_lock);
	unsigned i = (unsigned)(((uint64_t)p >> 4) * 2654435761u) % QD_NAMED_PIPES, k = 0;
	while (k < QD_NAMED_PIPES && qd_named_pipes[i].pipe && qd_named_pipes[i].pipe != p)
		i = (i + 1) % QD_NAMED_PIPES, k++;
	if (k < QD_NAMED_PIPES) {
		qd_named_pipes[i].pipe = p;
		qd_named_pipes[i].name = name;
		qd_named_pipes[i].stride = stride;
		qd_named_pipes[i].curved = curved;
		qd_named_pipes[i].walls = walls;
		qd_named_pipes[i].ctrls = look != NULL;
		if (look)
			qd_named_pipes[i].look = *look;
	}
	pthread_mutex_unlock(&qd_named_lock);
}

//! vkDestroyPipeline. Those put after it move up, so that they are still found (as qbm_forget, quest1_backdrop.c). A destroyed one kept its
//! place: after QD_NAMED_PIPES different handles no new pipeline was known any more, until SteamVR restarted.
static void qd_named_forget(VkPipeline p)
{
	if (!p)
		return;
	pthread_mutex_lock(&qd_named_lock);
	unsigned i = (unsigned)(((uint64_t)p >> 4) * 2654435761u) % QD_NAMED_PIPES, k = 0;
	while (k < QD_NAMED_PIPES && qd_named_pipes[i].pipe && qd_named_pipes[i].pipe != p)
		i = (i + 1) % QD_NAMED_PIPES, k++;
	if (k < QD_NAMED_PIPES && qd_named_pipes[i].pipe) {
		unsigned free_at = i;
		for (k = 1; k < QD_NAMED_PIPES; k++) {
			i = (i + 1) % QD_NAMED_PIPES;
			if (!qd_named_pipes[i].pipe)
				break;
			const unsigned home = (unsigned)(((uint64_t)qd_named_pipes[i].pipe >> 4) * 2654435761u) % QD_NAMED_PIPES;
			if ((i - home) % QD_NAMED_PIPES >= (i - free_at) % QD_NAMED_PIPES) {
				qd_named_pipes[free_at] = qd_named_pipes[i];
				free_at = i;
			}
		}
		memset(&qd_named_pipes[free_at], 0, sizeof(qd_named_pipes[free_at]));
	}
	pthread_mutex_unlock(&qd_named_lock);
}

//! Whether ci draws the play area's walls as quest1_walls.c knows them: SteamVR 2.19.3's two shaders, by their code, and all that says how
//! their result gets into the eye. Another state: SteamVR's own way, with a line in the log.
static uint8_t qd_walls_kind(const VkGraphicsPipelineCreateInfo *ci)
{
	bool vs = false;
	uint8_t kind = Q1W_NONE;
	for (uint32_t s = 0; s < ci->stageCount; s++) {
		const VkShaderModule m = ci->pStages[s].module;
		vs |= module_file_is(m, Q1W_VS_SIZE, Q1W_VS_FNV);
		kind = module_file_is(m, Q1W_LINES_SIZE, Q1W_LINES_FNV) ? Q1W_LINES : module_file_is(m, Q1W_SQUARES_SIZE, Q1W_SQUARES_FNV) ? Q1W_SQUARES : kind;
	}
	if (!kind)
		return Q1W_NONE;
	const VkPipelineVertexInputStateCreateInfo *v = ci->pVertexInputState;
	const VkPipelineInputAssemblyStateCreateInfo *a = ci->pInputAssemblyState;
	const VkPipelineRasterizationStateCreateInfo *r = ci->pRasterizationState;
	const VkPipelineColorBlendStateCreateInfo *c = ci->pColorBlendState;
	const VkPipelineColorBlendAttachmentState *b = c && c->attachmentCount == 1 ? c->pAttachments : NULL;
	bool mesh = v && a && a->topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST && v->vertexBindingDescriptionCount == 1 &&
	            v->vertexAttributeDescriptionCount == 2 && v->pVertexBindingDescriptions[0].binding == 0 &&
	            v->pVertexBindingDescriptions[0].stride == 20 && v->pVertexBindingDescriptions[0].inputRate == VK_VERTEX_INPUT_RATE_VERTEX;
	for (int i = 0; i < 2 && mesh; i++) {
		const VkVertexInputAttributeDescription *t = &v->pVertexAttributeDescriptions[i];
		mesh = t->binding == 0 && ((t->location == 0 && t->offset == 0 && t->format == VK_FORMAT_R32G32B32_SFLOAT) ||
		                           (t->location == 1 && t->offset == 12 && t->format == VK_FORMAT_R32G32_SFLOAT));
	}
	const bool over = b && b->blendEnable && b->srcColorBlendFactor == VK_BLEND_FACTOR_ONE &&
	                  b->dstColorBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA && b->colorBlendOp == VK_BLEND_OP_ADD &&
	                  b->srcAlphaBlendFactor == VK_BLEND_FACTOR_ONE && b->dstAlphaBlendFactor == VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA &&
	                  b->alphaBlendOp == VK_BLEND_OP_ADD && b->colorWriteMask == 0xf;
	const bool plain = r && r->cullMode == VK_CULL_MODE_NONE && r->polygonMode == VK_POLYGON_MODE_FILL && !r->rasterizerDiscardEnable;
	const bool ok = vs && ci->stageCount == 2 && mesh && over && plain;
	static _Atomic int logged;
	if (!ok && atomic_fetch_add(&logged, 1) < 8)
		LOG("the play area's walls: a pipeline not as known (vertex shader %d, mesh %d, cull %d, blend %d: %d %d / %d %d, mask 0x%x): "
		    "vrcompositor draws it\n", vs, mesh, r ? (int)r->cullMode : -1, b ? (int)b->blendEnable : -1, b ? (int)b->srcColorBlendFactor : 0,
		    b ? (int)b->dstColorBlendFactor : 0, b ? (int)b->srcAlphaBlendFactor : 0, b ? (int)b->dstAlphaBlendFactor : 0,
		    b ? b->colorWriteMask : 0);
	return ok ? kind : Q1W_NONE;
}

//! What the layer's own pipeline needs to draw as ci does (quest1_ctrls_draw.c). False: there is something in it that it does not know
static bool qd_ctrls_look_of(const VkGraphicsPipelineCreateInfo *ci, uint32_t stride, struct qk_look *l)
{
	memset(l, 0, sizeof(*l)); // (they are compared as bytes)
	const VkPipelineVertexInputStateCreateInfo *v = ci->pVertexInputState;
	const VkPipelineInputAssemblyStateCreateInfo *a = ci->pInputAssemblyState;
	const VkPipelineRasterizationStateCreateInfo *r = ci->pRasterizationState;
	const VkPipelineDepthStencilStateCreateInfo *z = ci->pDepthStencilState;
	const VkPipelineColorBlendStateCreateInfo *c = ci->pColorBlendState;
	if (!v || !a || a->topology != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST || !r || r->polygonMode != VK_POLYGON_MODE_FILL || r->rasterizerDiscardEnable || r->depthBiasEnable || !z ||
	    z->stencilTestEnable || !c || c->attachmentCount != 1)
		return false;
	const VkPipelineColorBlendAttachmentState *b = c->pAttachments;
	if (b->colorWriteMask != 0xf || (b->blendEnable && (b->colorBlendOp != VK_BLEND_OP_ADD || b->alphaBlendOp != VK_BLEND_OP_ADD || b->srcColorBlendFactor > VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA ||
	                                                    b->dstColorBlendFactor > VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA)))
		return false;
	bool uv = false;
	for (uint32_t i = 0; i < v->vertexAttributeDescriptionCount; i++) {
		const VkVertexInputAttributeDescription *t = &v->pVertexAttributeDescriptions[i];
		if (t->format != VK_FORMAT_R32G32_SFLOAT || t->binding != 0)
			continue;
		if (uv) // (two of them: which?)
			return false;
		uv = true;
		l->uv_at = (uint8_t)t->offset;
	}
	l->stride = (uint8_t)stride;
	l->cull = (uint8_t)r->cullMode;
	l->front = (uint8_t)r->frontFace;
	l->z_test = z->depthTestEnable != 0;
	l->z_write = z->depthWriteEnable != 0;
	l->z_op = (uint8_t)z->depthCompareOp;
	if (b->blendEnable) {
		l->blend = 1;
		l->src = (uint8_t)b->srcColorBlendFactor, l->dst = (uint8_t)b->dstColorBlendFactor;
		l->src_a = (uint8_t)b->srcAlphaBlendFactor, l->dst_a = (uint8_t)b->dstAlphaBlendFactor;
	}
	return uv;
}

static void qd_named_note(const VkGraphicsPipelineCreateInfo *ci, VkPipeline p)
{
	const char *fs = NULL, *vs = NULL;
	for (uint32_t s = 0; s < ci->stageCount; s++)
		*(ci->pStages[s].stage == VK_SHADER_STAGE_FRAGMENT_BIT ? &fs : &vs) = module_file_name(ci->pStages[s].module);
	const VkPipelineVertexInputStateCreateInfo *v = ci->pVertexInputState;
	bool first = false;
	for (uint32_t i = 0; v && i < v->vertexAttributeDescriptionCount; i++)
		first |= v->pVertexAttributeDescriptions[i].location == 0 && v->pVertexAttributeDescriptions[i].binding == 0 &&
		         v->pVertexAttributeDescriptions[i].offset == 0 && v->pVertexAttributeDescriptions[i].format == VK_FORMAT_R32G32B32_SFLOAT;
	const uint32_t stride = first && vs && v->vertexBindingDescriptionCount == 1 && v->pVertexBindingDescriptions[0].binding == 0
	                            ? v->pVertexBindingDescriptions[0].stride
	                            : 0;
	struct qk_look look;
	const bool fades = fs && strcmp(fs, "distort_geom_syntheticalpha_ps.spv") == 0;
	const bool ctrls = vs && fs && (fades || strcmp(fs, "distort_geom_ps.spv") == 0) && (!strstr(vs, "curved") || !fades) && (stride == 20 || stride == 32) && qd_ctrls_look_of(ci, stride, &look);
	look.fades = fades;
	look.bent = ctrls && strstr(vs, "curved") != NULL;
	qd_named_put(p, fs, stride, vs && strstr(vs, "curved"), qd_walls_kind(ci), ctrls ? &look : NULL);
}

//! The file of the fragment shader of pipeline p, NULL when it is not one of SteamVR's
static const char *qd_pipeline_name(VkPipeline p)
{
	const char *r = NULL;
	pthread_mutex_lock(&qd_named_lock);
	unsigned i = (unsigned)(((uint64_t)p >> 4) * 2654435761u) % QD_NAMED_PIPES;
	for (unsigned k = 0; k < QD_NAMED_PIPES && qd_named_pipes[i].pipe && !r; k++, i = (i + 1) % QD_NAMED_PIPES)
		if (qd_named_pipes[i].pipe == p) {
			r = qd_named_pipes[i].name;
			break;
		}
	pthread_mutex_unlock(&qd_named_lock);
	return r;
}

//! What of the play area's walls pipeline p draws: enum q1w_kind
static uint8_t qd_pipeline_walls(VkPipeline p)
{
	uint8_t r = Q1W_NONE;
	pthread_mutex_lock(&qd_named_lock);
	unsigned i = (unsigned)(((uint64_t)p >> 4) * 2654435761u) % QD_NAMED_PIPES;
	for (unsigned k = 0; k < QD_NAMED_PIPES && qd_named_pipes[i].pipe; k++, i = (i + 1) % QD_NAMED_PIPES)
		if (qd_named_pipes[i].pipe == p) {
			r = qd_named_pipes[i].walls;
			break;
		}
	pthread_mutex_unlock(&qd_named_lock);
	return r;
}

//! How pipeline p's vertices lie in their buffer, 20 or 32 bytes each with the position first, and whether its shader bends the mesh.
//! False: not one of SteamVR's, or other vertices.
static bool qd_pipeline_mesh(VkPipeline p, uint32_t *stride, bool *curved)
{
	bool ok = false;
	pthread_mutex_lock(&qd_named_lock);
	unsigned i = (unsigned)(((uint64_t)p >> 4) * 2654435761u) % QD_NAMED_PIPES;
	for (unsigned k = 0; k < QD_NAMED_PIPES && qd_named_pipes[i].pipe && !ok; k++, i = (i + 1) % QD_NAMED_PIPES)
		if (qd_named_pipes[i].pipe == p) {
			*stride = qd_named_pipes[i].stride;
			*curved = qd_named_pipes[i].curved;
			ok = *stride == 20 || *stride == 32;
			break;
		}
	pthread_mutex_unlock(&qd_named_lock);
	return ok;
}

//! How pipeline p draws, when it is one that a controller's model may be drawn with
static bool qd_ctrls_look(VkPipeline p, struct qk_look *look)
{
	bool ok = false;
	pthread_mutex_lock(&qd_named_lock);
	unsigned i = (unsigned)(((uint64_t)p >> 4) * 2654435761u) % QD_NAMED_PIPES;
	for (unsigned k = 0; k < QD_NAMED_PIPES && qd_named_pipes[i].pipe; k++, i = (i + 1) % QD_NAMED_PIPES)
		if (qd_named_pipes[i].pipe == p) {
			ok = qd_named_pipes[i].ctrls;
			*look = qd_named_pipes[i].look;
			break;
		}
	pthread_mutex_unlock(&qd_named_lock);
	return ok;
}

//! vkDestroyPipeline: a distortion pipeline is forgotten (its handle may come back as another pipeline's)
static VKAPI_ATTR void VKAPI_CALL DestroyPipeline(VkDevice device, VkPipeline p, const VkAllocationCallbacks *alloc)
{
	VkPipeline plain = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < QD_INSET_PIPES; i++)
		if (qd_inset_pipes[i].pipe == p)
			qd_inset_pipes[i].pipe = VK_NULL_HANDLE;
	for (unsigned i = 0; i < QD_PLAIN_PIPES; i++)
		if (qd_plain_pipes[i].pipe == p && p) {
			plain = qd_plain_pipes[i].plain;
			qd_plain_pipes[i].pipe = qd_plain_pipes[i].plain = VK_NULL_HANDLE;
		}
	pthread_mutex_unlock(&g_lock);
	if (plain)
		device_of(device)->DestroyPipeline(device, plain, alloc);
	qd_room_forget(device, p, alloc);
	qd_named_forget(p);
	device_of(device)->DestroyPipeline(device, p, alloc);
}

//! After vkCmdBindPipeline (quest1_scanout_cmds.c): the insets' places for distort_layered_identity.frag
static void qd_push_insets(VkCommandBuffer cb, VkPipeline p)
{
	VkPipelineLayout layout = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < QD_INSET_PIPES && !layout; i++)
		if (qd_inset_pipes[i].pipe == p)
			layout = qd_inset_pipes[i].layout;
	pthread_mutex_unlock(&g_lock);
	if (!layout)
		return;
	struct qd_insets in = {{{0}}};
	struct q1_views v;
	float view[2][4];
	const uint32_t fw = atomic_load(&qcp_frame_w), fh = atomic_load(&qcp_frame_h);
	// only while the stream shows: its picture is then the only app texture (the shader checks no texture's size: that
	// cost 0.5 ms of GPU a frame)
	const bool streaming = ns_since(&qs_stream_ns) < 500000000ull;
	if (fw && fh && streaming && qcp_views(&v) && qcp_inset_views(&v, view))
		for (int e = 0; e < 2; e++) {
			const float *w = v.wide[e];
			const int h = (w[1] + w[3]) * 0.5f < 0.5f ? 0 : 1;
			memcpy(in.place[h], v.inset[e], sizeof(in.place[h]));
			memcpy(in.tile[h], view[h], sizeof(in.tile[h]));
		}
	static PFN_vkCmdPushConstants push;
	if (!push)
		push = (PFN_vkCmdPushConstants)device_of(cb)->gdpa(device_of(cb)->handle, "vkCmdPushConstants");
	push(cb, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(in), &in);
}

// The distortion pass's pipelines (distort_layered_identity.frag) each have a twin made with that shader without the
// chroma key (NO_KEY), bound instead while the stream's pictures are not keyed (vrlink's submit flags, the same test as
// the room view's twins: qcp_stream_keyed). The key's code alone, never run without a key, cost ~0.85 ms of GPU a
// frame (2026-12-03, tools/headset-dev/streamsim.cpp at 710 MHz: fewer pixels in flight).
static void qd_plain_note(VkDevice device, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo *ci,
                          const VkAllocationCallbacks *alloc, VkPipeline p)
{
	VkShaderModule plain = VK_NULL_HANDLE;
	uint32_t fs = 0;
	for (uint32_t s = 0; s < ci->stageCount && s < 8 && !plain; s++)
		if (ci->pStages[s].stage == VK_SHADER_STAGE_FRAGMENT_BIT && (plain = module_plain_of(ci->pStages[s].module)))
			fs = s;
	if (!plain || !p)
		return;
	VkPipelineShaderStageCreateInfo st[8];
	memcpy(st, ci->pStages, ci->stageCount * sizeof(st[0]));
	st[fs].module = plain;
	VkGraphicsPipelineCreateInfo v = *ci;
	v.pStages = st;
	v.flags &= ~VK_PIPELINE_CREATE_DERIVATIVE_BIT;
	v.basePipelineHandle = VK_NULL_HANDLE;
	v.basePipelineIndex = -1;
	VkPipeline twin = VK_NULL_HANDLE;
	VkResult r = create_graphics_pipelines(device, cache, 1, &v, alloc, &twin); // (the layer's own path, as p)
	if (r != VK_SUCCESS || !twin) {
		LOG("stream: the distortion pipeline's twin without the chroma key refused: %d%c", r, 10);
		return;
	}
	pthread_mutex_lock(&g_lock);
	unsigned i = 0;
	while (i < QD_PLAIN_PIPES && qd_plain_pipes[i].pipe)
		i++;
	if (i < QD_PLAIN_PIPES) {
		qd_plain_pipes[i].pipe = p;
		qd_plain_pipes[i].plain = twin;
		twin = VK_NULL_HANDLE;
	}
	pthread_mutex_unlock(&g_lock);
	if (twin)
		device_of(device)->DestroyPipeline(device, twin, alloc);
}

//! At vkCmdBindPipeline (quest1_scanout_cmds.c): the distortion pipeline without the chroma key while the stream's
//! pictures are not keyed
static VkPipeline qd_plain_pipeline(VkPipeline p)
{
	VkPipeline r = p;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < QD_PLAIN_PIPES; i++)
		if (qd_plain_pipes[i].pipe == p && p) {
			r = qd_plain_pipes[i].plain;
			break;
		}
	pthread_mutex_unlock(&g_lock);
	return r != p && !qcp_stream_keyed() ? r : p;
}

static _Atomic unsigned g_gfx_timing_seq, g_comp_timing_seq;

static VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t n,
                                                              const VkGraphicsPipelineCreateInfo *ci,
                                                              const VkAllocationCallbacks *alloc, VkPipeline *out)
{
	uint64_t t0 = now_ns();
	VkResult r = create_graphics_pipelines(device, cache, n, ci, alloc, out);
	uint64_t us = (now_ns() - t0) / 1000;
	unsigned seq = atomic_fetch_add(&g_gfx_timing_seq, 1) + 1;
	LOG("timing: graphics pipeline #%u n=%u %llu us cache %zu KB\n", seq, n, (unsigned long long)us,
	    pc_size_kb(device_of(device)));
	for (uint32_t i = 0; i < n; i++) {
		qd_named_note(&ci[i], out[i]);
		qd_insets_note(&ci[i], out[i]);
		qd_room_note(device, cache, &ci[i], alloc, out[i]);
		qd_plain_note(device, cache, &ci[i], alloc, out[i]);
	}
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateComputePipelines(VkDevice device, VkPipelineCache cache, uint32_t n,
                                                             const VkComputePipelineCreateInfo *ci,
                                                             const VkAllocationCallbacks *alloc, VkPipeline *out)
{
	if (spirv_debug())
		for (uint32_t i = 0; i < n; i++)
			log_stages("compute pipeline", &ci[i].stage, 1);
	struct device *dev = device_of(device);
	uint64_t t0 = now_ns();
	VkResult r = dev->CreateComputePipelines(device, pc_cache(dev, cache), n, ci, alloc, out);
	uint64_t us = (now_ns() - t0) / 1000;
	pc_touch(dev);
	unsigned seq = atomic_fetch_add(&g_comp_timing_seq, 1) + 1;
	LOG("timing: compute pipeline #%u n=%u %llu us\n", seq, n, (unsigned long long)us);
	if (spirv_debug())
		LOG("  -> %d\n", r);
	return r;
}
