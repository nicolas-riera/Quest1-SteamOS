// quest1_live: Steam Link VR's pictures to Monado as they come, whatever vrcompositor's frame rate is (2026-12-24).
// Part of quest1_compose.c (included at its end: one translation unit with quest1_compat.c).
//
// A picture of vrlink's went to Monado inside of a frame of vrcompositor's: copied by its commands, sent with it. So with the dashboard over the room
// view at 104 Hz, 10.6 ms of GPU for a period of 9.6, the stream fell to 75 pictures a second with vrcompositor, though Monado and the copy had time
// for 104. A game's picture must not stop because a menu is heavy.
//
// Now a thread of the layer's takes each picture as vrlink submits it (quest1_views.h: its buffer, head pose and views), copies it on a queue of its
// own, and gives it to Monado by itself (Q1D_PICTURE). vrcompositor's frames only say that a stream goes under them, and where they are in the
// world (quest1_picture.h); Monado puts the newest picture under the newest frame at each tick.
//
// What it needs is learnt from vrcompositor's frames, by the old way that goes on until then (quest1_compose.c): the picture's projection, where each
// eye sits in the head, the key colour, the play area's walls. Anything not as expected, and the frames carry their pictures as before.

#define QL_OLD_NS 1000000000ull //!< no frame of a stream's composited for so long: the pictures are not wanted

struct ql_walls
{
	struct q1w_list l; //!< (ns 0: none)
	float way[16];     //!< from their room to the pictures'
};

static struct
{
	pthread_mutex_t use;  //!< held while the GPU reads a picture of vrlink's or the walls' meshes: who destroys one waits for it
	pthread_mutex_t lock; //!< the rest, for a moment only
	bool started, gone;   //!< gone: the device was destroyed
	struct device *d;
	VkQueue queue;
	VkCommandPool pool;
	VkCommandBuffer cb;
	VkFence fence;
	VkSemaphore done;         //!< the copy's, given to Monado as a sync file, or none: Monado gets the picture when it is done
	VkQueryPool times;        //!< the GPU's clock before the copy, after it and after the walls, or none
	_Atomic uint64_t asked_ns; //!< the last frame of vrcompositor's that shows a stream
	_Atomic bool on;           //!< Monado has a picture of ours on this connection: frames say `live`
	struct
	{
		bool known;
		int view; //!< which of the two views of the atlas (q1_views) this half shows
		float proj[16], off[3], more[2]; //!< more: vrcompositor's half size of the view, over the view's own
	} eye[2];
	struct ql_walls walls;            //!< the last frame's
	bool walls_none;                  //!< ... and a newer frame had none
	struct ql_walls drawn;            //!< those the thread draws, or drew last; written under both locks, read by the thread with `use` alone
	_Atomic uint64_t walls_ns;        //!< when the newest picture got them, 0: it has none
	_Atomic uint32_t baked;           //!< the key colour taken out of the newest picture
	// of the last minute, the thread's own
	unsigned pictures, passed, unknown, waited;
	uint64_t age, gpu, most, log_ns;
	uint64_t t_copy, t_walls; //!< the GPU's ticks at them
	float gpu_ms;             //!< the GPU at a picture and its walls, averaged
	float lead_ms;            //!< how long before Monado's tick a picture is submitted, lately (quest1_ctrls_draw.c)
} ql = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER};

static bool ql_live(void) { return atomic_load(&ql.on); }

//! vrlink goes by the panels' vsync while its pictures go by themselves, else by vrcompositor's frames (quest1_views.h).
static void ql_tell(bool live)
{
	struct q1_poses *p = (struct q1_poses *)qsp_poses(); // (mapped to be written: qsp_copied)
	if (p)
		__atomic_store_n(&p->live, live, __ATOMIC_RELEASE);
}

//! Call with qmc.lock held (or before anything runs): pictures go with the frames again.
static void ql_off_locked(void)
{
	atomic_store(&ql.on, false);
	ql_tell(false);
	atomic_store(&ql.walls_ns, 0);
}

//! Whether the newest picture has the play area's walls
static bool ql_walls_shown(void)
{
	const uint64_t since = atomic_load(&ql.walls_ns); // (read before the clock: ns_since)
	return q1w_carried(since, now_ns());
}

//! Whether the newest picture still has the PC's key colour in it, which the walls' lines would be taken for
static bool ql_keyed(void) { return qcp_stream_keyed() && !atomic_load(&ql.baked); }

//! Fence thread: Monado reads stream buffer i no more.
static void ql_released(uint32_t i)
{
	pthread_mutex_lock(&qmc.lock);
	if (i < Q1D_LINK_BUFS)
		qmc.lent &= ~(1u << i);
	pthread_mutex_unlock(&qmc.lock);
}

//! An image of vrlink's goes: not while the GPU reads it here
static void ql_image_gone(void)
{
	if (!ql.started)
		return;
	pthread_mutex_lock(&ql.use);
	pthread_mutex_unlock(&ql.use);
}

//! Buffer b is written again or goes: nothing is drawn from it any more
static void ql_buffer_gone(VkBuffer b)
{
	if (!ql.started)
		return;
	bool wait = false;
	pthread_mutex_lock(&ql.lock);
	if (ql.walls.l.ns && q1w_reads(&ql.walls.l, (uint64_t)b)) {
		ql.walls.l.ns = 0;
		wait = true; // (the thread may have taken them just before)
	}
	wait = wait || (ql.drawn.l.ns && q1w_reads(&ql.drawn.l, (uint64_t)b)); // (a newer frame's may have come since it took its own)
	pthread_mutex_unlock(&ql.lock);
	if (wait)
		ql_image_gone();
}

//! The walls of a frame that shows a stream, for the pictures from now on (NULL: it has none)
static void ql_keep_walls(const struct q1w_list *l)
{
	float way[16];
	const bool have = l && qw_way(way);
	pthread_mutex_lock(&ql.lock);
	if (have) {
		ql.walls.l = *l;
		ql.walls.l.ns = now_ns();
		memcpy(ql.walls.way, way, sizeof(way));
	}
	ql.walls_none = !have;
	pthread_mutex_unlock(&ql.lock);
}

//! vrcompositor's frames composited by Monado: what the pictures need, from the uniforms of half h's draw (qmc_half_params, which made `half`).
static void ql_learn(int h, const float proj[16], const float view[16], const struct q1d_stream_half *half, const struct q1_views *v, bool have_views)
{
	if (!have_views || half->inside[2] <= 0 || half->inside[3] <= 0)
		return;
	int at = -1;
	for (int e = 0; e < 2; e++) {
		const float *w = v->wide[e], *u = half->uv;
		if (fabsf(w[0] - u[0]) + fabsf(w[1] - u[1]) + fabsf(w[2] - u[2]) + fabsf(w[3] - u[3]) < 4e-3f)
			at = e;
	}
	if (at < 0)
		return;
	const struct q1_poses *p = qsp_poses();
	const uint32_t n = p ? __atomic_load_n(&p->n, __ATOMIC_ACQUIRE) : 0;
	float off[3], head[12];
	bool found = false;
	for (uint32_t k = 0; k < Q1_POSES - 1 && !found; k++) {
		uint64_t t;
		int32_t f;
		found = qsp_pose_entry(p, n, k, &t, &f, head) && q1p_eye_of(view, head, off);
	}
	if (!found)
		return;
	const float *w = v->wide[at];
	pthread_mutex_lock(&ql.lock);
	const bool first = !ql.eye[h].known;
	ql.eye[h].known = true;
	ql.eye[h].view = at;
	memcpy(ql.eye[h].proj, proj, sizeof(ql.eye[h].proj));
	memcpy(ql.eye[h].off, off, sizeof(off));
	ql.eye[h].more[0] = half->inside[2] - (w[2] - w[0]) * 0.5f;
	ql.eye[h].more[1] = half->inside[3] - (w[3] - w[1]) * 0.5f;
	pthread_mutex_unlock(&ql.lock);
	if (first)
		LOG("stream: half %d shows view %d, its eye %.1f %.1f %.1f mm from the head's middle\n", h, at, off[0] * 1e3f, off[1] * 1e3f, off[2] * 1e3f);
}

//! Where the picture with this head pose and these views lies, of half h. False: not known yet.
static bool ql_place(int h, const float head[12], const struct q1_views *v, const float tile[2][4], struct q1d_stream_half *out, struct q1w_pic *pic)
{
	pthread_mutex_lock(&ql.lock);
	const typeof(ql.eye[0]) e = ql.eye[h];
	pthread_mutex_unlock(&ql.lock);
	if (!e.known)
		return false;
	const float *w = v->wide[e.view];
	memset(out, 0, sizeof(*out));
	memset(pic, 0, sizeof(*pic));
	q1p_view(head, e.off, pic->view);
	memcpy(pic->proj, e.proj, sizeof(pic->proj));
	memcpy(pic->uv, w, sizeof(pic->uv));
	pic->have = true;
	q1p_clip(pic->view, pic->proj, out->clip);
	memcpy(out->uv, w, sizeof(out->uv));
	out->inside[0] = (w[0] + w[2]) * 0.5f;
	out->inside[1] = (w[1] + w[3]) * 0.5f;
	out->inside[2] = (w[2] - w[0]) * 0.5f + e.more[0];
	out->inside[3] = (w[3] - w[1]) * 0.5f + e.more[1];
	if (tile) {
		memcpy(out->place, v->inset[e.view], sizeof(out->place));
		memcpy(out->tile, tile[out->inside[1] < 0.5f ? 0 : 1], sizeof(out->tile));
	}
	return true;
}

//! The queue and what is recorded with, once. False: the pictures go with the frames.
static bool ql_init(void)
{
	if (ql.cb)
		return true;
	struct device *d = ql.d;
	const VkDevice device = d->handle;
	const VkCommandPoolCreateInfo cp = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, d->q0_family};
	const VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	((PFN_vkGetDeviceQueue)d->gdpa(device, "vkGetDeviceQueue"))(device, d->q0_family, 1, &ql.queue);
	VkResult r = ((PFN_vkCreateCommandPool)d->gdpa(device, "vkCreateCommandPool"))(device, &cp, NULL, &ql.pool);
	if (r == VK_SUCCESS)
		r = d->CreateFence(device, &fc, NULL, &ql.fence);
	VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, ql.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	if (r == VK_SUCCESS)
		r = d->AllocateCommandBuffers(device, &ca, &ql.cb);
	const VkExportSemaphoreCreateInfo ex = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, NULL, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
	const VkSemaphoreCreateInfo se = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &ex, 0};
	if (!d->GetSemaphoreFdKHR || d->CreateSemaphore(device, &se, NULL, &ql.done) != VK_SUCCESS)
		ql.done = VK_NULL_HANDLE;
	const VkQueryPoolCreateInfo qc = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_TIMESTAMP, 3, 0};
	if (((PFN_vkCreateQueryPool)d->gdpa(device, "vkCreateQueryPool"))(device, &qc, NULL, &ql.times) != VK_SUCCESS)
		ql.times = VK_NULL_HANDLE;
	LOG("stream: its pictures on a queue of their own: %d\n", r);
	return r == VK_SUCCESS && ql.queue;
}

//! How long until Monado's next tick, ns; 0 when it is not known
static uint64_t ql_to_tick(uint64_t now)
{
	int64_t vs, per;
	if (!qd_real_vsync(&vs, &per))
		return 0;
	const int64_t left = (vs - qd_tick_lead() - (int64_t)now) % per;
	return (uint64_t)(left < 0 ? left + per : left);
}

//! Picture m, in buffer s, to Monado; fd: its copy's sync file (closed here), -1: it is done. False: Monado is gone.
static bool ql_send(struct qd_swapchain *sc, int s, struct q1d_msg *m, uint32_t baked, bool walls, int fd)
{
	m->type = Q1D_PICTURE;
	m->index = (uint32_t)s;
	m->stream.baked = baked;
	union
	{
		struct cmsghdr h;
		char b[CMSG_SPACE(sizeof(int))];
	} c = {{0}};
	struct iovec io = {m, sizeof(*m)};
	struct msghdr mh = {.msg_iov = &io, .msg_iovlen = 1};
	if (fd >= 0) {
		mh.msg_control = &c;
		mh.msg_controllen = sizeof(c);
		c.h = (struct cmsghdr){.cmsg_len = CMSG_LEN(sizeof(int)), .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS};
		memcpy(CMSG_DATA(&c.h), &fd, sizeof(fd));
	}
	pthread_mutex_lock(&sc->mutex);
	pthread_mutex_lock(&qmc.lock);
	const bool sent = sc->mon_sock >= 0 && qmc_send_locked(sc) && sendmsg(sc->mon_sock, &mh, MSG_NOSIGNAL) == (ssize_t)sizeof(*m);
	if (sent) {
		qmc.b[s].baked = baked;
		qmc.newest = s;
		qmc.pictured = true;
		atomic_store(&ql.walls_ns, walls ? now_ns() : 0);
		atomic_store(&ql.baked, baked);
		if (!atomic_load(&ql.on)) {
			LOG("stream: its pictures go to Monado by themselves from here on (%ux%u%s)\n", qmc.w, qmc.h, fd >= 0 ? ", ahead of their copy" : "");
			qmc.latest = -1; // (its buffer is free once no frame shows it)
		}
		atomic_store(&ql.on, true);
		ql_tell(true);
	}
	pthread_mutex_unlock(&qmc.lock);
	pthread_mutex_unlock(&sc->mutex);
	if (fd >= 0)
		close(fd);
	return sent;
}

//! The picture of vrlink's submit `n` (its last one) copied and given to Monado. False: not this one.
static bool ql_picture(const struct q1_poses *p, uint32_t n)
{
	uint64_t at;
	int32_t frame;
	float head[12], tiles[2][4];
	struct q1_views v;
	if (!qsp_pose_entry(p, n, 0, &at, &frame, head) || !qsp_views_entry(n, 0, &v))
		return true; // (a newer one is being written)
	const VkImage image = qsp_image_of(frame);
	const int k = image ? qcp_find(image) : -1;
	if (k < 0)
		return false;
	pthread_mutex_lock(&qcs.lock);
	const struct qnv_copy c = qcp[k];
	pthread_mutex_unlock(&qcs.lock);
	if (c.nv12 != image || c.fb || !c.set)
		return false; // (the insets blended in: SteamVR 2.17's way)
	if (qcp_hold(image))
		return true;
	const bool insets = v.eyes == 2 && qcp_inset_views(&v, tiles);
	struct q1d_msg m;
	memset(&m, 0, sizeof(m));
	struct q1w_pic pic[2];
	for (int h = 0; h < 2; h++)
		if (!ql_place(h, head, &v, insets ? tiles : NULL, &m.stream.half[h], &pic[h]))
			return false;
	pthread_mutex_lock(&qs_twin_lock);
	struct qd_swapchain *sc = qs_direct_scs[0];
	pthread_mutex_unlock(&qs_twin_lock);
	if (!sc || sc->mon_sock < 0)
		return false;
	// a buffer that Monado does not read
	pthread_mutex_lock(&qmc.lock);
	int s = -1;
	if (qmc.n && (qmc.w != c.w || qmc.h != c.h)) {
		// The PC changed the stream's size: with vrcompositor's frames until the old buffers go (qmc_want_size, told the new size here, no longer
		// asks for them). Taken for "Monado has them all", the last picture stayed for as long as the stream went on.
		pthread_mutex_unlock(&qmc.lock);
		atomic_store(&qcp_frame_w, c.w);
		atomic_store(&qcp_frame_h, c.h);
		return false;
	}
	if (!qmc.failed) {
		s = qmc_free_locked();
		if (s < 0 && qmc_make_locked(sc, c.w, c.h))
			s = (int)qmc.n - 1;
	}
	if (s >= 0) {
		qmc.lent |= 1u << s; // (from here on: the copy goes into it)
		qmc.blank = false;
		qmc.want_ns = now_ns();
	}
	struct qwd_over over = {.fb = s >= 0 ? qmc.b[s].srgb_fb : VK_NULL_HANDLE};
	const VkFramebuffer fb = s >= 0 ? qmc.b[s].fb : VK_NULL_HANDLE;
	const bool srgb = qmc.key[3] > 0;
	pthread_mutex_unlock(&qmc.lock);
	if (s < 0) {
		ql.waited++;
		return ql_live(); // (Monado has them all for once: the next picture)
	}
	struct device *d = ql.d;
	static PFN_vkEndCommandBuffer cb_end;
	static PFN_vkCmdWriteTimestamp stamp;
	static PFN_vkCmdResetQueryPool reset;
	if (!cb_end) {
		stamp = (PFN_vkCmdWriteTimestamp)d->gdpa(d->handle, "vkCmdWriteTimestamp");
		reset = (PFN_vkCmdResetQueryPool)d->gdpa(d->handle, "vkCmdResetQueryPool");
		cb_end = (PFN_vkEndCommandBuffer)d->gdpa(d->handle, "vkEndCommandBuffer");
	}
	const VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
	d->BeginCommandBuffer(ql.cb, &bi);
	if (ql.times) {
		reset(ql.cb, ql.times, 0, 3);
		stamp(ql.cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, ql.times, 0);
	}
	const uint32_t baked = qcp_draw_picture(ql.cb, &c, fb, true, true);
	if (ql.times)
		stamp(ql.cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, ql.times, 1);
	// the walls of vrcompositor's last frame, where they lie in this picture
	const struct ql_walls *const walls = &ql.drawn;
	bool drawn = false;
	if (over.fb && qwd.ok && srgb && (baked || !qcp_stream_keyed())) {
		pthread_mutex_lock(&ql.lock);
		const bool have = q1w_known(ql.walls.l.ns, ql.walls_none, now_ns());
		if (have)
			ql.drawn = ql.walls;
		pthread_mutex_unlock(&ql.lock);
		drawn = have;
		for (int h = 0; h < 2 && drawn; h++) {
			const struct q1d_stream_half *sh = &m.stream.half[h];
			const uint32_t parts = q1w_link_parts(&over.part[over.n], h, sh->uv, sh->place, sh->tile, c.w, c.h);
			drawn = parts > 0;
			for (uint32_t i = over.n; i < over.n + parts && drawn && walls->l.n[h]; i++)
				drawn = q1w_view_from(&over.part[i], &pic[h], walls->way, walls->l.px[h]);
			over.n += parts;
		}
		over.l = &walls->l;
		if (drawn)
			qwd_record(d, ql.cb, &over);
	}
	if (ql.times)
		stamp(ql.cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, ql.times, 2);
	cb_end(ql.cb);
	const VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &ql.cb, ql.done != VK_NULL_HANDLE, &ql.done};
	const uint64_t t0 = now_ns();
	const float lead_ms = (float)ql_to_tick(t0) * 1e-6f;
	if (lead_ms < 4.0f) // (else it is one that comes after a tick)
		ql.lead_ms += (lead_ms - ql.lead_ms) / 16;
	pthread_mutex_lock(&d->queue_mutex); // (the queue is this thread's; vkDeviceWaitIdle is about all of them)
	VkResult r = d->QueueSubmit(ql.queue, 1, &si, ql.fence);
	pthread_mutex_unlock(&d->queue_mutex);
	// Monado has it at once, with the copy's sync file: its warp comes right behind the copy on the same ring of the GPU, whichever of the two is
	// later than meant. Told when the copy was done, it often got the picture just after its tick, and showed it a period later.
	int fd = -1;
	const VkSemaphoreGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, NULL, ql.done, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
	const bool ahead = r == VK_SUCCESS && ql.done && d->GetSemaphoreFdKHR(d->handle, &gi, &fd) == VK_SUCCESS;
	if (r == VK_SUCCESS && !ahead)
		ql.done = VK_NULL_HANDLE; // (its signal is not taken: it cannot be given again)
	bool sent = ahead && ql_send(sc, s, &m, baked, drawn, fd);
	uint64_t t1 = now_ns(), work = t0 - at; // work: how long all of it takes but the GPU's other work before it
	if (r == VK_SUCCESS) {
		do { // (however long: it reads vrlink's buffer and writes ours)
			r = d->WaitForFences(d->handle, 1, &ql.fence, VK_TRUE, 1000000000ull);
		} while (r == VK_TIMEOUT);
		d->ResetFences(d->handle, 1, &ql.fence);
		uint64_t t[3];
		if (ql.times && d->GetQueryPoolResults(d->handle, ql.times, 0, 3, sizeof(t), t, sizeof(t[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
			ql.t_copy += t[1] - t[0];
			ql.t_walls += t[2] - t[1];
			ql.gpu_ms += ((float)(t[2] - t[0]) * 52.0833e-6f - ql.gpu_ms) / 16;
			work += (uint64_t)((double)(t[2] - t[0]) * 52.0833) + 500000; // (the GPU's start, and this thread's when it is done)
		}
	}
	const uint64_t t2 = now_ns();
	pthread_mutex_lock(&ql.lock);
	ql.drawn.l.ns = 0; // (the GPU is done with them)
	pthread_mutex_unlock(&ql.lock);
	if (r == VK_SUCCESS && !ahead) {
		sent = ql_send(sc, s, &m, baked, drawn, -1);
		t1 = t2;
		work += 1400000; // (it has to be done well before the tick then)
	} else if (r != VK_SUCCESS) {
		static int logged;
		if (logged++ < 4)
			LOG("stream: a picture's copy failed (%d)\n", r);
	}
	if (!sent) {
		ql_released((uint32_t)s);
		return false;
	}
	atomic_store(&qcp_frame_w, c.w);
	atomic_store(&qcp_frame_h, c.h);
	atomic_store(&qs_stream_ns, t1); // (still streaming)
	// vrlink takes its next ones by this: how long before the tick that shows it the picture was submitted (quest1_late_start.h)
	const uint64_t age = t1 - at;
	__atomic_store_n(&((struct q1_poses *)p)->made_us, (uint32_t)(work / 1000), __ATOMIC_RELAXED);
	qsp_copied(p, age + ql_to_tick(t1));
	ql.pictures++;
	ql.age += age;
	ql.gpu += t2 - t0;
	ql.most = t2 - t0 > ql.most ? t2 - t0 : ql.most;
	return true;
}

static void *ql_thread(void *arg)
{
	(void)arg;
	pthread_setname_np(pthread_self(), "q1 stream");
	// (by the kernel's own call: the thread is made by vrcompositor's real-time one, whose priority a child does not get but glibc says it has, so
	// q1_realtime left it a normal thread: 734 ms for one copy, behind everything else. 2026-12-24)
	const struct sched_param sp = {.sched_priority = Q1_RT_MAX + 1};
	const long e = syscall(SYS_sched_setscheduler, 0, SCHED_RR, &sp);
	LOG("stream: its pictures' thread: SCHED_RR %d: %s\n", sp.sched_priority, e ? strerror(errno) : "ok");
	uint32_t done = 0;
	uint64_t failed = 0;
	for (;;) {
		const struct q1_poses *p = qsp_poses();
		const uint64_t now = now_ns();
		if (!p || ns_since(&ql.asked_ns) > QL_OLD_NS) {
			if (ql_live()) {
				pthread_mutex_lock(&qmc.lock);
				ql_off_locked();
				pthread_mutex_unlock(&qmc.lock);
				LOG("stream: no frame of vrcompositor's shows it: its pictures wait\n");
			}
			nanosleep(&(struct timespec){0, 50000000}, NULL);
			continue;
		}
		const uint32_t n = __atomic_load_n(&p->n, __ATOMIC_ACQUIRE);
		if (n == done) { // (the shim wakes it at a submit; one that does not: every millisecond)
			const struct timespec ms = {0, 1000000};
			syscall(SYS_futex, &p->n, FUTEX_WAIT, n, &ms, NULL, 0);
			continue;
		}
		if (now - failed < 20000000ull) { // (what it needs is not known yet: not at each picture)
			nanosleep(&(struct timespec){0, 5000000}, NULL);
			continue;
		}
		ql.passed += done && n - done > 1 ? n - done - 1 : 0;
		done = n;
		pthread_mutex_lock(&ql.use);
		const bool ok = !ql.gone && ql_init() && ql_picture(p, n);
		pthread_mutex_unlock(&ql.use);
		if (!ok) {
			ql.unknown++;
			failed = now;
			pthread_mutex_lock(&qmc.lock);
			const bool was = ql_live();
			ql_off_locked();
			pthread_mutex_unlock(&qmc.lock);
			if (was)
				LOG("stream: a picture could not go by itself: with vrcompositor's frames until one can\n");
		}
		if (now - ql.log_ns > 10000000000ull) {
			if (ql.log_ns && ql.pictures)
				LOG("stream: its own pictures: %.1f a second, at Monado %.2f ms after vrlink's submit, their copy done %.2f ms after its own (at most %.2f); %u passed over, "
				    "%u without a buffer, %u not known; the GPU at the copy %.2f ms, the walls %.2f\n",
				    ql.pictures / ((now - ql.log_ns) / 1e9), ql.age / 1e6 / ql.pictures, ql.gpu / 1e6 / ql.pictures, ql.most / 1e6, ql.passed, ql.waited, ql.unknown,
				    ql.t_copy * 52.0833e-6 / ql.pictures, ql.t_walls * 52.0833e-6 / ql.pictures); // (the 540's clock: 19.2 MHz)
			ql.log_ns = now;
			ql.pictures = ql.passed = ql.unknown = ql.waited = 0;
			ql.age = ql.gpu = ql.most = ql.t_copy = ql.t_walls = 0;
		}
	}
	return NULL;
}

//! vkDestroyDevice: the thread has nothing to work with any more
static void ql_device_gone(const struct device *d)
{
	if (!ql.started || ql.d != d)
		return;
	pthread_mutex_lock(&ql.use);
	ql.gone = true;
	pthread_mutex_unlock(&ql.use);
}

//! A frame of vrcompositor's that shows a stream, composited by Monado: its pictures are wanted.
static void ql_wanted(struct device *d)
{
	atomic_store(&ql.asked_ns, now_ns());
	if (ql.started || !d->second_queue)
		return;
	ql.d = d;
	ql.started = true;
	pthread_t t;
	if (pthread_create(&t, NULL, ql_thread, NULL) == 0)
		pthread_detach(t);
	else
		ql.started = false;
}
