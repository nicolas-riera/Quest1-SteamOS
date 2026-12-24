// quest1_compat_sync: fence waits in steps.
// Part of quest1_compat.c (included by it, in this order: one translation unit).

// --- fences ----------------------------------------------------------------------------------------------

// Whether the caller at ra is SteamVR's vrclient (its address range found once with dladdr).
static bool caller_is_vrclient(const void *ra)
{
	static _Atomic uintptr_t lo, hi;
	uintptr_t a = (uintptr_t)ra;
	if (lo && a >= atomic_load(&lo) && a < atomic_load(&hi))
		return true;
	Dl_info info;
	if (!dladdr(ra, &info) || !info.dli_fname || !strstr(info.dli_fname, "vrclient"))
		return false;
	if (!lo) {
		// the end of its code: the next object's start is not known, so the range grows with each new caller
		atomic_store(&hi, a + 1);
		atomic_store(&lo, (uintptr_t)info.dli_fbase);
	} else if (a >= atomic_load(&hi))
		atomic_store(&hi, a + 1);
	return true;
}

// Under d->mutex. The submit worker keeps the head here through the real vkQueueSubmit.
static bool fence_queued(struct device *d, VkFence fence)
{
	for (struct submit_job *j = d->head; j; j = j->next)
		if (j->app_fence == fence)
			return true;
	return false;
}

// Until no submission that signals s waits for the worker any more. A semaphore's sync file exists once the blob has taken
// the submission; before that vkGetSemaphoreFdKHR answers VK_ERROR_OUT_OF_HOST_MEMORY (read in the blob: no gsl object yet,
// 0x7c340). The app may ask as soon as its vkQueueSubmit returned, which here is earlier (2026-12-24, a Quest game's engine).
static void wait_signal_submitted(struct device *d, VkSemaphore s)
{
	pthread_mutex_lock(&d->mutex);
	for (;;) {
		bool queued = false;
		for (struct submit_job *j = d->head; j && !queued; j = j->next)
			for (uint32_t b = 0; b < j->nbatches && !queued; b++)
				for (uint32_t i = 0; i < j->batches[b].info.signalSemaphoreCount; i++)
					queued |= j->batches[b].signal_sems[i] == s;
		if (!queued)
			break;
		pthread_cond_wait(&d->cond, &d->mutex);
	}
	pthread_mutex_unlock(&d->mutex);
}

// The blob returns VK_TIMEOUT at once for a fence it hasn't seen. With an 8 ms timeline wait
// before submission, a 100 ms wait returned in 2 us and a long wait spun on the CPU for 6.7 ms
// (Quest 1, 2026-12-20). Wait for just the requested fences to leave the worker. VK_NOT_READY
// means the driver can now take the wait, with whatever is left of the original timeout.
static VkResult wait_for_submission(struct device *d, uint32_t n, const VkFence *fences, VkBool32 all, uint64_t deadline)
{
	VkResult r = VK_NOT_READY;
	pthread_mutex_lock(&d->mutex);
	while (d->head) {
		uint32_t queued = 0;
		for (uint32_t i = 0; i < n; i++)
			queued += fence_queued(d, fences[i]);
		if (!queued)
			break;
		bool mixed = !all && queued < n;
		if (mixed) {
			// A fence already on the GPU can satisfy wait-any without waking the worker.
			for (uint32_t i = 0; i < n; i++) {
				if (fence_queued(d, fences[i]))
					continue;
				r = d->GetFenceStatus(d->handle, fences[i]);
				if (r != VK_NOT_READY)
					goto out;
			}
		}
		uint64_t now = now_ns();
		if (now >= deadline) {
			r = VK_TIMEOUT;
			break;
		}
		uint64_t wake = mixed && deadline - now > 1000000ull ? now + 1000000ull : deadline;
		if (wake == UINT64_MAX) {
			pthread_cond_wait(&d->cond, &d->mutex);
		} else {
			struct timespec ts = {(time_t)(wake / 1000000000ull), (long)(wake % 1000000000ull)};
			pthread_cond_timedwait(&d->cond, &d->mutex, &ts);
		}
	}
out:
	pthread_mutex_unlock(&d->mutex);
	return r;
}

// Long timeouts (UINT64_MAX in particular) make the blob return VK_TIMEOUT at once: wait in steps.
//
// vrclient (CVRCompositorSharedTextures::EndCommandBuffer, SteamVR 2.19.3) waits 100 ms for the copy of an app's
// OpenGL overlay texture into the one it shares with vrcompositor, then logs "Timed out waiting for gpu!" and goes
// on as if the copy were done: the command buffer and the images are reused or freed while the GPU still runs it.
// Steam's processes run below vrcompositor on the GPU (quest1_compat_device.c), so 100 ms is often not enough: with
// Steam's browser process on ANGLE (2026-12-02, its VR pages' overlays) that gave GPU page faults in steamwebhelper,
// then in vrcompositor at the same address, and on 2026-11-16 a GPU hang. So vrclient's short waits wait until the
// work is done (5 s at most).
static VKAPI_ATTR VkResult VKAPI_CALL WaitForFences(VkDevice device, uint32_t n, const VkFence *fences, VkBool32 all,
                                                    uint64_t timeout)
{
	struct device *d = device_of(device);
	q1_rt_cap();
	const uint64_t step = 100000000ull; // 100 ms
	ft("waitfences", n ? (int64_t)(uint64_t)fences[0] : 0);
	bool client = timeout > 0 && timeout < 5000000000ull && caller_is_vrclient(__builtin_return_address(0));
	VkResult r;
	if (!client && timeout <= step && n == 1 && qd_event_wait_pending(d, fences[0], timeout, &r)) {
		ft("waited", r);
		return r;
	}
	uint64_t t0 = now_ns(), asked = timeout;
	if (client)
		timeout = 5000000000ull;
	uint64_t deadline = timeout >= UINT64_MAX - t0 ? UINT64_MAX : t0 + timeout;
	r = wait_for_submission(d, n, fences, all, deadline);
	if (r == VK_NOT_READY) {
		do {
			uint64_t now = now_ns();
			uint64_t left = now < deadline ? deadline - now : 0;
			r = d->WaitForFences(device, n, fences, all, left < step ? left : step);
		} while (r == VK_TIMEOUT && timeout > step && now_ns() < deadline);
	}
	if (client) {
		uint64_t took = now_ns() - t0;
		static _Atomic unsigned longer;
		if (took > asked && atomic_fetch_add(&longer, 1) < 20)
			LOG("vrclient's fence wait of %llu ms took %llu ms: waited for the GPU to finish (%d)\n",
			    (unsigned long long)(asked / 1000000), (unsigned long long)(took / 1000000), r);
	}
	ft("waited", r);
	return r;
}
