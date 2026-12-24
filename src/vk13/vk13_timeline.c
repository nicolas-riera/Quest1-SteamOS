// vk13_timeline.c: the end of our chain, right above the driver: timeline semaphores, and two habits corrected. Part of vk13.c.
//
// Below Khronos' synchronization2 layer, which turns vkQueueSubmit2 into vkQueueSubmit and leaves the values to whoever is under it.
//
// Khronos has a layer for timeline semaphores too (Vulkan-ExtensionLayer, timeline_semaphore.c). It was tried first,
// 2026-12-24, at vulkan-sdk-1.4.363.0, and it breaks programs: a wait for a value while later ones are pending writes past
// its arrays (vk13test timeline_early_value: heap corruption, on Mesa too, without anything of ours), a wait for a value
// reached together with one to come reads what nobody wrote (timeline_wait_mixed: crash), and by its source a submission
// with both kinds of semaphores loses its binary waits.
//
// How it works here, without a thread:
//  - a timeline semaphore is a value reached, a value submitted, and one point per signal in flight, each with a fence of ours
//    on its submission: asking for the value looks at the fences, waiting for it waits for the right one;
//  - a submission that waits for a value already submitted waits on the GPU: an empty batch behind the signal's one, on its
//    queue, signals a binary semaphore. The GPU is never drained for it;
//  - one that waits for a value nobody has submitted yet is kept with all that follows on its queue, and goes when the
//    signal comes (vkSignalSemaphore or another queue's submission). Vulkan's drivers without the kernel's help do the same.
// Not here: sharing them with another process (SteamVR's layer does that, with a counter in shared memory).

struct tl_fence
{
	struct tl_fence *next;
	VkFence fence;
	int refs;
	VkSemaphore binary[4]; //!< waited on by its submission: free again once it has signaled
	uint32_t nbinary;
};
struct tl_point
{
	struct tl_point *next;
	uint64_t value;
	struct tl_fence *fence;
	struct tl_queue *queue;
};
struct tl_sem
{
	struct tl_sem *next;
	uint64_t reached, submitted;
	struct tl_point *points; //!< by value
};
struct tl_op
{
	struct tl_sem *sem;
	uint64_t value;
	VkPipelineStageFlags stage;
};
struct tl_submission
{
	struct tl_submission *next;
	VkSubmitInfo info; //!< the binary semaphores and the command buffers only
	VkFence fence;
	struct tl_op *waits, *signals;
	uint32_t nwaits, nsignals;
	VkDeviceGroupSubmitInfo group;
	VkProtectedSubmitInfo prot;
};
struct tl_queue
{
	struct tl_queue *next;
	VkQueue handle;
	struct tl_submission *head, **tail; //!< kept back
};
struct tl_device
{
	struct tl_device *next;
	void *key;
	VkDevice handle;
	bool on; //!< the application uses timeline semaphores and the driver has none
	pthread_mutex_t lock;
	pthread_cond_t cond; //!< something was submitted or signaled
	struct tl_sem *sems;
	struct tl_queue *queues;
	struct tl_fence *flying, *idle;
	VkSemaphore binary[32];
	uint32_t nbinary, kept;
	PFN_vkGetDeviceProcAddr gdpa;
#define X(f) PFN_vk##f f;
	X(DestroyDevice)
	X(DeviceWaitIdle)
	X(QueueSubmit)
	X(QueueWaitIdle)
	X(QueuePresentKHR)
	X(CreateSemaphore)
	X(DestroySemaphore)
	X(CreateFence)
	X(DestroyFence)
	X(ResetFences)
	X(GetFenceStatus)
	X(WaitForFences)
#undef X
};

static PFN_vkGetInstanceProcAddr g_real_gipa;
static PFN_vkGetDeviceProcAddr g_real_gdpa;
//! The driver's functions for one instance (its physical devices have the same dispatch word). A program may have several:
//! SteamVR's client makes one beside the application's.
struct tl_instance
{
	struct tl_instance *next;
	void *key;
#define TL_INSTANCE_FUNCS(X)                                                                                           \
	X(DestroyInstance)                                                                                             \
	X(CreateDevice)                                                                                                \
	X(EnumerateDeviceExtensionProperties)                                                                          \
	X(GetPhysicalDeviceFeatures2)                                                                                  \
	X(GetPhysicalDeviceProperties2)                                                                                \
	X(GetPhysicalDeviceExternalSemaphoreProperties)
#define X(f) PFN_vk##f f;
	TL_INSTANCE_FUNCS(X)
#undef X
};
static struct tl_instance *g_tl_instances;
static struct tl_device *g_tl_devices;
static pthread_mutex_t g_tl_lock = PTHREAD_MUTEX_INITIALIZER;

static struct tl_device *tl_of(const void *h)
{
	for (struct tl_device *d = __atomic_load_n(&g_tl_devices, __ATOMIC_ACQUIRE); d; d = d->next)
		if (__atomic_load_n(&d->key, __ATOMIC_RELAXED) == KEY(h))
			return d;
	return NULL;
}
static struct tl_instance *tl_instance_of(const void *h)
{
	for (struct tl_instance *i = __atomic_load_n(&g_tl_instances, __ATOMIC_ACQUIRE); i; i = i->next)
		if (__atomic_load_n(&i->key, __ATOMIC_RELAXED) == KEY(h))
			return i;
	return NULL;
}
static uint64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}
static uint64_t deadline(uint64_t timeout)
{
	uint64_t n = now_ns();
	return timeout > UINT64_MAX - n ? UINT64_MAX : n + timeout;
}

//! Qualcomm's driver returns VK_TIMEOUT at once for a timeout of UINT64_MAX (it overflows, src/vklayer-steamvr): long
//! waits are made of short ones.
static VkResult wait_fences(struct tl_device *d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout)
{
	const uint64_t slice = 1000000000ull;
	while (timeout > 60 * slice) {
		VkResult r = d->WaitForFences(d->handle, n, f, all, slice);
		if (r != VK_TIMEOUT)
			return r;
		if (timeout != UINT64_MAX)
			timeout -= slice;
	}
	return d->WaitForFences(d->handle, n, f, all, timeout);
}

// --- fences and points (d->lock held from here to the entry points) -----------------------------------------------------

static struct tl_fence *fence_new(struct tl_device *d)
{
	struct tl_fence *f = d->idle;
	if (f) {
		d->idle = f->next;
	} else {
		VkFenceCreateInfo ci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		f = calloc(1, sizeof(*f));
		if (!f || d->CreateFence(d->handle, &ci, NULL, &f->fence) != VK_SUCCESS) {
			free(f);
			return NULL;
		}
	}
	f->next = NULL;
	f->refs = 1;
	return f;
}
static void fence_drop(struct tl_device *d, struct tl_fence *f)
{
	if (--f->refs)
		return;
	for (uint32_t i = 0; i < f->nbinary; i++) {
		if (d->nbinary < COUNT(d->binary))
			d->binary[d->nbinary++] = f->binary[i];
		else
			d->DestroySemaphore(d->handle, f->binary[i], NULL);
	}
	f->nbinary = 0;
	d->ResetFences(d->handle, 1, &f->fence);
	f->next = d->idle;
	d->idle = f;
}
//! Whether its submission is done. A lost device counts as done: nobody may wait for it for ever.
static bool fence_done(struct tl_device *d, const struct tl_fence *f)
{
	return d->GetFenceStatus(d->handle, f->fence) != VK_NOT_READY;
}
static void collect(struct tl_device *d)
{
	for (struct tl_fence **p = &d->flying; *p;) {
		struct tl_fence *f = *p;
		if (fence_done(d, f)) {
			*p = f->next;
			fence_drop(d, f);
		} else {
			p = &f->next;
		}
	}
}

static void sem_reach(struct tl_device *d, struct tl_sem *s)
{
	while (s->points && (s->points->value <= s->reached || fence_done(d, s->points->fence))) {
		struct tl_point *p = s->points;
		if (p->value > s->reached)
			s->reached = p->value;
		s->points = p->next;
		fence_drop(d, p->fence);
		free(p);
	}
}
static struct tl_sem *sem_find(struct tl_device *d, VkSemaphore h)
{
	for (struct tl_sem *s = d->sems; s; s = s->next)
		if ((uint64_t)(uintptr_t)s == (uint64_t)h)
			return s;
	return NULL;
}
static struct tl_point *sem_point(struct tl_sem *s, uint64_t value)
{
	for (struct tl_point *p = s->points; p; p = p->next)
		if (p->value >= value)
			return p;
	return NULL;
}
static VkSemaphore binary_new(struct tl_device *d)
{
	VkSemaphoreCreateInfo ci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
	VkSemaphore b = VK_NULL_HANDLE;
	if (d->nbinary)
		return d->binary[--d->nbinary];
	return d->CreateSemaphore(d->handle, &ci, NULL, &b) == VK_SUCCESS ? b : VK_NULL_HANDLE;
}
static struct tl_queue *queue_of(struct tl_device *d, VkQueue h)
{
	struct tl_queue *q = d->queues;
	while (q && q->handle != h)
		q = q->next;
	if (!q && (q = calloc(1, sizeof(*q)))) {
		q->handle = h;
		q->tail = &q->head;
		q->next = d->queues;
		d->queues = q;
	}
	return q;
}

// --- submissions --------------------------------------------------------------------------------------------------------

//! Everything of a batch, copied: the caller's memory is gone when it is kept back.
static struct tl_submission *submission_new(struct tl_device *d, const VkSubmitInfo *si, VkFence fence)
{
	static const VkSubmitInfo none = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
	if (!si)
		si = &none;
	const uint32_t nw = si->waitSemaphoreCount, ns = si->signalSemaphoreCount, nc = si->commandBufferCount;
	const VkTimelineSemaphoreSubmitInfo *tv = find_struct(si->pNext, VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO);
	const VkDeviceGroupSubmitInfo *dg = find_struct(si->pNext, VK_STRUCTURE_TYPE_DEVICE_GROUP_SUBMIT_INFO);
	const VkProtectedSubmitInfo *pr = find_struct(si->pNext, VK_STRUCTURE_TYPE_PROTECTED_SUBMIT_INFO);
	// 8 more waits: one per queue that has to be waited for
	size_t size = sizeof(struct tl_submission) + (nw + ns) * sizeof(struct tl_op) + (nw + 8 + ns) * sizeof(VkSemaphore) +
	              nc * sizeof(VkCommandBuffer) + (nw + 8) * sizeof(VkPipelineStageFlags);
	struct tl_submission *s = calloc(1, size);
	if (!s)
		return NULL;
	s->waits = (struct tl_op *)(s + 1);
	s->signals = s->waits + nw;
	VkSemaphore *wb = (VkSemaphore *)(s->signals + ns), *sb = wb + nw + 8;
	VkCommandBuffer *cb = (VkCommandBuffer *)(sb + ns);
	VkPipelineStageFlags *st = (VkPipelineStageFlags *)(cb + nc);
	s->fence = fence;
	s->info = (VkSubmitInfo){VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, wb, st, nc, cb, 0, sb};
	if (nc)
		memcpy(cb, si->pCommandBuffers, nc * sizeof(*cb));
	for (uint32_t i = 0; i < nw; i++) {
		struct tl_sem *t = sem_find(d, si->pWaitSemaphores[i]);
		if (t) {
			s->waits[s->nwaits++] = (struct tl_op){t, tv && i < tv->waitSemaphoreValueCount ? tv->pWaitSemaphoreValues[i] : 0,
			                                       si->pWaitDstStageMask[i]};
		} else {
			st[s->info.waitSemaphoreCount] = si->pWaitDstStageMask[i];
			wb[s->info.waitSemaphoreCount++] = si->pWaitSemaphores[i];
		}
	}
	for (uint32_t i = 0; i < ns; i++) {
		struct tl_sem *t = sem_find(d, si->pSignalSemaphores[i]);
		if (t)
			s->signals[s->nsignals++] =
			    (struct tl_op){t, tv && i < tv->signalSemaphoreValueCount ? tv->pSignalSemaphoreValues[i] : 0, 0};
		else
			sb[s->info.signalSemaphoreCount++] = si->pSignalSemaphores[i];
	}
	if (pr) {
		s->prot = *pr;
		s->prot.pNext = NULL;
		s->info.pNext = &s->prot;
	}
	if (dg && dg->commandBufferCount == 0) { // (one device only here: its masks say nothing)
		s->group = *dg;
		s->group.pNext = s->info.pNext;
		s->info.pNext = &s->group;
	}
	return s;
}

static bool can_go(struct tl_device *d, const struct tl_submission *s)
{
	(void)d;
	for (uint32_t i = 0; i < s->nwaits; i++)
		if (s->waits[i].value > s->waits[i].sem->submitted)
			return false;
	return true;
}

static VkResult go(struct tl_device *d, struct tl_queue *q, struct tl_submission *s)
{
	struct tl_fence *f = NULL;
	struct
	{
		struct tl_queue *q;
		VkPipelineStageFlags stage;
	} from[8];
	uint32_t nfrom = 0;
	for (uint32_t i = 0; i < s->nwaits; i++) {
		const struct tl_op *w = &s->waits[i];
		sem_reach(d, w->sem);
		const struct tl_point *p = w->value > w->sem->reached ? sem_point(w->sem, w->value) : NULL;
		if (!p)
			continue;
		uint32_t k = 0;
		while (k < nfrom && from[k].q != p->queue)
			k++;
		if (k == COUNT(from))
			return VK_ERROR_TOO_MANY_OBJECTS;
		if (k == nfrom) {
			from[nfrom].q = p->queue;
			from[nfrom++].stage = 0;
		}
		from[k].stage |= w->stage;
	}
	if ((nfrom || s->nsignals) && !(f = fence_new(d)))
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	VkResult r = VK_SUCCESS;
	VkSemaphore *wb = (VkSemaphore *)s->info.pWaitSemaphores;
	VkPipelineStageFlags *st = (VkPipelineStageFlags *)s->info.pWaitDstStageMask;
	for (uint32_t k = 0; k < nfrom && r == VK_SUCCESS; k++) {
		VkSemaphore b = binary_new(d);
		if (!b) {
			r = VK_ERROR_OUT_OF_HOST_MEMORY;
			break;
		}
		if (f->nbinary == COUNT(f->binary)) { // more queues than this driver has
			d->DestroySemaphore(d->handle, b, NULL);
			r = VK_ERROR_TOO_MANY_OBJECTS;
			break;
		}
		VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .signalSemaphoreCount = 1, .pSignalSemaphores = &b};
		r = d->QueueSubmit(from[k].q->handle, 1, &si, VK_NULL_HANDLE);
		f->binary[f->nbinary++] = b;
		wb[s->info.waitSemaphoreCount] = b;
		st[s->info.waitSemaphoreCount++] = from[k].stage;
	}
	bool empty = !s->info.waitSemaphoreCount && !s->info.commandBufferCount && !s->info.signalSemaphoreCount && !s->nsignals;
	if (r == VK_SUCCESS)
		r = d->QueueSubmit(q->handle, empty ? 0 : 1, &s->info, f ? f->fence : s->fence);
	if (r == VK_SUCCESS && f && s->fence)
		r = d->QueueSubmit(q->handle, 0, NULL, s->fence);
	if (r != VK_SUCCESS) {
		say("vkQueueSubmit failed: %d", r);
		if (f) { // not known to be free: gone rather than used again
			d->DestroyFence(d->handle, f->fence, NULL);
			free(f);
		}
		return r;
	}
	for (uint32_t i = 0; i < s->nsignals; i++) {
		struct tl_sem *t = s->signals[i].sem;
		struct tl_point *n = malloc(sizeof(*n)), **at = &t->points;
		if (!n)
			return VK_ERROR_OUT_OF_HOST_MEMORY;
		while (*at && (*at)->value < s->signals[i].value)
			at = &(*at)->next;
		*n = (struct tl_point){*at, s->signals[i].value, f, q};
		*at = n;
		f->refs++;
		if (n->value > t->submitted)
			t->submitted = n->value;
	}
	if (f) {
		f->next = d->flying;
		d->flying = f;
	}
	return VK_SUCCESS;
}

//! What was kept back and can go now, on every queue, until nothing moves.
static VkResult release_kept(struct tl_device *d)
{
	VkResult res = VK_SUCCESS;
	for (bool moved = d->kept > 0; moved;) {
		moved = false;
		for (struct tl_queue *q = d->queues; q; q = q->next)
			while (q->head && can_go(d, q->head)) {
				struct tl_submission *s = q->head;
				if (!(q->head = s->next))
					q->tail = &q->head;
				d->kept--;
				VkResult r = go(d, q, s);
				if (r != VK_SUCCESS)
					res = r;
				free(s);
				moved = true;
			}
	}
	pthread_cond_broadcast(&d->cond);
	return res;
}

static VKAPI_ATTR VkResult VKAPI_CALL tl_QueueSubmit(VkQueue h, uint32_t n, const VkSubmitInfo *si, VkFence fence)
{
	struct tl_device *d = tl_of(h);
	if (!d->on)
		return d->QueueSubmit(h, n, si, fence);
	pthread_mutex_lock(&d->lock);
	collect(d);
	VkResult r = VK_SUCCESS;
	struct tl_queue *q = queue_of(d, h);
	bool plain = q && !q->head;
	for (uint32_t i = 0; i < n && plain; i++) {
		for (uint32_t k = 0; k < si[i].waitSemaphoreCount; k++)
			plain &= !sem_find(d, si[i].pWaitSemaphores[k]);
		for (uint32_t k = 0; k < si[i].signalSemaphoreCount; k++)
			plain &= !sem_find(d, si[i].pSignalSemaphores[k]);
	}
	if (plain || !q) {
		r = q ? d->QueueSubmit(h, n, si, fence) : VK_ERROR_OUT_OF_HOST_MEMORY;
		pthread_mutex_unlock(&d->lock);
		return r;
	}
	for (uint32_t i = 0; i < (n ? n : 1) && r == VK_SUCCESS; i++) {
		struct tl_submission *s = submission_new(d, n ? &si[i] : NULL, i + 1 >= n ? fence : VK_NULL_HANDLE);
		if (!s) {
			r = VK_ERROR_OUT_OF_HOST_MEMORY;
		} else if (!q->head && can_go(d, s)) {
			r = go(d, q, s);
			free(s);
		} else {
			*q->tail = s;
			q->tail = &s->next;
			d->kept++;
		}
	}
	VkResult kept = release_kept(d);
	pthread_mutex_unlock(&d->lock);
	return r != VK_SUCCESS ? r : kept;
}

//! Until nothing is kept back on this queue (NULL: on any).
static void wait_kept(struct tl_device *d, VkQueue h)
{
	for (;;) {
		bool any = false;
		for (const struct tl_queue *q = d->queues; q; q = q->next)
			any |= q->head && (!h || q->handle == h);
		if (!any)
			return;
		pthread_cond_wait(&d->cond, &d->lock);
	}
}
static VKAPI_ATTR VkResult VKAPI_CALL tl_QueuePresentKHR(VkQueue h, const VkPresentInfoKHR *pi)
{
	struct tl_device *d = tl_of(h);
	if (!d->on)
		return d->QueuePresentKHR(h, pi);
	pthread_mutex_lock(&d->lock);
	wait_kept(d, h);
	VkResult r = d->QueuePresentKHR(h, pi);
	pthread_mutex_unlock(&d->lock);
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL tl_QueueWaitIdle(VkQueue h)
{
	struct tl_device *d = tl_of(h);
	if (!d->on)
		return d->QueueWaitIdle(h);
	// with a fence, so that the other threads can go on submitting meanwhile
	pthread_mutex_lock(&d->lock);
	wait_kept(d, h);
	struct tl_fence *f = fence_new(d);
	VkResult r = f ? d->QueueSubmit(h, 0, NULL, f->fence) : VK_ERROR_OUT_OF_HOST_MEMORY;
	pthread_mutex_unlock(&d->lock);
	if (r == VK_SUCCESS)
		r = wait_fences(d, 1, &f->fence, VK_TRUE, UINT64_MAX);
	pthread_mutex_lock(&d->lock);
	if (f)
		fence_drop(d, f);
	collect(d);
	pthread_mutex_unlock(&d->lock);
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL tl_DeviceWaitIdle(VkDevice h)
{
	struct tl_device *d = tl_of(h);
	pthread_mutex_lock(&d->lock);
	wait_kept(d, VK_NULL_HANDLE);
	VkResult r = d->DeviceWaitIdle(h);
	collect(d);
	pthread_mutex_unlock(&d->lock);
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL tl_WaitForFences(VkDevice h, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout)
{
	struct tl_device *d = tl_of(h);
	if (d->on && timeout) {
		// the driver has to have a fence before one waits for it: not those of submissions kept back
		uint64_t end = deadline(timeout);
		pthread_mutex_lock(&d->lock);
		for (;;) {
			uint32_t back = 0;
			for (const struct tl_queue *q = d->queues; q && d->kept; q = q->next)
				for (const struct tl_submission *s = q->head; s; s = s->next)
					for (uint32_t i = 0; i < n; i++)
						back += s->fence && s->fence == f[i];
			if (!back || (!all && back < n) || now_ns() >= end)
				break;
			uint64_t until = end < now_ns() + 1000000000ull ? end : now_ns() + 1000000000ull;
			struct timespec ts = {(time_t)(until / 1000000000ull), (long)(until % 1000000000ull)};
			pthread_cond_timedwait(&d->cond, &d->lock, &ts);
		}
		pthread_mutex_unlock(&d->lock);
		uint64_t now = now_ns();
		timeout = end == UINT64_MAX ? end : end > now ? end - now : 0;
	}
	return wait_fences(d, n, f, all, timeout);
}

// --- the semaphores' own functions -----------------------------------------------------------------------------------------

static VKAPI_ATTR VkResult VKAPI_CALL tl_CreateSemaphore(VkDevice h, const VkSemaphoreCreateInfo *ci,
                                                         const VkAllocationCallbacks *alloc, VkSemaphore *out)
{
	struct tl_device *d = tl_of(h);
	const VkSemaphoreTypeCreateInfo *t = find_struct(ci->pNext, VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
	if (!d->on || !t || t->semaphoreType != VK_SEMAPHORE_TYPE_TIMELINE)
		return d->CreateSemaphore(h, ci, alloc, out);
	struct tl_sem *s = calloc(1, sizeof(*s));
	if (!s)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	s->reached = s->submitted = t->initialValue;
	pthread_mutex_lock(&d->lock);
	s->next = d->sems;
	d->sems = s;
	pthread_mutex_unlock(&d->lock);
	*out = (VkSemaphore)(uintptr_t)s;
	return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL tl_DestroySemaphore(VkDevice h, VkSemaphore sem, const VkAllocationCallbacks *alloc)
{
	struct tl_device *d = tl_of(h);
	bool found = false;
	pthread_mutex_lock(&d->lock);
	for (struct tl_sem **p = &d->sems; *p && sem; p = &(*p)->next)
		if ((uint64_t)(uintptr_t)*p == (uint64_t)sem) {
			struct tl_sem *s = *p;
			*p = s->next;
			while (s->points) {
				struct tl_point *n = s->points;
				s->points = n->next;
				fence_drop(d, n->fence); // (never the last one before it has signaled: d->flying holds it too)
				free(n);
			}
			free(s);
			found = true;
			break;
		}
	pthread_mutex_unlock(&d->lock);
	if (!found)
		d->DestroySemaphore(h, sem, alloc);
}
static VKAPI_ATTR VkResult VKAPI_CALL tl_GetSemaphoreCounterValue(VkDevice h, VkSemaphore sem, uint64_t *v)
{
	struct tl_device *d = tl_of(h);
	pthread_mutex_lock(&d->lock);
	struct tl_sem *s = sem_find(d, sem);
	if (s) {
		sem_reach(d, s);
		*v = s->reached;
	}
	pthread_mutex_unlock(&d->lock);
	return s ? VK_SUCCESS : VK_ERROR_UNKNOWN;
}
static VKAPI_ATTR VkResult VKAPI_CALL tl_SignalSemaphore(VkDevice h, const VkSemaphoreSignalInfo *i)
{
	struct tl_device *d = tl_of(h);
	pthread_mutex_lock(&d->lock);
	struct tl_sem *s = sem_find(d, i->semaphore);
	VkResult r = VK_ERROR_UNKNOWN;
	if (s) {
		sem_reach(d, s);
		if (i->value > s->reached)
			s->reached = i->value;
		if (i->value > s->submitted)
			s->submitted = i->value;
		r = release_kept(d);
	}
	pthread_mutex_unlock(&d->lock);
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL tl_WaitSemaphores(VkDevice h, const VkSemaphoreWaitInfo *wi, uint64_t timeout)
{
	struct tl_device *d = tl_of(h);
	const bool any = wi->flags & VK_SEMAPHORE_WAIT_ANY_BIT;
	const uint64_t end = deadline(timeout);
	const uint32_t n = wi->semaphoreCount;
	struct tl_fence **held = malloc((n + 1) * sizeof(*held));
	VkFence *fences = malloc((n + 1) * sizeof(*fences));
	VkResult r = held && fences ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY;
	pthread_mutex_lock(&d->lock);
	while (r == VK_SUCCESS) {
		uint32_t there = 0, nf = 0;
		for (uint32_t i = 0; i < n; i++) {
			struct tl_sem *s = sem_find(d, wi->pSemaphores[i]);
			if (!s) {
				r = VK_ERROR_UNKNOWN;
				break;
			}
			sem_reach(d, s);
			const struct tl_point *p = s->reached >= wi->pValues[i] ? NULL : sem_point(s, wi->pValues[i]);
			if (s->reached >= wi->pValues[i])
				there++;
			else if (p)
				held[nf++] = p->fence;
		}
		if (r != VK_SUCCESS || there == n || (any && there))
			break;
		uint64_t now = now_ns();
		if (now >= end) {
			r = VK_TIMEOUT;
			break;
		}
		uint64_t left = end == UINT64_MAX ? UINT64_MAX : end - now;
		const bool complete = there + nf == n;
		if (nf && (complete || any)) {
			// the GPU has the signals: wait there. When one of an "any" is not submitted yet, look again soon
			for (uint32_t i = 0; i < nf; i++) {
				held[i]->refs++;
				fences[i] = held[i]->fence;
			}
			pthread_mutex_unlock(&d->lock);
			if (!complete && left > 1000000)
				left = 1000000;
			VkResult w = wait_fences(d, nf, fences, !any, left);
			pthread_mutex_lock(&d->lock);
			for (uint32_t i = 0; i < nf; i++)
				fence_drop(d, held[i]);
			if (w < 0)
				r = w;
		} else {
			if (left > 1000000000ull)
				left = 1000000000ull;
			uint64_t until = now + left;
			struct timespec ts = {(time_t)(until / 1000000000ull), (long)(until % 1000000000ull)};
			pthread_cond_timedwait(&d->cond, &d->lock, &ts);
		}
	}
	pthread_mutex_unlock(&d->lock);
	free(held);
	free(fences);
	return r;
}

// --- the driver as seen from above: with VK_KHR_timeline_semaphore ----------------------------------------------------------

#define TL_EXT "VK_KHR_timeline_semaphore"

//! The driver's extensions; *own: whether it has timeline semaphores.
static VkExtensionProperties *real_extensions(VkPhysicalDevice pd, uint32_t *n, bool *own)
{
	PFN_vkEnumerateDeviceExtensionProperties list = tl_instance_of(pd)->EnumerateDeviceExtensionProperties;
	*n = 0;
	*own = false;
	list(pd, NULL, n, NULL);
	VkExtensionProperties *e = calloc(*n + 1, sizeof(*e));
	if (!e || list(pd, NULL, n, e) != VK_SUCCESS)
		*n = 0;
	for (uint32_t i = 0; i < *n; i++)
		*own |= !strcmp(e[i].extensionName, TL_EXT);
	return e;
}
static VKAPI_ATTR VkResult VKAPI_CALL tl_EnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char *layer, uint32_t *n,
                                                                            VkExtensionProperties *props)
{
	uint32_t m = 0;
	bool own;
	(void)layer;
	VkExtensionProperties *e = real_extensions(pd, &m, &own);
	if (!e)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	if (!own) {
		snprintf(e[m].extensionName, sizeof(e[m].extensionName), "%s", TL_EXT);
		e[m++].specVersion = VK_KHR_TIMELINE_SEMAPHORE_SPEC_VERSION;
	}
	uint32_t c = !props ? m : *n < m ? *n : m;
	if (props)
		memcpy(props, e, c * sizeof(*e));
	*n = c;
	free(e);
	return c < m ? VK_INCOMPLETE : VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL tl_GetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f)
{
	// The driver leaves a structure it does not know as it was. Khronos' layer reads the answer out of it, and an application that
	// asks twice, or leaves its memory as it is, made it believe that the driver has synchronization2 (2026-12-24)
	uint32_t n = 0;
	bool own;
	VkExtensionProperties *e = real_extensions(pd, &n, &own);
	for (VkBaseOutStructure *s = f->pNext; s; s = s->pNext)
		for (uint32_t i = 0; i < S_COUNT; i++) {
			bool known = g_structs[i].type != s->sType || g_structs[i].ver == 11;
			for (uint32_t k = 0; k < n && !known; k++)
				known = !strcmp(e[k].extensionName, g_structs[i].ext);
			if (!known)
				memset(s + 1, 0, g_structs[i].size - sizeof(*s));
		}
	free(e);
	tl_instance_of(pd)->GetPhysicalDeviceFeatures2(pd, f);
	VkPhysicalDeviceTimelineSemaphoreFeatures *t =
	    (void *)find_struct(f->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES);
	if (t)
		t->timelineSemaphore = VK_TRUE;
}
static VKAPI_ATTR void VKAPI_CALL tl_GetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2 *p)
{
	tl_instance_of(pd)->GetPhysicalDeviceProperties2(pd, p);
	VkPhysicalDeviceTimelineSemaphoreProperties *t =
	    (void *)find_struct(p->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_PROPERTIES);
	if (t)
		t->maxTimelineSemaphoreValueDifference = UINT64_MAX;
}
static VKAPI_ATTR void VKAPI_CALL tl_GetPhysicalDeviceExternalSemaphoreProperties(
    VkPhysicalDevice pd, const VkPhysicalDeviceExternalSemaphoreInfo *i, VkExternalSemaphoreProperties *p)
{
	tl_instance_of(pd)->GetPhysicalDeviceExternalSemaphoreProperties(pd, i, p);
	const VkSemaphoreTypeCreateInfo *t = find_struct(i->pNext, VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO);
	if (!t || t->semaphoreType != VK_SEMAPHORE_TYPE_TIMELINE)
		return;
	uint32_t n;
	bool own;
	free(real_extensions(pd, &n, &own));
	if (!own)
		p->exportFromImportedHandleTypes = p->compatibleHandleTypes = p->externalSemaphoreFeatures = 0;
}

static VKAPI_ATTR VkResult VKAPI_CALL tl_CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *alloc,
                                                        VkInstance *out)
{
	struct tl_instance *i = calloc(1, sizeof(*i));
	PFN_vkCreateInstance create = (PFN_vkCreateInstance)g_real_gipa(VK_NULL_HANDLE, "vkCreateInstance");
	VkResult r = !i ? VK_ERROR_OUT_OF_HOST_MEMORY : create ? create(ci, alloc, out) : VK_ERROR_INITIALIZATION_FAILED;
	if (r != VK_SUCCESS) {
		free(i);
		return r;
	}
	i->key = KEY(*out);
#define X(f) i->f = (PFN_vk##f)g_real_gipa(*out, "vk" #f);
	TL_INSTANCE_FUNCS(X)
#undef X
	pthread_mutex_lock(&g_tl_lock);
	i->next = g_tl_instances;
	__atomic_store_n(&g_tl_instances, i, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&g_tl_lock);
	return r;
}
static VKAPI_ATTR void VKAPI_CALL tl_DestroyInstance(VkInstance h, const VkAllocationCallbacks *alloc)
{
	struct tl_instance *i = h ? tl_instance_of(h) : NULL;
	if (!i)
		return;
	__atomic_store_n(&i->key, NULL, __ATOMIC_RELAXED); // (the entry stays, as in tl_DestroyDevice)
	i->DestroyInstance(h, alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL tl_CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci,
                                                      const VkAllocationCallbacks *alloc, VkDevice *out)
{
	uint32_t n = 0, m = 0;
	bool own, asked = false;
	VkExtensionProperties *e = real_extensions(pd, &n, &own);
	const char **names = calloc(ci->enabledExtensionCount + 1, sizeof(*names));
	struct tl_device *d = calloc(1, sizeof(*d));
	VkResult r = VK_ERROR_OUT_OF_HOST_MEMORY;
	if (!e || !names || !d)
		goto fail;
	VkDeviceCreateInfo c = *ci;
	for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
		asked |= !own && !strcmp(ci->ppEnabledExtensionNames[i], TL_EXT);
		// The driver gets the ones it lists. vk13.c has refused what nobody has; Khronos' layer leaves the name of its own in
		// when the extension is on without its feature.
		for (uint32_t k = 0; k < n; k++)
			if (!strcmp(ci->ppEnabledExtensionNames[i], e[k].extensionName)) {
				names[m++] = ci->ppEnabledExtensionNames[i];
				break;
			}
	}
	c.enabledExtensionCount = m;
	c.ppEnabledExtensionNames = names;
	// the feature's structure is a copy made by CreateDevice (vk13.c), so it can be taken out for the call
	const VkBaseOutStructure *was = NULL;
	VkBaseOutStructure *before = NULL;
	for (VkBaseOutStructure *s = (VkBaseOutStructure *)&c; s->pNext && !own; s = s->pNext)
		if (s->pNext->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES) {
			before = s;
			was = s->pNext;
			s->pNext = s->pNext->pNext;
			break;
		}
	r = tl_instance_of(pd)->CreateDevice(pd, &c, alloc, out);
	if (before)
		before->pNext = (VkBaseOutStructure *)was;
	if (r != VK_SUCCESS)
		goto fail;
	d->key = KEY(*out);
	d->handle = *out;
	d->on = asked;
	d->gdpa = g_real_gdpa;
	pthread_mutex_init(&d->lock, NULL);
	pthread_condattr_t ca;
	pthread_condattr_init(&ca);
	pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
	pthread_cond_init(&d->cond, &ca);
	pthread_condattr_destroy(&ca);
#define X(f) d->f = (PFN_vk##f)g_real_gdpa(*out, "vk" #f);
	X(DestroyDevice)
	X(DeviceWaitIdle)
	X(QueueSubmit)
	X(QueueWaitIdle)
	X(QueuePresentKHR)
	X(CreateSemaphore)
	X(DestroySemaphore)
	X(CreateFence)
	X(DestroyFence)
	X(ResetFences)
	X(GetFenceStatus)
	X(WaitForFences)
#undef X
	pthread_mutex_lock(&g_tl_lock);
	d->next = g_tl_devices;
	__atomic_store_n(&g_tl_devices, d, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&g_tl_lock);
	d = NULL;
fail:
	free(d);
	free(e);
	free(names);
	return r;
}
static VKAPI_ATTR void VKAPI_CALL tl_DestroyDevice(VkDevice h, const VkAllocationCallbacks *alloc)
{
	struct tl_device *d = h ? tl_of(h) : NULL;
	if (!d)
		return;
	while (d->sems)
		tl_DestroySemaphore(h, (VkSemaphore)(uintptr_t)d->sems, NULL);
	while (d->flying) { // the application has waited for the device
		struct tl_fence *f = d->flying;
		d->flying = f->next;
		fence_drop(d, f);
	}
	while (d->idle) {
		struct tl_fence *f = d->idle;
		d->idle = f->next;
		d->DestroyFence(h, f->fence, NULL);
		free(f);
	}
	for (uint32_t i = 0; i < d->nbinary; i++)
		d->DestroySemaphore(h, d->binary[i], NULL);
	while (d->queues) {
		struct tl_queue *q = d->queues;
		d->queues = q->next;
		while (q->head) {
			struct tl_submission *s = q->head;
			q->head = s->next;
			free(s);
		}
		free(q);
	}
	// the entry stays, empty: another thread may be walking the list (tl_of). A program makes a few devices in its life.
	// Before the driver frees it: the next device may get the same dispatch word at once
	__atomic_store_n(&d->key, NULL, __ATOMIC_RELAXED);
	d->DestroyDevice(h, alloc);
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL tail_gdpa(VkDevice h, const char *name)
{
	const struct tl_device *d = tl_of(h);
	if (!d)
		return g_real_gdpa(h, name);
#define T(f)                                                                                                           \
	if (!strcmp(name, "vk" #f))                                                                                    \
		return (PFN_vkVoidFunction)tl_##f;
	T(DestroyDevice)
	T(WaitForFences)
	if (d->on) {
		T(QueueSubmit)
		T(QueuePresentKHR)
		T(QueueWaitIdle)
		T(DeviceWaitIdle)
		T(CreateSemaphore)
		T(DestroySemaphore)
#define T2(f)                                                                                                          \
	T(f)                                                                                                           \
	if (!strcmp(name, "vk" #f "KHR"))                                                                              \
		return (PFN_vkVoidFunction)tl_##f;
		T2(GetSemaphoreCounterValue)
		T2(WaitSemaphores)
		T2(SignalSemaphore)
	}
	return d->gdpa(h, name);
}
//! (Khronos' layers may ask without an instance, which Android's loader does not answer for these.)
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL tail_gipa(VkInstance in, const char *name)
{
	T(CreateInstance)
	T(DestroyInstance)
	T(CreateDevice)
	T(EnumerateDeviceExtensionProperties)
	T2(GetPhysicalDeviceFeatures2)
	T2(GetPhysicalDeviceProperties2)
	T2(GetPhysicalDeviceExternalSemaphoreProperties)
#undef T
#undef T2
	return g_real_gipa(in, name);
}
