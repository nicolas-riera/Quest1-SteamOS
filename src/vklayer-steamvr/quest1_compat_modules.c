// quest1_compat_modules: shader modules (their code kept for retries, the identity distortion), layouts and render passes.
// Part of quest1_compat.c (included by it, in this order: one translation unit).

// The code of every live module (as given to the driver), for the pipeline retry of CreateGraphicsPipelines.
#define MOD_CODES 2048
static struct { VkShaderModule module; uint32_t *code; uint32_t words; } mod_codes[MOD_CODES];
static unsigned mod_code_next;

static void mod_code_put(VkShaderModule m, const uint32_t *code, uint32_t words)
{
	uint32_t *c = malloc(words * sizeof(uint32_t));
	if (!c)
		return;
	memcpy(c, code, words * sizeof(uint32_t));
	pthread_mutex_lock(&g_lock);
	unsigned slot = MOD_CODES;
	for (unsigned i = 0; i < MOD_CODES && slot == MOD_CODES; i++)
		if (!mod_codes[i].module)
			slot = i;
	if (slot == MOD_CODES) // full: replace the oldest entries round robin
		slot = mod_code_next++ % MOD_CODES;
	free(mod_codes[slot].code);
	mod_codes[slot].module = m;
	mod_codes[slot].code = c;
	mod_codes[slot].words = words;
	pthread_mutex_unlock(&g_lock);
}

//! A malloc'ed copy of a module's code, or NULL.
static uint32_t *mod_code_get(VkShaderModule m, uint32_t *words)
{
	uint32_t *c = NULL;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < MOD_CODES; i++)
		if (mod_codes[i].module == m && m && (c = malloc(mod_codes[i].words * sizeof(uint32_t)))) {
			memcpy(c, mod_codes[i].code, mod_codes[i].words * sizeof(uint32_t));
			*words = mod_codes[i].words;
			break;
		}
	pthread_mutex_unlock(&g_lock);
	return c;
}

// The modules made from distort_layered_identity.frag: their pipelines blend (the chroma key, quest1_compat_pipelines.c);
// each with its twin without the chroma key (NO_KEY), when the version has one
#define KEYED_MODULES 16
static VkShaderModule keyed_modules[KEYED_MODULES], plain_modules[KEYED_MODULES];

//! The twin of keyed module m without the chroma key, or VK_NULL_HANDLE
static VkShaderModule module_plain_of(VkShaderModule m)
{
	VkShaderModule r = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < KEYED_MODULES && !r; i++)
		if (m && keyed_modules[i] == m)
			r = plain_modules[i];
	pthread_mutex_unlock(&g_lock);
	return r;
}

static bool module_is_keyed(VkShaderModule m)
{
	bool r = false;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < KEYED_MODULES && !r; i++)
		r = m && keyed_modules[i] == m;
	pthread_mutex_unlock(&g_lock);
	return r;
}

#define ROOM_MODULES 256
static struct
{
	VkShaderModule m;
	const char *name;
} room_modules[ROOM_MODULES];

static VKAPI_ATTR void VKAPI_CALL DestroyShaderModule(VkDevice device, VkShaderModule m, const VkAllocationCallbacks *alloc)
{
	VkShaderModule plain = VK_NULL_HANDLE;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < KEYED_MODULES; i++)
		if (keyed_modules[i] == m && m) {
			keyed_modules[i] = VK_NULL_HANDLE;
			plain = plain_modules[i];
			plain_modules[i] = VK_NULL_HANDLE;
		}
	for (unsigned i = 0; i < ROOM_MODULES; i++)
		if (room_modules[i].m == m)
			room_modules[i].m = VK_NULL_HANDLE;
	for (unsigned i = 0; i < MOD_CODES; i++)
		if (mod_codes[i].module == m && m) {
			free(mod_codes[i].code);
			mod_codes[i].module = VK_NULL_HANDLE;
			mod_codes[i].code = NULL;
		}
	pthread_mutex_unlock(&g_lock);
	if (plain)
		device_of(device)->DestroyShaderModule(device, plain, NULL);
	device_of(device)->DestroyShaderModule(device, m, alloc);
}

// vrcompositor's distortion pass with overlays (distort_ps_layered, SteamVR 2.x: 7724 bytes, its FNV-1a below) reads
// the app's eye and the overlays' layer once per colour channel: six texture reads a pixel over both eyes' buffers
// (1500x1664 here; 2.7 to 5 ms an eye measured when that pass did the lens, 2026-11-02). With Monado doing the lens
// (/etc/quest1-warp-lens "1" or "2") driver_quest1's distortion is an identity and the three reads of each are at
// one place, so distort_layered_identity.frag reads each once and gives the same picture. The pass runs while
// Steam Link VR streams (quest1_scanout.c). Known versions: SteamVR 2.17.10 (the Frame's 0.3.0) and 2.19.3 (0.5.9,
// another uniform layout: the .frag's STEAMVR_2_19); any other version of SteamVR's shader is left as it is.
#include "quest1_distort_spv.h"
#include "quest1_room_spv.h"
#include "quest1_model_spv.h"
static const struct {
	size_t size;
	uint64_t fnv;
	const uint32_t *identity;
	size_t identity_size;
	const uint32_t *plain; //!< without the chroma key (NO_KEY), or NULL
	size_t plain_size;
	const char *version;
} distort_layered[] = {
	{7724, 0x2151f5242dccf0a6ull, distort_layered_identity_frag, sizeof(distort_layered_identity_frag), NULL, 0, "2.17"},
	{7896, 0xc854a56d1d36b547ull, distort_layered_identity_2_19_frag, sizeof(distort_layered_identity_2_19_frag),
	 distort_layered_identity_2_19_plain_frag, sizeof(distort_layered_identity_2_19_plain_frag), "2.19"},
};

static bool distort_is_identity(void)
{
	static int on = -1;
	if (on < 0) {
		FILE *f = fopen("/etc/quest1-warp-lens", "r");
		int c = f ? fgetc(f) : 0;
		if (f)
			fclose(f);
		on = c == '1' || c == '2';
	}
	return on;
}

// The entry of distort_layered that ci is, or -1
static int distort_layered_version(const VkShaderModuleCreateInfo *ci)
{
	for (size_t v = 0; v < sizeof(distort_layered) / sizeof(distort_layered[0]); v++) {
		if (ci->codeSize != distort_layered[v].size)
			continue;
		uint64_t h = 0xcbf29ce484222325ull;
		const uint8_t *p = (const uint8_t *)ci->pCode;
		for (size_t i = 0; i < ci->codeSize; i++)
			h = (h ^ p[i]) * 0x100000001b3ull;
		if (h == distort_layered[v].fnv)
			return (int)v;
	}
	return -1;
}

// What a draw of vrcompositor's is, by its fragment shader's file in /opt/steamvr/resources/shaders/vulkan, found by comparing the code:
// the room view (the passthrough cameras: tracked_camera_*_ps, quest1_compat_pipelines.c, qd_room_pipeline) and the surroundings of
// SteamVR's home (quest1_backdrop.c).
#include <glob.h>
#define ROOM_FILES 256
static struct
{
	size_t size;
	uint64_t fnv;
	char name[80];
} room_files[ROOM_FILES];
static unsigned room_nfiles;
static pthread_once_t room_once = PTHREAD_ONCE_INIT;

static uint64_t fnv1a(const void *p, size_t n)
{
	uint64_t h = 0xcbf29ce484222325ull;
	for (size_t i = 0; i < n; i++)
		h = (h ^ ((const uint8_t *)p)[i]) * 0x100000001b3ull;
	return h;
}

static void room_files_load(void)
{
	glob_t g;
	if (glob("/opt/steamvr/resources/shaders/vulkan/*_[pv]s.spv", 0, NULL, &g) != 0)
		return;
	for (size_t i = 0; i < g.gl_pathc && room_nfiles < ROOM_FILES; i++) {
		FILE *f = fopen(g.gl_pathv[i], "rb");
		if (!f)
			continue;
		uint8_t *b = NULL;
		long n = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
		if (n > 0 && n < (8 << 20) && fseek(f, 0, SEEK_SET) == 0 && (b = malloc((size_t)n)) &&
		    fread(b, 1, (size_t)n, f) == (size_t)n) {
			const char *base = strrchr(g.gl_pathv[i], '/');
			room_files[room_nfiles].size = (size_t)n;
			room_files[room_nfiles].fnv = fnv1a(b, (size_t)n);
			snprintf(room_files[room_nfiles].name, sizeof(room_files[0].name), "%s", base ? base + 1 : g.gl_pathv[i]);
			room_nfiles++;
		}
		free(b);
		fclose(f);
	}
	globfree(&g);
}

//! The file name of SteamVR's fragment shader that ci is, or NULL
static const char *room_file_of(const VkShaderModuleCreateInfo *ci)
{
	if (strcmp(program_invocation_short_name, "vrcompositor") != 0)
		return NULL;
	pthread_once(&room_once, room_files_load);
	uint64_t h = 0;
	for (unsigned i = 0; i < room_nfiles; i++)
		if (ci->codeSize == room_files[i].size && (h || (h = fnv1a(ci->pCode, ci->codeSize))) && h == room_files[i].fnv)
			return room_files[i].name;
	return NULL;
}

//! The fragment shader of SteamVR's that module m is, or NULL
static const char *module_file_name(VkShaderModule m)
{
	const char *r = NULL;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < ROOM_MODULES && !r; i++)
		if (m && room_modules[i].m == m)
			r = room_modules[i].name;
	pthread_mutex_unlock(&g_lock);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo *ci,
                                                         const VkAllocationCallbacks *alloc, VkShaderModule *out)
{
	const char *room = room_file_of(ci);
	VkShaderModuleCreateInfo rewritten, identity;
	uint32_t *code = NULL, words = 0;
	int v = distort_layered_version(ci);
	bool keyed = false;
	if (v >= 0 && distort_is_identity()) {
		keyed = true;
		identity = *ci;
		identity.pCode = distort_layered[v].identity;
		identity.codeSize = distort_layered[v].identity_size;
		ci = &identity;
		LOG("shader module: distort_ps_layered (SteamVR %s) with one read per texture (the distortion is an identity)\n",
		    distort_layered[v].version);
		if (strcmp(distort_layered[v].version, "2.19") == 0)
			atomic_store(&qmc_219, 1); // its uniforms are known (quest1_compose.c)
	}
	// the room view's shader for gray frames (room_view_gray.frag: our provider's cameras are gray)
	VkShaderModuleCreateInfo gray;
	if (room && !strcmp(room, "tracked_camera_reprojection_simplified_rgb_nv12_ps.spv")) {
		gray = *ci;
		gray.pCode = room_view_gray_frag;
		gray.codeSize = sizeof(room_view_gray_frag);
		ci = &gray;
		LOG("shader module: %s replaced by room_view_gray.frag\n", room);
	}
	// the controllers' models: their texture read at the detail shown (geom_model.frag), SteamVR 2.19.3's file only
	if (ci->codeSize == 5020 && strcmp(program_invocation_short_name, "vrcompositor") == 0 &&
	    fnv1a(ci->pCode, ci->codeSize) == 0xf1706904854378eeull) { // distort_geom_ps.spv
		gray = *ci;
		gray.pCode = geom_model_frag;
		gray.codeSize = sizeof(geom_model_frag);
		ci = &gray;
		LOG("shader module: distort_geom_ps (SteamVR 2.19.3) replaced by geom_model.frag\n");
	}
	if (ci->codeSize >= 20 && ci->pCode[0] == 0x07230203 && !getenv("QUEST1_COMPAT_NO_SPIRV_REWRITE") &&
	    (code = rewrite_layer_builtins(ci->pCode, ci->codeSize / 4, &words))) {
		rewritten = *ci;
		rewritten.pCode = code;
		rewritten.codeSize = words * 4;
		ci = &rewritten;
		LOG("shader module: gl_Layer/gl_ViewportIndex turned into private variables\n");
	}
	const char *dbg = spirv_debug() ? getenv("QUEST1_COMPAT_SPIRV") : NULL;
	if (dbg && ci->codeSize >= 20 && ci->pCode[0] == 0x07230203) {
		unsigned n = atomic_fetch_add(&counter, 1);
		char caps[512] = "";
		size_t len = 0;
		const uint32_t *w = ci->pCode, words = ci->codeSize / 4;
		for (uint32_t i = 5; i < words;) {
			uint32_t op = w[i] & 0xffff, wc = w[i] >> 16;
			if (wc == 0)
				break;
			if (op == 17 && wc >= 2 && len < sizeof(caps) - 12) // OpCapability
				len += snprintf(caps + len, sizeof(caps) - len, " %u", w[i + 1]);
			if (op == 54) // OpFunction: the preamble is over
				break;
			i += wc;
		}
		LOG("shader module %u: %zu bytes, capabilities%s\n", n, ci->codeSize, caps);
		if (atoi(dbg) >= 2) {
			char path[64];
			mkdir("/tmp/quest1-spirv", 0777);
			snprintf(path, sizeof(path), "/tmp/quest1-spirv/%u.spv", n);
			FILE *f = fopen(path, "wb");
			if (f) {
				fwrite(ci->pCode, 1, ci->codeSize, f);
				fclose(f);
			}
		}
	}
	VkResult r = device_of(device)->CreateShaderModule(device, ci, alloc, out);
	if (r == VK_SUCCESS && ci->codeSize >= 20 && ci->pCode[0] == 0x07230203)
		mod_code_put(*out, ci->pCode, (uint32_t)(ci->codeSize / 4));
	if (r == VK_SUCCESS && room) {
		pthread_mutex_lock(&g_lock);
		for (unsigned i = 0; i < ROOM_MODULES; i++)
			if (!room_modules[i].m) {
				room_modules[i].m = *out;
				room_modules[i].name = room;
				break;
			}
		pthread_mutex_unlock(&g_lock);
	}
	if (r == VK_SUCCESS && keyed) {
		VkShaderModule plain = VK_NULL_HANDLE;
		VkShaderModuleCreateInfo pc = identity;
		pc.pCode = distort_layered[v].plain;
		pc.codeSize = distort_layered[v].plain_size;
		if (pc.pCode && device_of(device)->CreateShaderModule(device, &pc, NULL, &plain) != VK_SUCCESS)
			plain = VK_NULL_HANDLE;
		pthread_mutex_lock(&g_lock);
		for (unsigned i = 0; i < KEYED_MODULES; i++)
			if (!keyed_modules[i]) {
				keyed_modules[i] = *out;
				plain_modules[i] = plain;
				plain = VK_NULL_HANDLE;
				break;
			}
		pthread_mutex_unlock(&g_lock);
		if (plain)
			device_of(device)->DestroyShaderModule(device, plain, NULL);
	}
	free(code);
	if (dbg && r == VK_SUCCESS) {
		pthread_mutex_lock(&g_lock);
		spv_modules[spv_count++ % 1024] = (struct spv_entry){*out, atomic_load(&counter) - 1};
		pthread_mutex_unlock(&g_lock);
	}
	return r;
}

static int spv_index(VkShaderModule m)
{
	int r = -1;
	pthread_mutex_lock(&g_lock);
	for (unsigned i = 0; i < 1024; i++)
		if (spv_modules[i].module == m)
			r = (int)spv_modules[i].index;
	pthread_mutex_unlock(&g_lock);
	return r;
}

static void log_stages(const char *what, const VkPipelineShaderStageCreateInfo *st, uint32_t n)
{
	char buf[256] = "";
	size_t len = 0;
	for (uint32_t i = 0; i < n && len < sizeof(buf) - 32; i++)
		len += snprintf(buf + len, sizeof(buf) - len, " stage 0x%x=module %d", st[i].stage, spv_index(st[i].module));
	LOG("%s:%s\n", what, buf);
}

// Descriptions of the descriptor set layouts, pipeline layouts and render passes created, by handle, so that a refused
// graphics pipeline can be logged with what it was built against (log_failed_pipeline).
#define OBJ_DESCS 1024
static struct { uint64_t handle; char text[480]; } obj_descs[OBJ_DESCS];
static unsigned obj_desc_next;

static void obj_desc_set(uint64_t handle, const char *text)
{
	pthread_mutex_lock(&g_lock);
	unsigned i = obj_desc_next++ % OBJ_DESCS;
	obj_descs[i].handle = handle;
	snprintf(obj_descs[i].text, sizeof(obj_descs[i].text), "%s", text);
	pthread_mutex_unlock(&g_lock);
}

static void obj_desc_copy(uint64_t handle, char *out, size_t n)
{
	pthread_mutex_lock(&g_lock);
	for (unsigned a = 1; a <= OBJ_DESCS && handle; a++) { // the newest record of a handle (handles are reused)
		unsigned i = (obj_desc_next - a) % OBJ_DESCS;
		if (obj_descs[i].handle == handle) {
			snprintf(out, n, "%s", obj_descs[i].text);
			break;
		}
	}
	pthread_mutex_unlock(&g_lock);
}

static void obj_desc_log(const char *what, uint64_t handle)
{
	pthread_mutex_lock(&g_lock);
	for (unsigned a = 1; a <= OBJ_DESCS && handle; a++) { // the newest record of a handle (handles are reused)
		unsigned i = (obj_desc_next - a) % OBJ_DESCS;
		if (obj_descs[i].handle == handle) {
			LOG("  %s %p: %s\n", what, (void *)handle, obj_descs[i].text);
			break;
		}
	}
	pthread_mutex_unlock(&g_lock);
}

// Which bindings each descriptor set layout has, for which stages, and the set layouts of each pipeline layout.
#define LAYOUTS 1024
static struct { uint64_t handle; uint32_t n; uint32_t binding[64], stages[64]; } set_layouts[LAYOUTS];
static struct { uint64_t handle; uint32_t n; uint64_t sets[8]; } pipe_layouts[LAYOUTS];
static unsigned set_layout_next, pipe_layout_next;

//! Whether the pipeline layout gives (set, binding) to the stage; true when the layouts are unknown.
//! The newest record of a handle is the one that counts: the driver gives a destroyed layout's handle to a new one, and
//! the oldest record (found first before) had described another layout. The rewrite of a refused pipeline then kept a
//! descriptor read the real layout lacks, the pipeline was refused again and vrcompositor crashed (2026-11-20, the
//! roomview pipeline as the tracking was lost: its layout's handle was in the table twice).
static bool layout_has(uint64_t pl, uint32_t set, uint32_t binding, uint32_t stage)
{
	bool known = false, has = false;
	pthread_mutex_lock(&g_lock);
	for (unsigned a = 1; a <= LAYOUTS && pl; a++) {
		unsigned i = (pipe_layout_next - a) % LAYOUTS;
		if (pipe_layouts[i].handle != pl)
			continue;
		if (set >= pipe_layouts[i].n) {
			known = true;
			break;
		}
		uint64_t sl = pipe_layouts[i].sets[set];
		for (unsigned b = 1; b <= LAYOUTS && sl; b++) {
			unsigned j = (set_layout_next - b) % LAYOUTS;
			if (set_layouts[j].handle != sl)
				continue;
			known = true;
			for (uint32_t k = 0; k < set_layouts[j].n; k++)
				if (set_layouts[j].binding[k] == binding)
					has = (set_layouts[j].stages[k] & stage) != 0;
			break;
		}
		break;
	}
	pthread_mutex_unlock(&g_lock);
	return !known || has;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo *ci,
                                                                const VkAllocationCallbacks *alloc,
                                                                VkDescriptorSetLayout *out)
{
	VkResult r = device_of(device)->CreateDescriptorSetLayout(device, ci, alloc, out);
	if (r == VK_SUCCESS) {
		char buf[480];
		size_t len = (size_t)snprintf(buf, sizeof(buf), "flags 0x%x pNext %s:", ci->flags, ci->pNext ? "set" : "none");
		for (uint32_t i = 0; i < ci->bindingCount && len < sizeof(buf) - 40; i++) {
			const VkDescriptorSetLayoutBinding *b = &ci->pBindings[i];
			len += (size_t)snprintf(buf + len, sizeof(buf) - len, " %u:t%d x%u s0x%x%s", b->binding, b->descriptorType,
			                        b->descriptorCount, b->stageFlags, b->pImmutableSamplers ? "i" : "");
		}
		obj_desc_set((uint64_t)*out, buf);
		rm_note_layout(*out, ci);
		if (ci->bindingCount <= 64) {
			pthread_mutex_lock(&g_lock);
			unsigned s = set_layout_next++ % LAYOUTS;
			set_layouts[s].handle = (uint64_t)*out;
			set_layouts[s].n = ci->bindingCount;
			for (uint32_t i = 0; i < ci->bindingCount; i++) {
				set_layouts[s].binding[i] = ci->pBindings[i].binding;
				set_layouts[s].stages[i] = ci->pBindings[i].descriptorCount ? ci->pBindings[i].stageFlags : 0;
			}
			pthread_mutex_unlock(&g_lock);
		}
	}
	return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyDescriptorSetLayout(VkDevice device, VkDescriptorSetLayout l,
                                                             const VkAllocationCallbacks *alloc)
{
	if (rm_forget_layout(l, alloc != NULL))
		device_of(device)->DestroyDescriptorSetLayout(device, l, alloc);
}

static bool qd_insets_pushed(void); // quest1_compat_pipelines.c
struct qd_insets;

static VKAPI_ATTR VkResult VKAPI_CALL CreatePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo *ci,
                                                           const VkAllocationCallbacks *alloc, VkPipelineLayout *out)
{
	// the push constants of Steam Link VR's insets (qd_push_insets, quest1_compat_pipelines.c), in every layout of
	// vrcompositor's that has none
	VkPipelineLayoutCreateInfo with = *ci;
	const VkPushConstantRange range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 64 /* sizeof(struct qd_insets) */};
	if (ci->pushConstantRangeCount == 0 && qd_insets_pushed()) {
		with.pushConstantRangeCount = 1;
		with.pPushConstantRanges = &range;
		ci = &with;
	}
	VkResult r = device_of(device)->CreatePipelineLayout(device, ci, alloc, out);
	if (r == VK_SUCCESS) {
		char buf[480];
		size_t len = (size_t)snprintf(buf, sizeof(buf), "%u push ranges, sets:", ci->pushConstantRangeCount);
		for (uint32_t i = 0; i < ci->setLayoutCount && len < sizeof(buf) - 24; i++)
			len += (size_t)snprintf(buf + len, sizeof(buf) - len, " %p", (void *)ci->pSetLayouts[i]);
		obj_desc_set((uint64_t)*out, buf);
		if (ci->setLayoutCount <= 8) {
			pthread_mutex_lock(&g_lock);
			unsigned s = pipe_layout_next++ % LAYOUTS;
			pipe_layouts[s].handle = (uint64_t)*out;
			pipe_layouts[s].n = ci->setLayoutCount;
			for (uint32_t i = 0; i < ci->setLayoutCount; i++)
				pipe_layouts[s].sets[i] = (uint64_t)ci->pSetLayouts[i];
			pthread_mutex_unlock(&g_lock);
		}
	}
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass(VkDevice device, const VkRenderPassCreateInfo *ci,
                                                       const VkAllocationCallbacks *alloc, VkRenderPass *out)
{
	// scene mode: the 4x MSAA system layer made 1-sample (qs_scene_single_sample, quest1_scanout.c)
	VkRenderPassCreateInfo single;
	VkAttachmentDescription atts[8];
	bool msaa = false;
	for (uint32_t i = 0; i < ci->attachmentCount; i++)
		msaa |= qs_scene_single_sample(ci->pAttachments[i].samples);
	if (msaa && ci->attachmentCount <= 8) {
		single = *ci;
		memcpy(atts, ci->pAttachments, ci->attachmentCount * sizeof(atts[0]));
		for (uint32_t i = 0; i < ci->attachmentCount; i++)
			atts[i].samples = VK_SAMPLE_COUNT_1_BIT;
		single.pAttachments = atts;
		ci = &single;
	}
	VkResult r = device_of(device)->CreateRenderPass(device, ci, alloc, out);
	if (r == VK_SUCCESS)
		rm_note_rp(device_of(device), *out, ci);
	if (r == VK_SUCCESS) {
		char buf[480];
		size_t len = 0;
		len += (size_t)snprintf(buf + len, sizeof(buf) - len, "pNext %s",
		                        ci->pNext ? "set" : "none");
		for (const VkBaseInStructure *p = ci->pNext; p && len < sizeof(buf) - 24; p = p->pNext)
			len += (size_t)snprintf(buf + len, sizeof(buf) - len, " (sType %d)", p->sType);
		for (uint32_t i = 0; i < ci->attachmentCount && len < sizeof(buf) - 40; i++)
			len += (size_t)snprintf(buf + len, sizeof(buf) - len, ", att%u fmt %d x%d ld %d st %d sld %d sst %d lay %d>%d", i,
			                        ci->pAttachments[i].format, ci->pAttachments[i].samples, ci->pAttachments[i].loadOp,
			                        ci->pAttachments[i].storeOp, ci->pAttachments[i].stencilLoadOp,
			                        ci->pAttachments[i].stencilStoreOp, ci->pAttachments[i].initialLayout,
			                        ci->pAttachments[i].finalLayout);
		for (uint32_t i = 0; i < ci->subpassCount && len < sizeof(buf) - 60; i++) {
			const VkSubpassDescription *sp = &ci->pSubpasses[i];
			len += (size_t)snprintf(buf + len, sizeof(buf) - len, ", sub%u in %u col %u res %s ds %s", i,
			                        sp->inputAttachmentCount, sp->colorAttachmentCount,
			                        sp->pResolveAttachments ? "y" : "n", sp->pDepthStencilAttachment ? "y" : "n");
		}
		obj_desc_set((uint64_t)*out, buf);
	}
	return r;
}
