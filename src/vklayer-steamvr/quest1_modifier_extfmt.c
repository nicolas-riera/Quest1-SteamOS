// quest1_modifier_extfmt: venus's NV12 as an Android external format, sampled through a YCbCr conversion.
// Part of quest1_modifier.c (included by it, in this order: one translation unit).

// --- venus NV12 as an Android external format
//
// The blob's linear NV12 is not venus's (rows of the width rounded up to 128 bytes, UV plane after the rows rounded
// up to 32), and the blob samples venus NV12 only from a gralloc buffer of that layout, as an Android external
// format with a sampler YCbCr conversion (src/vdectest/vkahbtest.c). So for vrlink an NV12 image with the linear
// modifier is created as an external-format image (format UNDEFINED, VkExternalFormatANDROID); its dma-buf is
// imported as a gralloc NV12 buffer (the native handle of one of our own of the same size, with the fd replaced),
// dedicated to it; its YCbCr conversions and views take the external format instead of NV12.

#define QNV_AHB_FORMAT 0x23 // AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420: venus's NV12 with the video usage
// CPU read rarely, GPU sampled image, video encode, and Qualcomm gralloc's private "uncached" (bit 29, an
// AHardwareBuffer vendor bit, GRALLOC_USAGE_PRIVATE_UNCACHED). With "CPU read often" the frames were cached ION and
// venus's driver invalidated the whole 6 MB frame from the caches at each DQBUF: ~2.1 ms of vrlink's decoder thread a
// frame (ftrace, 2026-11-20), for memory only the GPU reads (the shim's flash check reads ~640 bytes of it, fine
// uncached). No CPU usage, or "rarely" alone, still gave cached buffers (tried: the same 2.4 ms); with bit 29 the
// frame reaches vrlink 0.2 ms after venus is done (p90 0.3). Steam Link 2D's frames are uncached for the same reason
// (quest1_streamdrm.c).
#define QNV_AHB_USAGE (2ull | (1ull << 8) | (1ull << 16) | (1ull << 29))

static struct
{
	VkImage image;
	uint32_t w, h;
	VkDeviceSize pitch, uv; //!< the caller's plane layouts
	uint64_t mod;           //!< the caller's modifier
	const uint8_t *map;     //!< vrcompositor's: the imported dma-buf, read-only, for qcp_hold (venus's layout)
	size_t map_len;
} qnv[128]; // (vrcompositor keeps the last sets of vrlink while it makes a new one at each decoder reset)
static atomic_int qnv_n;

static int qnv_find(VkImage image)
{
	if (!image || !atomic_load(&qnv_n))
		return -1;
	int found = -1;
	pthread_mutex_lock(&qdb_lock);
	for (unsigned i = 0; i < sizeof(qnv) / sizeof(qnv[0]) && found < 0; i++)
		if (qnv[i].image == image)
			found = (int)i;
	pthread_mutex_unlock(&qdb_lock);
	return found;
}

static void qnv_forget(VkImage image)
{
	if (!atomic_load(&qnv_n))
		return;
	const uint8_t *map = NULL;
	size_t len = 0;
	pthread_mutex_lock(&qdb_lock);
	for (unsigned i = 0; i < sizeof(qnv) / sizeof(qnv[0]); i++)
		if (qnv[i].image == image) {
			qnv[i].image = VK_NULL_HANDLE;
			map = qnv[i].map;
			len = qnv[i].map_len;
			qnv[i].map = NULL;
			atomic_fetch_sub(&qnv_n, 1);
		}
	pthread_mutex_unlock(&qdb_lock);
	if (map)
		munmap((void *)map, len);
}

// Images with a modifier and NV12 images are forgotten when destroyed: else only a new image that got the same
// handle took an entry back, and vrcompositor ran out of them after a few of vrlink's decoder resets (2026-11-11:
// "Unable to create VkImage", and vrlink waited for its texture forever).
static void qcp_forget(VkDevice device, VkImage nv12);
static void ql_image_gone(void); // quest1_live.c
static void qap_forget_image(VkImage img); // quest1_appcopy.c
static void qov_forget_image(VkImage img); // quest1_apporder_read.c

static VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks *alloc)
{
	struct device *d = device_of(device);
	if (image) {
		qcp_forget(device, image); // (its RGBA copy's view of it goes first)
		qpg_forget_image(image); // (quest1_pagecut.c)
		qap_forget_image(image);
		qor_forget_image(image); // (quest1_apporder.c)
		if (qs_enabled())
			qov_forget_image(image);
		qs_scene_forget(image); // (quest1_scanout.c)
		qdb_mod_forget(image); // before the driver frees the handle: another thread's new image may get it at once
	}
	((PFN_vkDestroyImage)d->gdpa(device, "vkDestroyImage"))(device, image, alloc);
}

//! The external format of venus NV12 gralloc buffers (and its features), from a small one; 0 if there is none. Without
//! the extension or gralloc that is final; a buffer or a query that failed (memory short) is tried again a second
//! later at the earliest (before 2026-12-12, once was all: NV12 frames were refused until the process ended).
static uint64_t qnv_external_format(struct device *d, VkDevice device, VkFormatFeatureFlags *features)
{
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	static uint64_t fmt, retry_ns;
	static VkFormatFeatureFlags feat;
	static bool final;
	static int failures;
	pthread_mutex_lock(&lock);
	if (!final && now_ns() >= retry_ns) {
		pthread_once(&qdb.once, qdb_load);
		PFN_vkGetAndroidHardwareBufferPropertiesANDROID props_of = (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)d->gdpa(
		    device, "vkGetAndroidHardwareBufferPropertiesANDROID");
		qdb_desc md = {64, 64, 1, QNV_AHB_FORMAT, QNV_AHB_USAGE, 0, 0, 0};
		AHardwareBuffer *b = NULL;
		final = !props_of || !qdb.allocate;
		if (!final && qdb.allocate(&md, &b) == 0) {
			VkAndroidHardwareBufferFormatPropertiesANDROID fp = {
			    VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
			VkAndroidHardwareBufferPropertiesANDROID bp = {VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
			                                               &fp};
			if (props_of(device, b, &bp) == VK_SUCCESS) {
				fmt = fp.externalFormat;
				feat = fp.formatFeatures;
				final = true;
			}
			qdb.release(b);
		}
		retry_ns = now_ns() + 1000000000ull;
		if (final || !failures++)
			LOG("dma-buf: venus NV12 is external format 0x%llx (features 0x%x)%s\n", (unsigned long long)fmt, feat,
			    final ? "" : ": not now, will try again");
	}
	pthread_mutex_unlock(&lock);
	if (features)
		*features = feat;
	return fmt;
}

static VkResult qnv_create_image(struct device *d, VkDevice device, const VkImageCreateInfo *ci,
                                 const VkImageDrmFormatModifierExplicitCreateInfoEXT *ex,
                                 const VkAllocationCallbacks *alloc, VkImage *out)
{
	qnv_prewarm();
	uint64_t xfmt = qnv_external_format(d, device, NULL);
	if (!xfmt || ex->pPlaneLayouts[0].offset != 0) {
		LOG("dma-buf: NV12 image %ux%u: %s\n", ci->extent.width, ci->extent.height,
		    xfmt ? "first plane not at 0" : "no external format");
		return VK_ERROR_FORMAT_NOT_SUPPORTED;
	}
	VkExternalFormatANDROID xf = {VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID, NULL, xfmt};
	VkExternalMemoryImageCreateInfo emi = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &xf,
	                                       VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
	VkImageCreateInfo c = *ci;
	c.pNext = &emi; // nothing of the caller's chain applies to this image (format lists, the modifier)
	c.flags = 0;
	c.format = VK_FORMAT_UNDEFINED;
	c.tiling = VK_IMAGE_TILING_OPTIMAL;
	c.usage = VK_IMAGE_USAGE_SAMPLED_BIT; // all an external format allows
	VkResult r = d->CreateImage(device, &c, alloc, out);
	if (r != VK_SUCCESS) {
		LOG("dma-buf: NV12 image %ux%u as external format 0x%llx: %d\n", ci->extent.width, ci->extent.height,
		    (unsigned long long)xfmt, r);
		return r;
	}
	qdb_take_offset(*out);
	qdb_mod_forget(*out);
	qnv_forget(*out);
	unsigned i = 0;
	pthread_mutex_lock(&qdb_lock);
	while (i < sizeof(qnv) / sizeof(qnv[0]) && qnv[i].image)
		i++;
	if (i < sizeof(qnv) / sizeof(qnv[0])) {
		qnv[i].image = *out;
		qnv[i].w = ci->extent.width;
		qnv[i].h = ci->extent.height;
		qnv[i].pitch = ex->pPlaneLayouts[0].rowPitch;
		qnv[i].uv = ex->pPlaneLayouts[1].offset;
		qnv[i].mod = ex->drmFormatModifier;
		atomic_fetch_add(&qnv_n, 1);
	}
	pthread_mutex_unlock(&qdb_lock);
	if (i == sizeof(qnv) / sizeof(qnv[0])) {
		LOG("dma-buf: NV12 image %ux%u: %u of them already\n", ci->extent.width, ci->extent.height, i);
		((PFN_vkDestroyImage)d->gdpa(device, "vkDestroyImage"))(device, *out, alloc);
		*out = VK_NULL_HANDLE;
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	}
	if (qdb_logs++ < 16)
		LOG("dma-buf: NV12 image %p %ux%u (modifier 0x%llx, usage 0x%x flags 0x%x, pitch %llu, UV at %llu): external format\n",
		    (void *)*out, ci->extent.width, ci->extent.height, (unsigned long long)ex->drmFormatModifier, ci->usage, ci->flags,
		    (unsigned long long)ex->pPlaneLayouts[0].rowPitch, (unsigned long long)ex->pPlaneLayouts[1].offset);
	return VK_SUCCESS;
}

// The gralloc buffer whose handle an imported NV12 dma-buf takes as a model, and its description as gralloc gives it
// (its stride, ...: the handle is checked against it). Kept: making one for each import was a 6 MB buffer each
// time, while vrlink waits for vrcompositor to import its 16 frame buffers.
// Called with qdb_lock held, which the caller keeps while it uses the model: a new size takes the place of the least
// recently used model, which is released then (an import clones the model's handle with its fds: it needs nothing of
// the model afterwards). 2026-12-15 (issue #82): the 4 places were never given back. Chromium's videos come in many
// sizes (1920x1080, 1280x720, 720x720, 640x360, 480x600 in one worn session), each tried with two usages, so from the
// third size on no model was made: the import failed and Chromium's GPU process lost its context, a white page.
#define QNV_MODELS 4
static AHardwareBuffer *qnv_model(unsigned w, unsigned h, uint64_t usage, qdb_desc *md)
{
	static struct
	{
		AHardwareBuffer *b;
		unsigned w, h;
		uint64_t usage;
		qdb_desc md;
		uint64_t used;
	} models[QNV_MODELS];
	static uint64_t tick;
	unsigned k, place = QNV_MODELS; // an empty place, else the least recently used
	for (k = 0; k < QNV_MODELS; k++) {
		if (!models[k].b) {
			if (place == QNV_MODELS || models[place].b)
				place = k;
			continue;
		}
		if (models[k].w == w && models[k].h == h && models[k].usage == usage) {
			models[k].used = ++tick;
			*md = models[k].md;
			return models[k].b;
		}
		if (place == QNV_MODELS || (models[place].b && models[k].used < models[place].used))
			place = k;
	}
	qdb_desc d = {w, h, 1, QNV_AHB_FORMAT, usage, 0, 0, 0};
	AHardwareBuffer *b = NULL;
	if (qdb.allocate(&d, &b) != 0)
		return NULL;
	if (qdb.describe)
		qdb.describe(b, &d);
	if (models[place].b)
		qdb.release(models[place].b);
	models[place].b = b;
	models[place].w = w;
	models[place].h = h;
	models[place].usage = usage;
	models[place].md = d;
	models[place].used = ++tick;
	*md = d;
	return b;
}

// The dma-buf of each NV12 import, for vkGetMemoryFdKHR: vrcompositor exports what it imported again ("prepare image
// for export", as a cross-process shared resource), which the blob cannot do for memory of a gralloc buffer; without
// it every frame vrlink submits is an invalid texture (2026-11-11).
// The fds vrcompositor had of the buffer before importing it are kept too (foreign[]): vrcompositor (SteamVR 2.19.3)
// never closes the fds it receives with vrlink's frame buffers, also after it freed their memory when vrlink went
// away, so every stream session left vrlink's 16 frame buffers alive in it: 96 MB more of ION after each session,
// until SteamVR restarted (2026-12-01: 32 buffers of 6 MB orphaned after two sessions, each held only by two fds of
// vrcompositor's that were there before the import). See qnv_free_take and qnv_free_release (quest1_modifier_export.c).
#define QNV_FOREIGN 16
static struct
{
	VkDeviceMemory mem;
	int fd;
	int nforeign;
	int foreign[QNV_FOREIGN];
} qnv_imp[128];
static atomic_int qnv_nimp;

static void qsp_image_imported(VkImage image, int fd); // quest1_modifier_pose.c

//! Whether fds a and b of this process are the same file (KCMP_FILE: same dma-buf).
static bool qnv_same_file(int a, int b)
{
	return a >= 0 && b >= 0 && syscall(SYS_kcmp, getpid(), getpid(), 0 /* KCMP_FILE */, a, b) == 0;
}

static bool qsp_owns_fd(int fd); // quest1_modifier_pose.c

//! Whether fd is one the layer keeps of an NV12 import (here or in quest1_modifier_pose.c).
static bool qnv_layer_fd(int fd)
{
	bool r = false;
	pthread_mutex_lock(&qdb_lock);
	for (unsigned k = 0; k < sizeof(qnv_imp) / sizeof(qnv_imp[0]) && !r; k++)
		r = qnv_imp[k].mem && qnv_imp[k].fd == fd;
	pthread_mutex_unlock(&qdb_lock);
	return r || qsp_owns_fd(fd);
}

//! vrcompositor's other fds of fd's file (not fd, not skip, none of the layer's): at most max of them in out[], their
//! count. (2026-12-01: when vrlink's buffers were imported twice, the layer's own fds of the first import filled a
//! list of 6 and the fds vrcompositor received the second time were missed: 6 buffers stayed.)
static int qnv_fds_of(int fd, int skip, int *out, int max)
{
	int n = 0;
	DIR *dir = opendir("/proc/self/fd");
	if (!dir)
		return 0;
	struct dirent *e;
	while (n < max && (e = readdir(dir))) {
		if (e->d_name[0] < '0' || e->d_name[0] > '9')
			continue;
		int x = atoi(e->d_name);
		if (x != fd && x != skip && x != dirfd(dir) && qnv_same_file(fd, x) && !qnv_layer_fd(x))
			out[n++] = x;
	}
	closedir(dir);
	return n;
}

static void qnv_imported(VkDeviceMemory m, int fd, const int *foreign, int nforeign)
{
	int own = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	unsigned k = 0;
	pthread_mutex_lock(&qdb_lock);
	while (k < sizeof(qnv_imp) / sizeof(qnv_imp[0]) && qnv_imp[k].mem)
		k++;
	if (own >= 0 && k < sizeof(qnv_imp) / sizeof(qnv_imp[0])) {
		qnv_imp[k].mem = m;
		qnv_imp[k].fd = own;
		qnv_imp[k].nforeign = nforeign;
		memcpy(qnv_imp[k].foreign, foreign, (size_t)nforeign * sizeof(int));
		atomic_fetch_add(&qnv_nimp, 1);
		own = -1;
	}
	pthread_mutex_unlock(&qdb_lock);
	if (own >= 0)
		close(own);
}

//! A new fd of the dma-buf an NV12 import was made of, -1 if m is none.
static int qnv_import_fd(VkDeviceMemory m)
{
	int fd = -1;
	if (!m || !atomic_load(&qnv_nimp))
		return -1;
	pthread_mutex_lock(&qdb_lock);
	for (unsigned k = 0; k < sizeof(qnv_imp) / sizeof(qnv_imp[0]) && fd < 0; k++)
		if (qnv_imp[k].mem == m)
			fd = fcntl(qnv_imp[k].fd, F_DUPFD_CLOEXEC, 0);
	pthread_mutex_unlock(&qdb_lock);
	return fd;
}

//! vkAllocateMemory of a dma-buf for an NV12 image of ours (dedicated to it): true if it was one (*r is the result).
static bool qnv_import(struct device *d, VkDevice device, const VkMemoryAllocateInfo *ai, int fd,
                       const VkAllocationCallbacks *alloc, VkDeviceMemory *out, VkResult *r)
{
	const VkMemoryDedicatedAllocateInfo *ded = find_struct(ai->pNext, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
	int i = ded ? qnv_find(ded->image) : -1;
	if (i < 0)
		return false;
	*r = VK_ERROR_INVALID_EXTERNAL_HANDLE;
	pthread_once(&qdb.once, qdb_load);
	PFN_vkGetAndroidHardwareBufferPropertiesANDROID props_of =
	    (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)d->gdpa(device, "vkGetAndroidHardwareBufferPropertiesANDROID");
	AHardwareBuffer *b = NULL;
	off_t size = lseek(fd, 0, SEEK_END);
	// vrcompositor's own fds of the buffer (not the one it gives the import, which the import owns). vrcompositor's
	// only: in another program that imports dma-bufs (the Flatpak Chromium, QUEST1_VK_DMABUF) the buffer's other fds
	// are that program's live ones (its decoder's, its pixmaps'), which must not become /dev/null when an import goes.
	const VkImportMemoryFdInfoKHR *given = find_struct(ai->pNext, VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR);
	int foreign[QNV_FOREIGN];
	const int nforeign = strcmp(program_invocation_short_name, "vrcompositor")
	                         ? 0
	                         : qnv_fds_of(fd, given ? given->fd : -1, foreign, QNV_FOREIGN);
	// gralloc takes the buffer only when its size is exactly the one it gives that frame: with the video usage it is
	// venus's own (room for the decoder's metadata after the planes), without it just the two planes
	static const uint64_t usages[] = {QNV_AHB_USAGE, QNV_AHB_USAGE & ~(1ull << 16)};
	int sizes[2] = {-1, -1};
	pthread_mutex_lock(&qdb_lock); // the models stay ours until the clone is made (qnv_model)
	for (unsigned u = 0; u < 2 && !b && props_of && qdb.allocate; u++) {
		qdb_desc md;
		AHardwareBuffer *model = qnv_model(qnv[i].w, qnv[i].h, usages[u], &md);
		if (!model)
			continue;
		const qdb_handle *m = qdb.native_handle(model);
		size_t bytes = sizeof(*m) + (size_t)(m->numFds + m->numInts) * sizeof(int);
		qdb_handle *h = m->numFds >= 1 && m->numInts > QDB_SIZE ? malloc(bytes) : NULL;
		if (h) {
			memcpy(h, m, bytes);
			const int *ints = h->data + h->numFds;
			sizes[u] = ints[QDB_SIZE];
			if (ints[QDB_SIZE] == size) {
				h->data[0] = fd; // the metadata fd stays the model's: the clone duplicates both
				int e = qdb.from_handle(&md, h, QDB_CLONE, &b);
				if (e != 0) {
					LOG("dma-buf: NV12 %ux%u: gralloc refuses the handle (%d, usage 0x%llx)\n", qnv[i].w, qnv[i].h, e,
					    (unsigned long long)usages[u]);
					b = NULL;
				}
			}
			free(h);
		}
	}
	pthread_mutex_unlock(&qdb_lock);
	if (!b) {
		LOG("dma-buf: NV12 %ux%u: a dma-buf of %lld bytes, gralloc's are %d and %d\n", qnv[i].w, qnv[i].h,
		    (long long)size, sizes[0], sizes[1]);
		return true;
	}
	VkAndroidHardwareBufferPropertiesANDROID props = {VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
	*r = props_of(device, b, &props);
	if (*r == VK_SUCCESS && props.memoryTypeBits) {
		VkMemoryDedicatedAllocateInfo dd = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, ded->image};
		VkImportAndroidHardwareBufferInfoANDROID imp = {VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, &dd, b};
		VkMemoryAllocateInfo mi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp, props.allocationSize,
		                           (uint32_t)__builtin_ctz(props.memoryTypeBits)};
		*r = d->AllocateMemory(device, &mi, alloc, out);
		if (*r == VK_SUCCESS) {
			qnv_imported(*out, fd, foreign, nforeign);
		}
		// the stream's frames in vrcompositor: which of vrlink's buffers it is, and its luma (qcp_hold). Not in another
		// program: the pose code keeps a dup of each import's fd (64 of them), which would keep that many frames alive
		if (*r == VK_SUCCESS && !strcmp(program_invocation_short_name, "vrcompositor")) {
			qsp_image_imported(ded->image, fd); // (quest1_modifier_pose.c)
			void *m = mmap(NULL, (size_t)size, PROT_READ, MAP_SHARED, fd, 0);
			if (m != MAP_FAILED) {
				pthread_mutex_lock(&qdb_lock);
				if (qnv[i].image == ded->image && !qnv[i].map) {
					qnv[i].map = m;
					qnv[i].map_len = (size_t)size;
					m = MAP_FAILED;
				}
				pthread_mutex_unlock(&qdb_lock);
				if (m != MAP_FAILED)
					munmap(m, (size_t)size);
			}
		}
	} else if (*r == VK_SUCCESS) {
		*r = VK_ERROR_INVALID_EXTERNAL_HANDLE;
	}
	qdb.release(b);
	if (qdb_logs++ < 16 || *r != VK_SUCCESS)
		LOG("dma-buf: NV12 %ux%u (dma-buf of %lld bytes) imported as a gralloc buffer: %d\n", qnv[i].w, qnv[i].h,
		    (long long)size, *r);
	return true;
}
