// quest1_ctxring: the GPU context of a queue on kgsl's top ring, Monado's (2026-12-24).
// Part of quest1_compat.c (included by it: one translation unit).
//
// The stream's pictures are copied on a queue of their own (quest1_live.c). On vrcompositor's ring that copy, 0.7 ms of GPU, waited behind its frames:
// 4 to 15 ms in the mean, 78 at most, and with a heavy dashboard the stream got 60 pictures a second instead of 104. It has to go before them.
//
// kgsl gives the top ring to a context asked for with the high priority by the one thread it was told of (IOCTL_KGSL_ALLOW_TID_MAXIMUM_PRIORITY: Meta's
// own, for the warp; Monado's gpu_top_ring). A device's queues all have one priority in Vulkan and are made by one thread, one context after the other. So
// the layer looks at the ioctls that the driver's library makes, which libhybris links to whatever its user gives it (hybris_set_hook_callback):
// kgsl is told right before the second queue's context, and told otherwise right after.
//
// Anything else than expected, and that queue is not used.

#include <sys/ioctl.h>

#define KGSL_NR_CTXT_CREATE 0x13
#define KGSL_NR_ALLOW_TID 0x57
struct kgsl_ctxt_create
{
	uint32_t flags, id;
};
#define KGSL_CTXT_PRIORITY(f) ((f) >> 12 & 0xf)
#define KGSL_CTXT_TOP 0 //!< what kgsl answers for a context on the top ring

static __thread struct
{
	bool on;
	unsigned made; //!< contexts since then
	bool top;      //!< the second one is on the top ring
} qcr;

//! The driver's ioctl(), as its library calls it.
static int qcr_ioctl(int fd, int req, void *arg)
{
	const unsigned r = (unsigned)req;
	if (!qcr.on || _IOC_TYPE(r) != 0x09 || _IOC_NR(r) != KGSL_NR_CTXT_CREATE || !arg)
		return ioctl(fd, (unsigned long)r, arg);
	struct kgsl_ctxt_create *c = arg;
	const uint32_t asked = c->flags;
	const bool second = ++qcr.made == 2;
	const int32_t me = (int32_t)syscall(SYS_gettid), nobody = -1;
	const bool told = second && ioctl(fd, _IOW(0x09, KGSL_NR_ALLOW_TID, int32_t), &me) == 0;
	const int ret = ioctl(fd, (unsigned long)r, arg);
	const int e = errno;
	if (told)
		ioctl(fd, _IOW(0x09, KGSL_NR_ALLOW_TID, int32_t), &nobody);
	if (second)
		qcr.top = ret == 0 && told && KGSL_CTXT_PRIORITY(c->flags) == KGSL_CTXT_TOP;
	LOG("GPU context %u of this device: flags 0x%x, given 0x%x%s\n", qcr.made, asked, c->flags, qcr.top && second ? ": the top ring" : "");
	errno = e;
	return ret;
}

static void *qcr_symbol(const char *name, const char *who)
{
	return name && who && !strcmp(name, "ioctl") && strstr(who, "libgsl.so") ? (void *)qcr_ioctl : NULL;
}

//! Before the driver's library is loaded. vrcompositor only.
__attribute__((constructor)) static void qcr_init(void)
{
	if (strcmp(program_invocation_short_name, "vrcompositor") != 0)
		return;
	void *h = dlopen("libhybris-common.so.1", RTLD_NOW | RTLD_GLOBAL);
	void (*set)(void *(*)(const char *, const char *)) = NULL;
	if (h)
		*(void **)&set = dlsym(h, "hybris_set_hook_callback");
	if (set)
		set(qcr_symbol);
}

//! Around the driver's vkCreateDevice, on its thread. The second one says whether the second queue has the top ring.
static void qcr_begin(void)
{
	qcr.on = true;
	qcr.made = 0;
	qcr.top = false;
}
static bool qcr_end(void)
{
	qcr.on = false;
	return qcr.top;
}
