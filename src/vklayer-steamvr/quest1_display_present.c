// quest1_display_present: acquire and present on the display swapchains.
// Part of quest1_display.c (included by it, in this order: one translation unit).

static void qmc_reserved(int idx); // quest1_compose.c
static void qbd_reserved(int idx); // quest1_backdrop.c
static void qrv_reserved(int idx); // quest1_roomview.c

static VkResult qd_acquire(struct qd_swapchain *sc, uint64_t timeout, VkSemaphore semaphore, VkFence fence,
                           uint32_t *index)
{
	qd_trace("acquire");
	struct timespec deadline;
	clock_gettime(CLOCK_MONOTONIC, &deadline);
	if (timeout != UINT64_MAX) {
		uint64_t ns = deadline.tv_nsec + timeout % 1000000000ull;
		deadline.tv_sec += timeout / 1000000000ull + ns / 1000000000ull;
		deadline.tv_nsec = ns % 1000000000ull;
	}
	uint64_t t0 = now_ns();
	pthread_mutex_lock(&sc->mutex);
	int found = -1;
	if (sc->reserved1) { // scene mode rendered into this image's buffers before the acquire (qs_reserve)
		uint32_t r = sc->reserved1 - 1;
		sc->reserved1 = 0;
		if (!sc->app_owned[r] && !sc->driver_owned[r])
			found = (int)r;
	}
	const bool reserved = found >= 0;
	for (; found < 0;) {
		for (uint32_t k = 0; k < sc->count && found < 0; k++) {
			uint32_t i = (sc->next + k) % sc->count;
			if (!sc->app_owned[i] && !sc->driver_owned[i])
				found = (int)i;
		}
		if (found >= 0 || timeout == 0)
			break;
		int e = timeout == UINT64_MAX ? pthread_cond_wait(&sc->cond, &sc->mutex)
		                              : pthread_cond_clockwait(&sc->cond, &sc->mutex, CLOCK_MONOTONIC, &deadline);
		if (e == ETIMEDOUT)
			break;
	}
	if (found < 0) {
		pthread_mutex_unlock(&sc->mutex);
		return timeout == 0 ? VK_NOT_READY : VK_TIMEOUT;
	}
	sc->app_owned[found] = true;
	sc->frame_tick[found] = atomic_load(&qd_frame_tick);
	if (!reserved) {
		// A frame no eye pass rendered into (qs_reserve resets these there): no head-locked overlays drawn apart, no
		// picture for Monado to composite. Kept from the image's last frame, Monado drew them again: 2026-12-04, with
		// the stream and the dashboard closed (vrcompositor then has no eye pass), it composited a stale picture
		// under each frame, unseen but 1.6 ms of its GPU a frame (quest1_compose.c).
		sc->hud_of[found] = 0;
		qmc_reserved((int)found);
		qbd_reserved((int)found);
		qpg_reserved((int)found);
		qk_reserved((int)found);
		qrv_reserved((int)found);
	}
	sc->next = (found + 1) % sc->count;
	qd_stats.acquire += now_ns() - t0;
	pthread_mutex_unlock(&sc->mutex);
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: acquire %d\n", found);
	ft("acquire", found);

	// the transition to PRESENT_SRC doubles as the acquire signal operation
	VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
	si.commandBufferCount = 1;
	si.pCommandBuffers = &sc->to_app[found];
	si.signalSemaphoreCount = semaphore != VK_NULL_HANDLE;
	si.pSignalSemaphores = &semaphore;
	VkResult r = QueueSubmit(sc->queue, 1, &si, fence);
	*index = (uint32_t)found;
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL qd_AcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain,
                                                           uint64_t timeout, VkSemaphore semaphore, VkFence fence,
                                                           uint32_t *index)
{
	struct qd_swapchain *sc = qd_swapchain_of(swapchain);
	if (!sc) {
		struct device *d = device_of(device);
		return ((PFN_vkAcquireNextImageKHR)d->gdpa(device, "vkAcquireNextImageKHR"))(device, swapchain, timeout,
		                                                                            semaphore, fence, index);
	}
	return qd_acquire(sc, timeout, semaphore, fence, index);
}

static VKAPI_ATTR VkResult VKAPI_CALL qd_AcquireNextImage2KHR(VkDevice device, const VkAcquireNextImageInfoKHR *info,
                                                            uint32_t *index)
{
	struct qd_swapchain *sc = qd_swapchain_of(info->swapchain);
	if (!sc) {
		struct device *d = device_of(device);
		return ((PFN_vkAcquireNextImage2KHR)d->gdpa(device, "vkAcquireNextImage2KHR"))(device, info, index);
	}
	return qd_acquire(sc, info->timeout, info->semaphore, info->fence, index);
}

//! VkPresentIdKHR of swapchain s in this present, 0 without one
static uint64_t qd_present_id(const VkPresentInfoKHR *pi, uint32_t s)
{
	for (const VkBaseInStructure *b = pi->pNext; b; b = b->pNext)
		if (b->sType == VK_STRUCTURE_TYPE_PRESENT_ID_KHR) {
			const VkPresentIdKHR *p = (const VkPresentIdKHR *)b;
			return p->pPresentIds && s < p->swapchainCount ? p->pPresentIds[s] : 0;
		}
	return 0;
}

//! Call with sc->mutex held.
static void qd_record_present_id(struct qd_swapchain *sc, uint64_t frame, uint64_t id)
{
	sc->present_ids[frame % 64].frame = frame;
	sc->present_ids[frame % 64].id = id;
}

//! Frame period of vrcompositor while the headset is not worn. 8 refresh periods (9 frames a second, as Monado's
//! MDP_IDLE_PERIOD_NS) still cost ~19 % of a core in vrcompositor and the driver's display threads (2026-12-05, with
//! the panels off and the dashboard up), for frames nobody sees (with the panels off the layer commits none).
#define QD_IDLE_PERIOD_NS 500000000ull
//! How often a held frame looks whether the headset was put on: Monado removes /tmp/quest1-panels-off before it powers
//! the panels, and the frame then goes at once, so the first picture is as fresh as with 9 frames a second.
#define QD_IDLE_CHECK_NS 50000000ull

//! The textures that clients gave back meanwhile: their turn is between two pictures, on this thread (src/texhold, issue #292).
static void qd_textures_turn(void)
{
	static void (*turn)(void);
	static bool looked;
	if (!looked) {
		turn = (void (*)(void))dlsym(RTLD_DEFAULT, "quest1_texhold_turn");
		looked = true;
	}
	if (turn)
		turn();
}

static VKAPI_ATTR VkResult VKAPI_CALL qd_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pi)
{
	qd_textures_turn();
	qd_trace("present");
	ft("present", 0);
	const uint64_t mode = q1_present_mode(pi->pNext);
	if (mode)
		atomic_store(&qd_want_hz, q1_modes_hz(&qd_modes, mode - (uint64_t)QD_MODE));
	VkResult result = VK_SUCCESS;
	bool waited = false;
	for (uint32_t s = 0; s < pi->swapchainCount; s++) {
		struct qd_swapchain *sc = qd_swapchain_of(pi->pSwapchains[s]);
		VkResult r;
		if (!sc) {
			struct device *d = device_of(queue);
			VkPresentInfoKHR one = *pi;
			one.swapchainCount = 1;
			one.pSwapchains = &pi->pSwapchains[s];
			one.pImageIndices = &pi->pImageIndices[s];
			one.pResults = NULL;
			if (waited)
				one.waitSemaphoreCount = 0;
			r = ((PFN_vkQueuePresentKHR)d->gdpa(d->handle, "vkQueuePresentKHR"))(queue, &one);
		} else {
			uint32_t idx = pi->pImageIndices[s];
			// The headset is not worn (Monado made /tmp/quest1-panels-off: the panels are off, no frame is shown):
			// vrcompositor is held here to 2 frames a second instead of rendering 72 a second for nobody (half a
			// core and the GPU's work, measured 2026-11-10; 9 a second until 2026-12-05, QD_IDLE_PERIOD_NS).
			// Not while Steam Link VR streams (2026-11-29): vrlink and the PC then followed ~9 fps and had to catch up
			// when the headset was put on; Monado acknowledges 72 frames a second then too (qs_stream_flag).
			static uint64_t idle_last; // one presenting thread
			if (access("/tmp/quest1-panels-off", F_OK) == 0 && !qs_streaming()) {
				for (uint64_t n = now_ns(); n - idle_last < QD_IDLE_PERIOD_NS; n = now_ns()) {
					uint64_t left = QD_IDLE_PERIOD_NS - (n - idle_last);
					usleep((useconds_t)((left < QD_IDLE_CHECK_NS ? left : QD_IDLE_CHECK_NS) / 1000));
					if (access("/tmp/quest1-panels-off", F_OK) != 0 || qs_streaming())
						break;
				}
				idle_last = now_ns();
			}
			uint64_t t_entry = now_ns(), t_gpu;
			// wait for rendering, hand the image over in TRANSFER_SRC, then tell the driver
			VkPipelineStageFlags stages[16];
			for (uint32_t i = 0; i < pi->waitSemaphoreCount && i < 16; i++)
				stages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
			VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
			si.waitSemaphoreCount = waited ? 0 : pi->waitSemaphoreCount;
			si.pWaitSemaphores = pi->pWaitSemaphores;
			si.pWaitDstStageMask = stages;
			si.commandBufferCount = 1;
			si.pCommandBuffers = &sc->to_driver[idx];
			if (!sc->sync_present) {
				// async: the completer thread hands the image over once rendered; meanwhile the
				// driver publishes the next frame's pose now, so vrcompositor starts it at once
				r = QueueSubmit(queue, 1, &si, sc->fences[idx]);
				pthread_mutex_lock(&sc->mutex);
				uint64_t frame = ++sc->frame;
				qd_record_present_id(sc, frame, qd_present_id(pi, s));
				if (r == VK_SUCCESS && sc->sock >= 0) {
					struct qd_msg m = {QD_POSE};
					m.index = idx;
					m.frame = frame;
					if (send(sc->sock, &m, sizeof(m), MSG_NOSIGNAL) == sizeof(m)) {
						struct timespec dl;
						clock_gettime(CLOCK_MONOTONIC, &dl);
						dl.tv_nsec += QD_POSE_WAIT_NS;
						if (dl.tv_nsec >= 1000000000) {
							dl.tv_sec++;
							dl.tv_nsec -= 1000000000;
						}
						while (sc->posed_frame < frame && sc->sock >= 0 &&
						       pthread_cond_clockwait(&sc->cond, &sc->mutex, CLOCK_MONOTONIC, &dl) != ETIMEDOUT)
							;
						if (sc->posed_frame < frame)
							qd_stats.pose_timeouts++;
					}
				}
				if (r == VK_SUCCESS) {
					sc->pend[sc->pend_tail % 8].index = idx;
					sc->pend[sc->pend_tail % 8].frame = frame;
					sc->pend[sc->pend_tail % 8].t_present = t_entry;
					sc->pend_tail++;
				} else {
					sc->app_owned[idx] = false;
				}
				pthread_cond_broadcast(&sc->cond);
				pthread_mutex_unlock(&sc->mutex);
				qd_stats_present(t_entry, t_entry, now_ns());
				waited = true;
				if (pi->pResults)
					pi->pResults[s] = r;
				if (r != VK_SUCCESS && result == VK_SUCCESS)
					result = r;
				continue;
			}
			r = QueueSubmit(queue, 1, &si, sc->fence);
			if (r == VK_SUCCESS) {
				wait_fence(sc->d, sc->device, sc->fence);
				sc->d->ResetFences(sc->device, 1, &sc->fence);
			}
			t_gpu = now_ns();
			pthread_mutex_lock(&sc->mutex);
			sc->app_owned[idx] = false;
			qd_record_present_id(sc, sc->frame + 1, qd_present_id(pi, s));
			if (sc->sock >= 0) {
				struct qd_msg m = {QD_PRESENT};
				m.index = idx;
				m.frame = ++sc->frame;
				m.vblank_ns = sc->frame_tick[idx];
				if (send(sc->sock, &m, sizeof(m), MSG_NOSIGNAL) == sizeof(m)) {
					sc->driver_owned[idx] = true;
					// the driver publishes the pose of the next frame, which vrcompositor
					// must only read once we return: wait for it (bounded)
					struct timespec dl;
					clock_gettime(CLOCK_MONOTONIC, &dl);
					dl.tv_nsec += QD_POSE_WAIT_NS;
					if (dl.tv_nsec >= 1000000000) {
						dl.tv_sec++;
						dl.tv_nsec -= 1000000000;
					}
					while (sc->posed_frame < m.frame && sc->sock >= 0 &&
					       pthread_cond_clockwait(&sc->cond, &sc->mutex, CLOCK_MONOTONIC, &dl) != ETIMEDOUT)
						;
				}
			}
			pthread_cond_broadcast(&sc->cond);
			pthread_mutex_unlock(&sc->mutex);
			qd_stats_present(t_entry, t_gpu, now_ns());
			ft("presented", (int64_t)(t_gpu - t_entry));
		}
		waited = true;
		if (pi->pResults)
			pi->pResults[s] = r;
		if (r != VK_SUCCESS && result == VK_SUCCESS)
			result = r;
	}
	return result;
}
