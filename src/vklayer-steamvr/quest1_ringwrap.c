// quest1_ringwrap: vrcompositor's transfer ring taken round for buffer uploads too (a SteamVR bug, worked around).
// Part of quest1_compat.c (included by it: one translation unit).
//
// 2026-12-05, user: moving a window into theater mode killed vrcompositor every time ("ASSERT: Vulkan transfer ring
// buffer overflow; transfer size 2315040!", vulkanrenderer.cpp:5777, then abort), and SteamVR after three in a row.
// The same assert with the same size is in Valve's own tracker for SteamVR 2.18.3 on a Linux desktop (Mixed-News,
// "SteamVR Error -203 ... Vulkan ring buffer overflow"), open at the time: Valve's bug, on every platform.
// vrcompositor's CVulkanVRRenderer uploads through one 256 MB host-visible ring (its own copy of vrclient's renderer).
// Read in vrcompositor 2.19.3 (build id below): the texture upload goes round it (when the next upload does not fit:
// vkQueueWaitIdle, offset 0, "Ring Buffer Wrapped!"); the buffer upload (over 64 KB; smaller ones go through
// vkCmdUpdateBuffer) only adds to the offset and asserts past 256 MB. While a window moves in theater mode a 2.3 MB
// vertex buffer is made and uploaded every frame: ~110 frames, 1.5 s, and the assert.
//
// Here the layer does what the texture path does: once a buffer upload from the ring ends past QRW_AT, at the next
// submission after which no recorded command buffer still holds a copy from the ring, it waits for the queue to be idle
// and sets the renderer's ring offset back to 0. The renderer object is found once, by the three values the layer
// knows at fixed offsets in it (mapped pointer, VkBuffer, VkDeviceMemory of the ring), and checked again before each
// write. Only for the vrcompositor builds listed (qrw_builds): another build (one with Valve's fix, or a different
// layout) leaves it off, and the layer's log says so. To retire it: remove this file and its calls (qrw_*).
// Cost: one queue wait every ~80 frames, only while something uploads buffers that big every frame.

#include <link.h>
#include <sys/uio.h>

#define QRW_RING_SIZE 0x10000000ull       //!< the ring (vulkanrenderer: a 256 MB buffer, TRANSFER_SRC, host-visible)
#define QRW_AT (192ull << 20)             //!< offset past which the ring is taken round at the next safe submission
#define QRW_MAX_CBS 32                    //!< command buffers recorded with a copy from the ring, not yet submitted

struct qrw_build {
	const char *build_id;     //!< vrcompositor's NT_GNU_BUILD_ID, hex
	const char *what;         //!< SteamVR version
	size_t ptr, buf, mem, off; //!< CVulkanVRRenderer: mapped pointer, VkBuffer, VkDeviceMemory, write offset
};
static const struct qrw_build qrw_builds[] = {
	{"06ed98a7d9a9ef8e970e6eb539bd3b77e9200065", "SteamVR 2.19.3 (Steam Frame, SteamOS 0.5.9)", 1296, 1304, 1312, 1320},
};

static struct {
	pthread_mutex_t lock;
	const struct qrw_build *b; //!< NULL: off (not vrcompositor, an unknown build, or the renderer not found)
	bool tried;                //!< the build was looked at
	uint64_t mem, buf;         //!< the ring's VkDeviceMemory and VkBuffer
	void *ptr;                 //!< where it is mapped
	uintptr_t obj;             //!< the renderer object (0: not found yet)
	bool searched, pending;
	uint64_t cbs[QRW_MAX_CBS];
	int ncbs;
	unsigned wraps;
} qrw = {.lock = PTHREAD_MUTEX_INITIALIZER};

static int qrw_note_build(struct dl_phdr_info *info, size_t size, void *data)
{
	(void)size;
	char *hex = data;
	for (int i = 0; i < info->dlpi_phnum; i++) {
		const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
		if (ph->p_type != PT_NOTE)
			continue;
		const uint8_t *p = (const uint8_t *)(info->dlpi_addr + ph->p_vaddr), *end = p + ph->p_memsz;
		while (p + sizeof(ElfW(Nhdr)) <= end) {
			const ElfW(Nhdr) *n = (const ElfW(Nhdr) *)p;
			const uint8_t *desc = p + sizeof(*n) + ((n->n_namesz + 3) & ~3u);
			if (n->n_type == NT_GNU_BUILD_ID && n->n_namesz == 4 && !memcmp(p + sizeof(*n), "GNU", 4) && n->n_descsz <= 32) {
				for (unsigned k = 0; k < n->n_descsz; k++)
					sprintf(hex + 2 * k, "%02x", desc[k]);
				return 1;
			}
			p = desc + ((n->n_descsz + 3) & ~3u);
		}
	}
	return 1; // the first object is the program itself: stop there
}

//! with qrw.lock held: is this vrcompositor, of a build the workaround knows?
static void qrw_check_build(void)
{
	if (qrw.tried)
		return;
	qrw.tried = true;
	if (strcmp(program_invocation_short_name, "vrcompositor") != 0)
		return;
	char hex[65] = "";
	dl_iterate_phdr(qrw_note_build, hex);
	for (size_t i = 0; i < sizeof(qrw_builds) / sizeof(qrw_builds[0]); i++)
		if (!strcmp(hex, qrw_builds[i].build_id)) {
			qrw.b = &qrw_builds[i];
			LOG("transfer ring: buffer uploads taken round the ring (%s, quest1_ringwrap.c)\n", qrw.b->what);
			return;
		}
	LOG("transfer ring: vrcompositor build %s is not one quest1_ringwrap.c knows: left as it is\n", hex[0] ? hex : "?");
}

static void qrw_alloc(VkDeviceMemory m, VkDeviceSize size)
{
	if (size != QRW_RING_SIZE)
		return;
	pthread_mutex_lock(&qrw.lock);
	qrw_check_build();
	if (qrw.b && !qrw.mem)
		qrw.mem = (uint64_t)m;
	pthread_mutex_unlock(&qrw.lock);
}

static void qrw_bind(VkBuffer b, VkDeviceMemory m)
{
	if (qrw.mem && (uint64_t)m == qrw.mem)
		qrw.buf = (uint64_t)b;
}

static void qrw_map(VkDeviceMemory m, void *p)
{
	if (qrw.mem && (uint64_t)m == qrw.mem)
		qrw.ptr = p;
}

//! the renderer's three ring fields at obj, read without faulting (process_vm_readv returns an error instead)
static bool qrw_fields(uintptr_t obj, uint64_t *v, size_t from, size_t n)
{
	struct iovec l = {v, n * 8}, r = {(void *)(obj + from), n * 8};
	return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)(n * 8);
}

static bool qrw_is_obj(uintptr_t obj)
{
	uint64_t v[3];
	return qrw_fields(obj, v, qrw.b->ptr, 3) && v[0] == (uint64_t)(uintptr_t)qrw.ptr && v[1] == qrw.buf && v[2] == qrw.mem;
}

//! with qrw.lock held: find the renderer object, once, by its mapped pointer, VkBuffer and VkDeviceMemory side by side
static void qrw_search(VkDeviceSize expect_off)
{
	qrw.searched = true;
	FILE *f = fopen("/proc/self/maps", "r");
	if (!f)
		return;
	static uint64_t chunk[1 << 17]; // 1 MB
	char line[512];
	unsigned found = 0;
	uintptr_t hit = 0;
	while (fgets(line, sizeof(line), f)) {
		unsigned long lo, hi;
		char perm[8], path[256] = "";
		if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255s", &lo, &hi, perm, path) < 3 || perm[0] != 'r' || perm[1] != 'w')
			continue;
		if (path[0] && strcmp(path, "[heap]") != 0)
			continue; // anonymous memory and the heap only (not files, devices or GPU mappings)
		for (uintptr_t a = lo; a < hi; a += sizeof(chunk)) {
			size_t len = hi - a < sizeof(chunk) ? hi - a : sizeof(chunk);
			struct iovec l = {chunk, len}, r = {(void *)a, len};
			ssize_t got = process_vm_readv(getpid(), &l, 1, &r, 1, 0);
			for (size_t i = 0; got > 0 && i + 2 < (size_t)got / 8; i++)
				if (chunk[i] == (uint64_t)(uintptr_t)qrw.ptr && chunk[i + 1] == qrw.buf && chunk[i + 2] == qrw.mem) {
					hit = a + i * 8 - qrw.b->ptr;
					found++;
				}
		}
	}
	fclose(f);
	uint64_t off = 0;
	if (found == 1 && qrw_fields(hit, &off, qrw.b->off, 1) && off == expect_off) {
		qrw.obj = hit;
		LOG("transfer ring: renderer found (offset %llu MB)\n", (unsigned long long)(off >> 20));
	} else
		LOG("transfer ring: renderer not found (%u candidates, offset %llu, expected %llu): left as it is\n", found,
		    (unsigned long long)off, (unsigned long long)expect_off);
}

//! vkCmdCopyBuffer: a buffer upload from the ring (src) is being recorded; r[0].srcOffset is the renderer's offset now
static void qrw_copy(VkCommandBuffer cb, VkBuffer src, uint32_t n, const VkBufferCopy *r)
{
	if (!qrw.buf || (uint64_t)src != qrw.buf || !n)
		return;
	pthread_mutex_lock(&qrw.lock);
	if (qrw.b && qrw.ptr) {
		if (!qrw.searched)
			qrw_search(r[0].srcOffset);
		if (qrw.obj) {
			int i = 0;
			while (i < qrw.ncbs && qrw.cbs[i] != (uint64_t)cb)
				i++;
			if (i == qrw.ncbs && qrw.ncbs < QRW_MAX_CBS)
				qrw.cbs[qrw.ncbs++] = (uint64_t)cb;
			else if (i == qrw.ncbs)
				qrw.pending = false, qrw.obj = 0, LOG("transfer ring: too many command buffers to follow: left as it is\n");
			if (r[0].srcOffset + r[0].size > QRW_AT)
				qrw.pending = true;
		}
	}
	pthread_mutex_unlock(&qrw.lock);
}

//! vkBeginCommandBuffer / vkFreeCommandBuffers: what it recorded is gone without being submitted
static void qrw_forget(VkCommandBuffer cb)
{
	if (!qrw.ncbs)
		return;
	pthread_mutex_lock(&qrw.lock);
	for (int i = 0; i < qrw.ncbs; i++)
		if (qrw.cbs[i] == (uint64_t)cb)
			qrw.cbs[i--] = qrw.cbs[--qrw.ncbs];
	pthread_mutex_unlock(&qrw.lock);
}

static VKAPI_ATTR VkResult VKAPI_CALL QueueWaitIdle(VkQueue queue); // quest1_compat_submit.c

//! after vkQueueSubmit queued the batch: the ring taken round when nothing recorded still reads from it
static void qrw_submitted(VkQueue queue, uint32_t n, const VkSubmitInfo *submits)
{
	if (!qrw.ncbs && !qrw.pending)
		return;
	pthread_mutex_lock(&qrw.lock);
	for (uint32_t s = 0; s < n; s++)
		for (uint32_t c = 0; c < submits[s].commandBufferCount; c++)
			for (int i = 0; i < qrw.ncbs; i++)
				if (qrw.cbs[i] == (uint64_t)submits[s].pCommandBuffers[c])
					qrw.cbs[i--] = qrw.cbs[--qrw.ncbs];
	bool go = qrw.pending && !qrw.ncbs && qrw.obj;
	pthread_mutex_unlock(&qrw.lock);
	if (!go)
		return;
	QueueWaitIdle(queue); // every copy from the ring done (the layer's submission thread drained too)
	pthread_mutex_lock(&qrw.lock);
	uint64_t off = 0;
	if (qrw.obj && qrw_is_obj(qrw.obj) && qrw_fields(qrw.obj, &off, qrw.b->off, 1)) {
		if (off > QRW_AT) { // (not already taken round by a texture upload meanwhile)
			const uint64_t zero = 0;
			struct iovec l = {(void *)&zero, 8}, r = {(void *)(qrw.obj + qrw.b->off), 8};
			if (process_vm_writev(getpid(), &l, 1, &r, 1, 0) == 8 && (++qrw.wraps <= 5 || qrw.wraps % 100 == 0))
				LOG("transfer ring: taken round at %llu MB (%u times)\n", (unsigned long long)(off >> 20), qrw.wraps);
		}
	} else if (qrw.obj) {
		qrw.obj = 0;
		LOG("transfer ring: the renderer's fields changed: left as it is\n");
	}
	qrw.pending = false;
	pthread_mutex_unlock(&qrw.lock);
}
