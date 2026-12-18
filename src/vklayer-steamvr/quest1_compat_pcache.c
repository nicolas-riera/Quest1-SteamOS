// quest1_compat_pcache: a pipeline cache kept on disk, per program, and the modules the blob refuses (their pipelines
// are built rewritten at once, quest1_compat_pipelines.c). Part of quest1_compat.c (included by it, in this order:
// one translation unit).
//
// Why (2026-12-01): turning the camera roomview on for the first time after a SteamVR start cost vrcompositor ~9
// frames (62.8 fps for that second; the second time 71.8): perf on vrcompositor showed 21 % of its samples in the
// Adreno's shader compiler (libllvm-qgl.so) on the RenderThread, for the roomview's pipelines, one of them refused
// first (-13) and compiled again rewritten. vrcompositor has a VkPipelineCache, but only in memory, so every start
// compiles everything again. Every pipeline is now created through one cache per device that is loaded from
// ~/.cache/quest1-vklayer/<program>.pcache and written back a few seconds after the last new pipeline; the driver
// checks its own header (vendor, device, pipeline cache UUID) and ignores data from another driver build.

#define PC_MAGIC 0x31435051u /* "QPC1" */
#define PC_MAX_BYTES (32u << 20)
#define PC_QUIET_NS 3000000000ull

struct pcache {
	VkDevice device;
	VkPipelineCache cache;
	PFN_vkGetPipelineCacheData GetPipelineCacheData;
	PFN_vkDestroyPipelineCache DestroyPipelineCache;
	char path[256], refused[256];
	pthread_mutex_t m;
	pthread_cond_t c;
	pthread_t thread;
	bool stop, dirty;
	uint64_t last_ns;
	uint64_t disk_hash; //!< what the file holds (pc_hash), 0 when there is none: the same data is not written again
};

static uint64_t pc_now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

static uint64_t pc_hash(const uint8_t *b, size_t n)
{
	uint64_t h = 1469598103934665603ull;
	for (size_t i = 0; i < n; i++)
		h = (h ^ b[i]) * 1099511628211ull;
	return h;
}

//! cache directory of this user, created; false without a home
static bool pc_dir(char *out, size_t n)
{
	const char *base = getenv("XDG_CACHE_HOME");
	char tmp[200];
	if (!base || !*base) {
		const char *home = getenv("HOME");
		if (!home || !*home)
			return false;
		snprintf(tmp, sizeof(tmp), "%s/.cache", home);
		base = tmp;
		mkdir(tmp, 0700);
	}
	snprintf(out, n, "%s/quest1-vklayer", base);
	mkdir(out, 0700);
	return true;
}

static void *pc_read(const char *path, size_t *size)
{
	*size = 0;
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	uint64_t hdr[3]; // magic, size, hash
	void *data = NULL;
	if (fread(hdr, sizeof(hdr), 1, f) == 1 && hdr[0] == PC_MAGIC && hdr[1] > 0 && hdr[1] <= PC_MAX_BYTES &&
	    (data = malloc(hdr[1])) && fread(data, 1, hdr[1], f) == hdr[1] && pc_hash(data, hdr[1]) == hdr[2]) {
		*size = hdr[1];
	} else {
		free(data);
		data = NULL;
	}
	fclose(f);
	return data;
}

static bool pc_write(const char *path, const void *data, size_t size)
{
	char tmp[280];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *f = fopen(tmp, "wb");
	if (!f)
		return false;
	uint64_t hdr[3] = {PC_MAGIC, size, pc_hash(data, size)};
	bool ok = fwrite(hdr, sizeof(hdr), 1, f) == 1 && fwrite(data, 1, size, f) == size;
	ok &= fclose(f) == 0;
	if (ok)
		ok = rename(tmp, path) == 0;
	else
		unlink(tmp);
	return ok;
}

static void pc_save(struct pcache *p)
{
	size_t size = 0;
	if (p->GetPipelineCacheData(p->device, p->cache, &size, NULL) != VK_SUCCESS || !size || size > PC_MAX_BYTES)
		return;
	void *data = malloc(size);
	if (data && p->GetPipelineCacheData(p->device, p->cache, &size, data) == VK_SUCCESS) {
		// vrcompositor builds pipelines the cache already holds all along a session (the room view's at each change,
		// Steam's overlays'): 16 writes of the same 408 KB in three minutes worn (2026-12-16)
		uint64_t hash = pc_hash(data, size);
		if (hash != p->disk_hash) {
			uint64_t t0 = pc_now();
			if (pc_write(p->path, data, size)) {
				p->disk_hash = hash;
				LOG("pipeline cache: %zu KB written\n", size >> 10);
				LOG("timing: pipeline cache write %zu KB in %llu us\n", size >> 10,
				    (unsigned long long)((pc_now() - t0) / 1000));
			}
		}
	}
	free(data);
}

static void *pc_main(void *arg)
{
	struct pcache *p = arg;
	pthread_mutex_lock(&p->m);
	while (!p->stop) {
		if (p->dirty && pc_now() - p->last_ns >= PC_QUIET_NS) {
			p->dirty = false;
			pthread_mutex_unlock(&p->m);
			pc_save(p);
			pthread_mutex_lock(&p->m);
			continue;
		}
		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_sec += 1;
		pthread_cond_timedwait(&p->c, &p->m, &ts);
	}
	bool dirty = p->dirty;
	pthread_mutex_unlock(&p->m);
	if (dirty)
		pc_save(p);
	return NULL;
}

static char g_refused_path[256];

//! the refused-module hashes of earlier runs (quest1_compat_pipelines.c)
static void pc_refused_load(void)
{
	size_t size = 0;
	uint64_t *h = pc_read(g_refused_path, &size);
	for (size_t i = 0; h && i < size / 8; i++)
		hash_remember(h[i]);
	free(h);
}

static void pc_refused_save(void)
{
	if (!g_refused_path[0])
		return;
	pthread_mutex_lock(&g_lock);
	uint64_t copy[64];
	unsigned n = fixed_count;
	memcpy(copy, fixed_hashes, n * 8);
	pthread_mutex_unlock(&g_lock);
	if (n)
		pc_write(g_refused_path, copy, n * 8);
}

static void pc_open(struct device *d, PFN_vkGetDeviceProcAddr gdpa)
{
	if (getenv("QUEST1_NO_PIPELINE_CACHE"))
		return;
	char dir[220];
	if (!pc_dir(dir, sizeof(dir)))
		return;
	PFN_vkCreatePipelineCache create = (PFN_vkCreatePipelineCache)gdpa(d->handle, "vkCreatePipelineCache");
	struct pcache *p = calloc(1, sizeof(*p));
	if (!create || !p) {
		free(p);
		return;
	}
	p->device = d->handle;
	p->GetPipelineCacheData = (PFN_vkGetPipelineCacheData)gdpa(d->handle, "vkGetPipelineCacheData");
	p->DestroyPipelineCache = (PFN_vkDestroyPipelineCache)gdpa(d->handle, "vkDestroyPipelineCache");
	snprintf(p->path, sizeof(p->path), "%s/%s.pcache", dir, program_invocation_short_name);
	snprintf(g_refused_path, sizeof(g_refused_path), "%s/%s.refused", dir, program_invocation_short_name);
	size_t size = 0;
	uint64_t t0 = now_ns();
	void *data = pc_read(p->path, &size);
	VkPipelineCacheCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, .initialDataSize = size,
	                                .pInitialData = data};
	VkResult r = create(d->handle, &ci, NULL, &p->cache);
	if (r != VK_SUCCESS && data) { // data the driver does not take: start empty
		ci.initialDataSize = 0, ci.pInitialData = NULL;
		r = create(d->handle, &ci, NULL, &p->cache);
	} else if (data) {
		p->disk_hash = pc_hash(data, size);
	}
	free(data);
	if (r != VK_SUCCESS || !p->GetPipelineCacheData || !p->DestroyPipelineCache) {
		free(p);
		return;
	}
	LOG("pipeline cache: %zu KB loaded from %s\n", size >> 10, p->path);
	LOG("timing: pipeline cache load %zu KB in %llu us\n", size >> 10,
	    (unsigned long long)((now_ns() - t0) / 1000));
	pc_refused_load();
	pthread_mutex_init(&p->m, NULL);
	pthread_cond_init(&p->c, NULL);
	pthread_create(&p->thread, NULL, pc_main, p);
	d->pc = p;
}

//! the cache every pipeline of this device is created through (the caller's own is left unused)
static VkPipelineCache pc_cache(struct device *d, VkPipelineCache app)
{
	return d && d->pc ? ((struct pcache *)d->pc)->cache : app;
}

//! size of the cache in KB, for the pipeline timing lines (0 without a disk cache)
static size_t pc_size_kb(struct device *d)
{
	struct pcache *p = d ? d->pc : NULL;
	if (!p || !p->GetPipelineCacheData)
		return 0;
	size_t size = 0;
	return p->GetPipelineCacheData(p->device, p->cache, &size, NULL) == VK_SUCCESS ? (size >> 10) : 0;
}

//! after a pipeline creation through pc_cache: written back once creations have been quiet a while
static void pc_touch(struct device *d)
{
	struct pcache *p = d ? d->pc : NULL;
	if (!p)
		return;
	pthread_mutex_lock(&p->m);
	p->dirty = true;
	p->last_ns = pc_now();
	pthread_mutex_unlock(&p->m);
}

static void pc_close(struct device *d)
{
	struct pcache *p = d->pc;
	if (!p)
		return;
	pthread_mutex_lock(&p->m);
	p->stop = true;
	pthread_cond_broadcast(&p->c);
	pthread_mutex_unlock(&p->m);
	pthread_join(p->thread, NULL);
	p->DestroyPipelineCache(p->device, p->cache, NULL);
	pthread_mutex_destroy(&p->m);
	pthread_cond_destroy(&p->c);
	free(p);
	d->pc = NULL;
}
