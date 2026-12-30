// quest1_compat_submit: the queue submission worker: submits off the caller's thread, fences given back, vkQueueSubmit.
// Part of quest1_compat.c (included by it, in this order: one translation unit).

// --- queue submission worker -------------------------------------------------------------------------

struct timeline_op
{
	struct tsem *sem;
	uint64_t value;
	VkPipelineStageFlags stage; //!< waits: the app's stage mask
	VkSemaphore bin;            //!< signals: binary semaphore signaled along; waits: the one waited on
	bool consumed;              //!< signals: a later submission waits on bin
};

struct batch
{
	VkSubmitInfo info; // binary semaphores and command buffers only, arrays owned below
	VkSemaphore *wait_sems;
	VkPipelineStageFlags *wait_stages;
	VkCommandBuffer *cmds;
	VkSemaphore *signal_sems;
	struct timeline_op *waits, *signals;
	uint32_t nwaits, nsignals;
};

struct submit_job
{
	struct submit_job *next;
	VkQueue queue;
	struct batch *batches;
	uint32_t nbatches;
	VkFence app_fence;
	VkFence fence; // internal, when there are timeline signals or binary semaphores to recycle
	bool fence_lost; // its submission failed: the fence never signals (the completer must not wait for it)
	bool needs_fence; // owns a binary wait or has a timeline signal
	uint64_t picture; // the count of the game's picture that this submission fills (quest1_app_done.h), 0: none
};

//! A game's side of quest1_app_done.h: vrclient's pictures, and in whose memory vrcompositor is told of them
static struct
{
	pthread_mutex_t lock;
	uint64_t sent, done; //!< vrclient's counts: the last picture submitted, the last one finished
	struct tsem *page;
} qad = {PTHREAD_MUTEX_INITIALIZER};

static void qad_submitted(uint64_t count)
{
	pthread_mutex_lock(&qad.lock);
	if (count <= qad.sent) // (another semaphore: it counts from the beginning)
		qad.done = 0;
	qad.sent = count;
	qor_picture(qad.page ? &qad.page->sh->app : NULL, count, false);
	if (qad.page)
		q1_done_sent(&qad.page->sh->app, (uint32_t)getpid(), qad.sent, qad.done, now_ns());
	pthread_mutex_unlock(&qad.lock);
}

//! vrclient waits for a value of vrcompositor's semaphore t: that is the one
static void qad_page(struct tsem *t)
{
	struct tsem *old = NULL;
	pthread_mutex_lock(&qad.lock);
	if (qad.sent && qad.page != t) {
		old = qad.page;
		atomic_fetch_add(&t->refs, 1);
		qad.page = t;
		qor_picture(&t->sh->app, 0, true);
		q1_done_sent(&t->sh->app, (uint32_t)getpid(), qad.sent, qad.done, now_ns());
	}
	pthread_mutex_unlock(&qad.lock);
	if (old)
		tsem_put(old);
}

static void qad_finished(uint64_t count)
{
	pthread_mutex_lock(&qad.lock);
	if (count <= qad.sent)
		qad.done = count;
	if (qad.page)
		q1_done_fence(&qad.page->sh->app, (uint32_t)getpid(), qad.done);
	pthread_mutex_unlock(&qad.lock);
}

static void job_free(struct submit_job *j)
{
	for (uint32_t b = 0; b < j->nbatches; b++) {
		struct batch *x = &j->batches[b];
		for (uint32_t i = 0; i < x->nwaits; i++)
			tsem_put(x->waits[i].sem);
		for (uint32_t i = 0; i < x->nsignals; i++)
			tsem_put(x->signals[i].sem);
		free(x->wait_sems);
		free(x->wait_stages);
		free(x->cmds);
		free(x->signal_sems);
		free(x->waits);
		free(x->signals);
	}
	free(j->batches);
	free(j);
}

// The worker resolves a job's waits before it submits any of it. A timeline signal must get to the GPU
// before a later batch can wait on it (even indirectly, through a host wait and signal). On the Quest
// the first signal timed out every time with both batches in one job (2026-12-20, docs/steamvr-port.md).
// Also bound each job to the worker's stack array, keeping the remaining batches for the next job.
#define JOB_BATCHES 64

static struct submit_job *job_build(VkQueue queue, uint32_t n, const VkSubmitInfo *submits)
{
	if (n > JOB_BATCHES)
		n = JOB_BATCHES;
	for (uint32_t b = 0; b + 1 < n; b++) {
		if (submits[b].signalSemaphoreCount &&
		    find_struct(submits[b].pNext, VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO)) {
			n = b + 1;
			break;
		}
	}

	struct submit_job *j = calloc(1, sizeof(*j));
	if (!j)
		return NULL;
	j->queue = queue;
	j->batches = calloc(n ? n : 1, sizeof(struct batch));
	if (!j->batches) {
		free(j);
		return NULL;
	}
	j->nbatches = n;
	for (uint32_t b = 0; b < n; b++) {
		const VkSubmitInfo *s = &submits[b];
		struct batch *x = &j->batches[b];
		const VkTimelineSemaphoreSubmitInfo *tl =
		    find_struct(s->pNext, VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO);
		// room for a binary semaphore per timeline wait and signal (see worker_main)
		size_t nw = s->waitSemaphoreCount, nsig = s->signalSemaphoreCount, nc = s->commandBufferCount;
		x->wait_sems = calloc(nw + 1, sizeof(VkSemaphore));
		x->wait_stages = calloc(nw + 1, sizeof(VkPipelineStageFlags));
		x->waits = calloc(nw + 1, sizeof(struct timeline_op));
		x->signal_sems = calloc(2 * nsig + 1, sizeof(VkSemaphore));
		x->signals = calloc(nsig + 1, sizeof(struct timeline_op));
		x->cmds = calloc(nc + 1, sizeof(VkCommandBuffer));
		if (!x->wait_sems || !x->wait_stages || !x->waits || !x->signal_sems || !x->signals || !x->cmds) {
			job_free(j);
			return NULL;
		}
		if (nc)
			memcpy(x->cmds, s->pCommandBuffers, nc * sizeof(VkCommandBuffer));

		uint32_t nb = 0;
		for (uint32_t i = 0; i < s->waitSemaphoreCount; i++) {
			struct tsem *t = tsem_get(s->pWaitSemaphores[i]);
			if (t) {
				x->waits[x->nwaits].sem = t;
				x->waits[x->nwaits].stage = s->pWaitDstStageMask[i];
				x->waits[x->nwaits++].value =
				    tl && i < tl->waitSemaphoreValueCount ? tl->pWaitSemaphoreValues[i] : 0;
			} else {
				x->wait_sems[nb] = s->pWaitSemaphores[i];
				x->wait_stages[nb++] = s->pWaitDstStageMask[i];
			}
		}
		uint32_t ns = 0;
		for (uint32_t i = 0; i < s->signalSemaphoreCount; i++) {
			struct tsem *t = tsem_get(s->pSignalSemaphores[i]);
			if (t) {
				x->signals[x->nsignals].sem = t;
				x->signals[x->nsignals++].value =
				    tl && i < tl->signalSemaphoreValueCount ? tl->pSignalSemaphoreValues[i] : 0;
				j->needs_fence = true;
			} else {
				x->signal_sems[ns++] = s->pSignalSemaphores[i];
			}
		}
		x->info = (VkSubmitInfo){VK_STRUCTURE_TYPE_SUBMIT_INFO};
		// other pNext structures (device group, protected...) are not used by SteamVR
		x->info.waitSemaphoreCount = nb;
		x->info.pWaitSemaphores = x->wait_sems;
		x->info.pWaitDstStageMask = x->wait_stages;
		x->info.commandBufferCount = s->commandBufferCount;
		x->info.pCommandBuffers = x->cmds;
		x->info.signalSemaphoreCount = ns;
		x->info.pSignalSemaphores = x->signal_sems;
	}
	return j;
}

static VkFence fence_take(struct device *d)
{
	VkFence f = VK_NULL_HANDLE;
	pthread_mutex_lock(&d->mutex);
	if (d->fence_pool_count)
		f = d->fence_pool[--d->fence_pool_count];
	pthread_mutex_unlock(&d->mutex);
	if (f == VK_NULL_HANDLE) {
		VkFenceCreateInfo ci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		if (d->CreateFence(d->handle, &ci, NULL, &f) != VK_SUCCESS)
			return VK_NULL_HANDLE;
	}
	return f;
}

static void fence_give(struct device *d, VkFence f)
{
	d->ResetFences(d->handle, 1, &f);
	pthread_mutex_lock(&d->mutex);
	if (d->fence_pool_count < 32)
		d->fence_pool[d->fence_pool_count++] = f;
	else
		d->DestroyFence(d->handle, f, NULL);
	pthread_mutex_unlock(&d->mutex);
}

static void *worker_main(void *arg)
{
	struct device *d = arg;
	pthread_setname_np(pthread_self(), "q1compat submit");
	q1_realtime("compat: submit thread", Q1_RT_MAX);
	pthread_mutex_lock(&d->mutex);
	for (;;) {
		while (!d->head && !d->stop)
			pthread_cond_wait(&d->cond, &d->mutex);
		if (!d->head && d->stop)
			break;
		// Leave the job visible to WaitForFences until the blob has taken its fence. Only this
		// worker takes jobs off the head. A producer can still append at the tail under the lock.
		struct submit_job *j = d->head;
		pthread_mutex_unlock(&d->mutex);

		// Timeline waits: the blob cannot wait for a value on the GPU. When an earlier submission of
		// this process signals the value and is still in flight, wait on the binary semaphore it
		// signals along (once: a binary wait consumes it); otherwise wait on the CPU. A CPU wait
		// drains the GPU and costs a thread round trip, a GPU wait keeps the queues busy.
		for (uint32_t b = 0; b < j->nbatches; b++) {
			struct batch *x = &j->batches[b];
			for (uint32_t i = 0; i < x->nwaits; i++) {
				struct timeline_op *w = &x->waits[i];
				struct shared_counter *sh = w->sem->sh;
				pthread_mutex_lock(&d->mutex);
				struct timeline_op *src = NULL;
				if (atomic_load(&sh->value) < w->value)
					for (uint32_t k = 0; k < d->npending && !src; k++) {
						struct timeline_op *o = d->pending[k];
						if (o->sem->sh == sh && o->value >= w->value && !o->consumed)
							src = o;
					}
				if (src) {
					src->consumed = true;
					w->bin = src->bin;
					x->wait_sems[x->info.waitSemaphoreCount] = w->bin;
					x->wait_stages[x->info.waitSemaphoreCount++] = w->stage;
					j->needs_fence = true;
					d->gpu_waits++;
				}
				pthread_mutex_unlock(&d->mutex);
				if (!src && atomic_load(&sh->value) < w->value) {
					uint64_t t0 = now_ns();
					submit_wait(w->sem, sh, w->value);
					d->cpu_waits++;
					d->cpu_wait_ns += now_ns() - t0;
				}
			}
			// every timeline signal also signals a fresh binary semaphore, for later GPU waits
			for (uint32_t i = 0; i < x->nsignals; i++) {
				VkSemaphoreCreateInfo ci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
				VkSemaphore bin;
				if (d->CreateSemaphore(d->handle, &ci, NULL, &bin) == VK_SUCCESS) {
					x->signals[i].bin = bin;
					x->signal_sems[x->info.signalSemaphoreCount++] = bin;
				}
			}
		}

		VkSubmitInfo infos[JOB_BATCHES];
		uint32_t n = j->nbatches;
		for (uint32_t b = 0; b < n; b++)
			infos[b] = j->batches[b].info;
		bool fenced = j->needs_fence;
		if (fenced)
			j->fence = fence_take(d);

		pthread_mutex_lock(&d->queue_mutex);
		VkResult r = d->QueueSubmit(j->queue, n, infos, fenced ? j->fence : j->app_fence);
		j->fence_lost = r != VK_SUCCESS;
		if (r == VK_SUCCESS && fenced && j->app_fence != VK_NULL_HANDLE)
			r = d->QueueSubmit(j->queue, 0, NULL, j->app_fence);
		pthread_mutex_unlock(&d->queue_mutex);
		if (r != VK_SUCCESS)
			LOG("vkQueueSubmit failed: %d\n", r);

		pthread_mutex_lock(&d->mutex);
		d->head = j->next;
		if (!d->head)
			d->tail = NULL;
		// the signals are on the GPU now: later submissions may wait on their binary semaphores
		for (uint32_t b = 0; b < n && r == VK_SUCCESS; b++)
			for (uint32_t i = 0; i < j->batches[b].nsignals; i++)
				if (j->batches[b].signals[i].bin != VK_NULL_HANDLE && d->npending < 256)
					d->pending[d->npending++] = &j->batches[b].signals[i];
		uint64_t now = now_ns();
		if (!d->stat_since) {
			d->stat_since = now;
		} else if (now - d->stat_since > 5000000000ull) {
			LOG("timeline waits in 5 s: %llu on the GPU, %llu on the CPU (%.2f ms each)\n",
			    (unsigned long long)d->gpu_waits, (unsigned long long)d->cpu_waits,
			    d->cpu_waits ? d->cpu_wait_ns / (double)d->cpu_waits / 1e6 : 0.0);
			d->stat_since = now;
			d->gpu_waits = d->cpu_waits = d->cpu_wait_ns = 0;
		}
		j->next = NULL;
		if (d->done_tail)
			d->done_tail->next = j;
		else
			d->done_head = j;
		d->done_tail = j;
		pthread_cond_broadcast(&d->cond);
	}
	pthread_mutex_unlock(&d->mutex);
	return NULL;
}

static void *completer_main(void *arg)
{
	struct device *d = arg;
	pthread_setname_np(pthread_self(), "q1compat done");
	q1_realtime("compat: completion thread", Q1_RT_MAX);
	pthread_mutex_lock(&d->mutex);
	for (;;) {
		while (!d->done_head && !d->stop)
			pthread_cond_wait(&d->cond, &d->mutex);
		if (!d->done_head && d->stop && !d->head)
			break;
		if (!d->done_head)
			continue;
		struct submit_job *j = d->done_head;
		d->done_head = j->next;
		if (!d->done_head)
			d->done_tail = NULL;
		pthread_mutex_unlock(&d->mutex);

		if (j->fence != VK_NULL_HANDLE) {
			// A failed submission's fence never signals: waiting for it hung this thread, and with it every timeline
			// wait of the process and the drains of QueueWaitIdle, DeviceWaitIdle and DestroyDevice (2026-12-12
			// review). Its signals are given anyway: the waiters go on (the work is lost either way).
			if (!j->fence_lost)
				wait_fence(d, d->handle, j->fence);
			if (j->picture && !j->fence_lost)
				qad_finished(j->picture);
			for (uint32_t b = 0; b < j->nbatches; b++)
				for (uint32_t i = 0; i < j->batches[b].nsignals; i++)
					counter_signal(j->batches[b].signals[i].sem->sh, j->batches[b].signals[i].value);
			fence_give(d, j->fence);
		} else if (j->needs_fence) {
			// Without a fence, drain before publishing signals or destroying a binary semaphore
			// consumed by this job. A split-off wait can own one even with no signals of its own.
			pthread_mutex_lock(&d->queue_mutex);
			d->QueueWaitIdle(j->queue);
			pthread_mutex_unlock(&d->queue_mutex);
			for (uint32_t b = 0; b < j->nbatches; b++)
				for (uint32_t i = 0; i < j->batches[b].nsignals; i++)
					counter_signal(j->batches[b].signals[i].sem->sh, j->batches[b].signals[i].value);
		}
		// Binary semaphores: one this job signaled that nobody waits on is idle now; one a later
		// job consumed is destroyed by that job; the ones this job waited on are done.
		pthread_mutex_lock(&d->mutex);
		for (uint32_t b = 0; b < j->nbatches; b++) {
			struct batch *x = &j->batches[b];
			for (uint32_t i = 0; i < x->nsignals; i++) {
				struct timeline_op *o = &x->signals[i];
				for (uint32_t k = 0; k < d->npending; k++)
					if (d->pending[k] == o) {
						d->pending[k] = d->pending[--d->npending];
						break;
					}
				if (o->bin != VK_NULL_HANDLE && !o->consumed)
					d->DestroySemaphore(d->handle, o->bin, NULL);
			}
			for (uint32_t i = 0; i < x->nwaits; i++)
				if (x->waits[i].bin != VK_NULL_HANDLE)
					d->DestroySemaphore(d->handle, x->waits[i].bin, NULL);
		}
		pthread_mutex_unlock(&d->mutex);
		job_free(j);

		pthread_mutex_lock(&d->mutex);
		d->inflight--;
		pthread_cond_broadcast(&d->cond);
	}
	pthread_mutex_unlock(&d->mutex);
	return NULL;
}

static void ft(const char *what, int64_t arg); // quest1_display.c (frame trace)

static void qsp_submit(uint32_t n, const VkSubmitInfo *submits); // quest1_rpmerge.c (the stream's pose)
static void su_submit(uint32_t n, const VkSubmitInfo *submits); // quest1_sameupdate.c
static bool qdb_vrlink(void); // quest1_modifier.c
static VkCommandBuffer qmc_submit(uint32_t n, const VkSubmitInfo *submits, uint32_t *at); // quest1_compose.c
static uint32_t qwc_submit(VkQueue queue, struct submit_job **last, uint32_t n, const VkSubmitInfo *submits); // quest1_webcopy.c

//! Whether SteamVR's client library is who calls: `from`, the address the call returns to. Few places call, each is looked up once.
static bool from_vrclient(const void *from)
{
	static struct
	{
		const void *_Atomic from;
		_Atomic bool is;
	} seen[16];
	static _Atomic unsigned used;
	const unsigned n = atomic_load(&used);
	for (unsigned i = 0; i < n && i < 16; i++)
		if (atomic_load(&seen[i].from) == from)
			return atomic_load(&seen[i].is);
	Dl_info info = {0};
	const char *lib = dladdr(from, &info) && info.dli_fname ? info.dli_fname : "";
	const char *name = strrchr(lib, '/');
	const bool is = !strcmp(name ? name + 1 : lib, "vrclient.so");
	const unsigned at = n < 16 ? atomic_fetch_add(&used, 1) : 16;
	if (at < 16) {
		atomic_store(&seen[at].is, is);
		atomic_store(&seen[at].from, from);
	}
	return is;
}

//! An app's wait for its next picture's texture, without the frame it need not wait for (quest1_appring.h). Not vrlink's: its pictures'
//! way to vrcompositor is its own (quest1_modifier_copy.c).
static void app_ring_waits(struct submit_job *j, const void *from)
{
	if (j->nbatches != 1 || j->batches[0].nwaits != 1 || qdb_vrlink())
		return;
	struct batch *x = &j->batches[0];
	const bool lone = !x->info.commandBufferCount && !x->info.waitSemaphoreCount && !x->info.signalSemaphoreCount && !x->nsignals;
	if (lone && x->waits[0].sem->old && from_vrclient(from))
		qad_page(x->waits[0].sem);
	if (lone)
		x->waits[0].value = q1_app_ring_wait(x->waits[0].value, lone, x->waits[0].sem->old != NULL, from_vrclient(from));
}

//! vrclient's submission that signals its own semaphore, with work of its own: it fills a picture. (The signal is at a job's end: job_build.)
static void app_pictures(struct submit_job *j, const void *from)
{
	for (; j; j = j->next) {
		for (uint32_t b = 0; b < j->nbatches; b++)
			qor_cmds(j->batches[b].info.commandBufferCount, j->batches[b].info.pCommandBuffers);
		const struct batch *x = j->nbatches ? &j->batches[j->nbatches - 1] : NULL;
		if (x && x->nsignals && x->info.commandBufferCount && !x->signals[0].sem->old && from_vrclient(from) && !qdb_vrlink())
			qad_submitted(j->picture = x->signals[0].value);
	}
}

static VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit(VkQueue queue, uint32_t n, const VkSubmitInfo *submits, VkFence fence)
{
	struct device *d = device_of(queue);
	q1_rt_cap();
	ft("submit", (int64_t)(uint64_t)fence);
	// Publish the whole call in order, or none on allocation failure. Even a zero-batch call can carry a fence.
	struct submit_job *first = NULL, *last = NULL;
	uint32_t jobs = 0, at = 0;
	do {
		struct submit_job *j = job_build(queue, n - at, n ? submits + at : NULL);
		if (!j) {
			while (first) {
				struct submit_job *next = first->next;
				job_free(first);
				first = next;
			}
			return VK_ERROR_OUT_OF_HOST_MEMORY;
		}
		if (last)
			last->next = j;
		else
			first = j;
		last = j;
		jobs++;
		at += j->nbatches;
	} while (at < n);
	if (jobs == 1)
		app_ring_waits(first, __builtin_return_address(0));
	app_pictures(first, __builtin_return_address(0));
	last->app_fence = fence;
	jobs += qwc_submit(queue, &last, n, submits);
	su_submit(n, submits);
	qsp_submit(n, submits);
	uint32_t with = 0;
	const VkCommandBuffer extra = qmc_submit(n, submits, &with); // (after the pose's snapshots are settled)
	for (struct submit_job *j = extra ? first : NULL; j; j = j->next) {
		if (with < j->nbatches) { // (job_build left room for one more)
			struct batch *x = &j->batches[with];
			x->cmds[x->info.commandBufferCount++] = extra;
			break;
		}
		with -= j->nbatches;
	}
	pthread_mutex_lock(&d->mutex);
	if (d->tail)
		d->tail->next = first;
	else
		d->head = first;
	d->tail = last;
	d->inflight += jobs;
	pthread_cond_broadcast(&d->cond);
	pthread_mutex_unlock(&d->mutex);
	qrw_submitted(queue, n, submits); // vrcompositor's transfer ring taken round (quest1_ringwrap.c)
	return VK_SUCCESS;
}

static void drain(struct device *d)
{
	pthread_mutex_lock(&d->mutex);
	while (d->inflight > 0)
		pthread_cond_wait(&d->cond, &d->mutex);
	pthread_mutex_unlock(&d->mutex);
}

static VKAPI_ATTR VkResult VKAPI_CALL QueueWaitIdle(VkQueue queue)
{
	struct device *d = device_of(queue);
	drain(d);
	pthread_mutex_lock(&d->queue_mutex);
	VkResult r = d->QueueWaitIdle(queue);
	pthread_mutex_unlock(&d->queue_mutex);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL DeviceWaitIdle(VkDevice device)
{
	struct device *d = device_of(device);
	drain(d);
	return d->DeviceWaitIdle(device);
}
