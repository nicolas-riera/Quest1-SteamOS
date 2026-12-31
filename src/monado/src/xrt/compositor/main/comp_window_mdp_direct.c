// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_direct.c: part of comp_window_mdp.c (included there, not built alone):
// the frames from vrcompositor's layer: protocol, thread and commits.

/*
 *
 * Frames from vrcompositor's layer (see struct mdp_direct).
 *
 */

//! Call with D->lock held.
static void
direct_send(struct mdp_direct *D, const struct q1d_msg *m)
{
	if (D->client_fd >= 0) {
		(void)send(D->client_fd, m, sizeof(*m), MSG_NOSIGNAL | MSG_DONTWAIT);
	}
}

//! Call with D->lock held.
static void
direct_displayed(struct mdp_direct *D, uint64_t frame)
{
	if (frame == 0) {
		return;
	}
	struct q1d_msg m = {.type = Q1D_DISPLAYED, .frame = frame, .time_ns = os_monotonic_get_ns()};
	direct_send(D, &m);
}

//! Call with D->lock held: images the layer gave us that nothing shows or will show any more.
static void
direct_release_unused(struct mdp_direct *D)
{
	for (uint32_t i = 0; i < D->count; i++) {
		if (!D->held[i] || (int)i == D->latest || (int)i == D->pend || (int)i == D->keep ||
		    (int)i + 1 == __atomic_load_n(&D->spect.hold, __ATOMIC_ACQUIRE)) { // (the spectator's picture reads it)
			continue;
		}
		bool used = false;
		for (int c = 0; c < DIRECT_COMMITS; c++) {
			used |= D->commits[c].release_fence >= 0 && D->commits[c].image == (int)i;
		}
		if (!used) {
			D->held[i] = false;
			struct q1d_msg m = {.type = Q1D_RELEASE, .index = i};
			direct_send(D, &m);
		}
	}
}

//! Call with D->lock held.
static void
direct_drop_picture(struct direct_picture *p)
{
	close_fd(&p->fence);
	p->valid = p->fresh = false;
}

//! Call with D->lock held: the stream buffers of pictures that came by themselves (Q1D_PICTURE) and that nothing reads or will read any more.
static void
direct_release_pictures(struct mdp_direct *D)
{
	const uint32_t spect = (uint32_t)__atomic_load_n(&D->spect.hold_pic, __ATOMIC_ACQUIRE);
	const uint32_t spect2 = (uint32_t)__atomic_load_n(&D->spect.hold_ctrls, __ATOMIC_ACQUIRE);
	for (uint32_t i = 0; D->pic_held != 0 && i < Q1D_STREAM_BUFS; i++) {
		if (!(D->pic_held & (1u << i)) || (D->picture.valid && D->picture.buf == i) || (D->pic_wait.valid && D->pic_wait.buf == i) || D->pic_read[0] == (int)i || D->pic_read[1] == (int)i ||
		    (D->ctrls.valid && D->ctrls.buf == i) || D->ctrls_read[0] == (int)i || D->ctrls_read[1] == (int)i || spect2 == i + 1 ||
		    spect == i + 1) {
			continue;
		}
		D->pic_held &= ~(1u << i);
		struct q1d_msg m = {.type = Q1D_RELEASE, .index = i, .half = Q1D_STREAM_HALF};
		direct_send(D, &m);
	}
}

/*!
 * Call with D->lock held, before the tick's warp: a frame whose picture comes by itself gets the newest one there is, where the frame's own place
 * in the world puts it. True: one that no tick has shown yet.
 */
static bool
direct_take_picture(struct mdp_direct *D, struct direct_frame *f, int64_t now)
{
	struct q1d_stream *st = &f->stream;
	if (st->buf < 0 || !st->live) {
		// (the last picture goes back to the layer, unless it came just before the first frame that wants it)
		if (D->picture.valid && now - D->picture.came_ns > 100 * (int64_t)U_TIME_1MS_IN_NS) {
			direct_drop_picture(&D->picture);
			direct_drop_picture(&D->pic_wait);
		}
		if (D->pic_read[0] >= 0) {
			D->pic_read[1] = D->pic_read[0];
			D->pic_read[0] = -1;
		}
		return false;
	}
	if (!D->picture.valid) {
		st->buf = -1;
		return false;
	}
	if (q1_frame_queue_tick(&D->pic_queue, D->pic_wait.valid)) {
		direct_drop_picture(&D->pic_wait); // the newer one now, instead of every picture a period late from here on
		D->stats.pic_over++;
	}
	struct direct_picture *P = D->pic_wait.valid ? &D->pic_wait : &D->picture;
	st->buf = (int32_t)P->buf;
	st->baked = P->baked;
	st->key = st->baked != 0 ? st->baked : st->key;
	for (int h = 0; h < 2; h++) {
		struct q1d_stream_half *sh = &st->half[h];
		memcpy(sh->uv, P->half[h].uv, sizeof(sh->uv));
		memcpy(sh->inside, P->half[h].inside, sizeof(sh->inside));
		memcpy(sh->place, P->half[h].place, sizeof(sh->place));
		memcpy(sh->tile, P->half[h].tile, sizeof(sh->tile));
		q1p_h(sh->world, P->half[h].clip, sh->h);
	}
	if (D->pic_read[0] != st->buf) {
		D->pic_read[1] = D->pic_read[0];
		D->pic_read[0] = st->buf;
	}
	const bool fresh = P->fresh;
	if (fresh) {
		P->fresh = false;
		D->pic_wait.valid = false; // (the newer one is the next tick's)
		close_fd(&D->pic_fence); // (the one before: another buffer's)
		D->pic_fence = P->fence;
		P->fence = -1;
		D->stats.pictures++;
		D->stats.pic_wait_ms_sum += (double)(now - P->came_ns) / 1e6;
	}
	return fresh;
}

//! Call with D->lock held: no picture of the controllers any more.
static void
direct_forget_ctrls(struct mdp_direct *D)
{
	close_fd(&D->ctrls.fence);
	D->ctrls.valid = D->ctrls.fresh = false;
	D->ctrls_show = false;
}

/*!
 * Call with D->lock held, before the tick's warp: whether the controllers' newest picture goes over this frame, in D->ctrls_show. True: one that
 * no tick has shown yet.
 */
static bool
direct_take_ctrls(struct mdp_direct *D, const struct direct_frame *f, int64_t now)
{
	D->ctrls_show = f->ctrls && f->pose_valid && D->ctrls.valid;
	const int read = D->ctrls_show ? (int)D->ctrls.buf : -1;
	if (D->ctrls_read[0] != read) {
		D->ctrls_read[1] = D->ctrls_read[0];
		D->ctrls_read[0] = read;
	}
	if (!D->ctrls_show) {
		// (kept for a moment: it may come just before the first frame that leaves them out)
		if (D->ctrls.valid && now - D->ctrls.came_ns > 100 * (int64_t)U_TIME_1MS_IN_NS) {
			direct_forget_ctrls(D);
		}
		return false;
	}
	const bool fresh = D->ctrls.fresh;
	D->ctrls.fresh = false;
	D->stats.ctrls += fresh;
	D->stats.ctrls_moved += fresh && D->ctrls.moved;
	D->stats.ctrls_old += !fresh;
	D->stats.ctrls_wait_ms_sum += fresh ? (double)(now - D->ctrls.came_ns) / 1e6 : 0;
	return fresh;
}

//! Call with D->lock held: no such picture any more (the layer is gone, or it freed the buffer).
static void
direct_forget_picture(struct mdp_direct *D)
{
	direct_drop_picture(&D->picture);
	direct_drop_picture(&D->pic_wait);
	close_fd(&D->pic_fence);
	D->pic_read[0] = D->pic_read[1] = -1;
}

//! Call with D->lock held. The panels no longer show (or are about to stop showing) what these commits did.
static void
direct_flush_commits(struct mdp_direct *D)
{
	for (int c = 0; c < DIRECT_COMMITS; c++) {
		if (D->commits[c].retire_fence >= 0) {
			direct_displayed(D, D->commits[c].frame);
		}
		close_fd(&D->commits[c].release_fence);
		close_fd(&D->commits[c].retire_fence);
		D->commits[c].image = -1;
		D->commits[c].out = -1;
		D->commits[c].frame = 0;
	}
}

static void
warp_free(struct mdp_target *t);
static void
warp_free_buf_vk(struct vk_bundle *vk, VkDescriptorPool dpool, struct direct_buf *b);
static bool
warp_settle(struct mdp_target *t, int64_t wait_ns);
static void
warp_free_page(struct mdp_target *t, uint32_t k);

static void
spect_quit(struct mdp_target *t);
static void
spect_layer_gone(struct mdp_target *t);

//! Call with D->lock held.
static void
direct_reset(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	direct_flush_commits(D);
	spect_layer_gone(t);
	warp_free(t);
	for (uint32_t i = 0; i < Q1D_MAX_IMAGES; i++) {
		for (int h = 0; h < 2; h++) {
			if (D->buf[i][h].ahb != NULL) {
				AHardwareBuffer_release(D->buf[i][h].ahb);
			}
			D->buf[i][h] = (struct direct_buf){0};
		}
		D->held[i] = false;
	}
	for (int k = 0; k < Q1D_HUD_SETS; k++) {
		for (int h = 0; h < 2; h++) {
			if (D->hud[k][h].ahb != NULL) {
				AHardwareBuffer_release(D->hud[k][h].ahb);
			}
			D->hud[k][h] = (struct direct_buf){0};
		}
	}
	for (int k = 0; k < Q1D_STREAM_BUFS; k++) {
		if (D->stream[k].ahb != NULL) {
			AHardwareBuffer_release(D->stream[k].ahb);
		}
		D->stream[k] = (struct direct_buf){0};
	}
	direct_forget_picture(D);
	direct_forget_ctrls(D);
	D->ctrls_read[0] = D->ctrls_read[1] = -1;
	D->pic_held = 0;
	for (uint32_t k = 0; k < Q1D_PAGES; k++) {
		warp_free_page(t, k);
	}
	D->latest_frame.stream.buf = -1;
	D->pend_frame.stream.buf = -1;
	D->latest_frame.page.place = D->pend_frame.page.place = 0;
	D->latest_frame.ctrls = D->pend_frame.ctrls = false;
	D->count = 0;
	D->latest = -1;
	D->pend = -1;
	D->keep = -1;
	D->hold = (struct q1_frame_hold){0};
	D->fresh = false;
	D->o_valid = false;
}

static void
direct_disconnect(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	pthread_mutex_lock(&D->lock);
	close_fd(&D->client_fd);
	direct_reset(t);
	D->left_ns = os_monotonic_get_ns();
	pthread_mutex_unlock(&D->lock);
	U_LOG_W("mdp: the layer of vrcompositor disconnected");
}

//! Receiver thread: accepts the layer, imports its buffers, queues its frames.
static void *
direct_thread_func(void *ptr)
{
	struct mdp_target *t = ptr;
	struct mdp_direct *D = &t->direct;
	pthread_setname_np(pthread_self(), "Quest1 direct");
	struct sched_param sp = {.sched_priority = MDP_DIRECT_RT_PRIO};
	int se = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
	U_LOG_W("mdp: frame receiver thread: SCHED_FIFO %d %s", MDP_DIRECT_RT_PRIO, se ? strerror(se) : "ok");
	while (D->running) {
		struct pollfd p[2] = {{D->listen_fd, POLLIN, 0}, {D->client_fd, POLLIN, 0}};
		if (poll(p, 2, 200) <= 0) {
			continue;
		}
		if (p[0].revents & POLLIN) {
			int fd = accept4(D->listen_fd, NULL, NULL, SOCK_CLOEXEC);
			if (fd >= 0) {
				if (D->client_fd >= 0) {
					direct_disconnect(t);
				}
				pthread_mutex_lock(&D->lock);
				D->client_fd = fd;
				pthread_mutex_unlock(&D->lock);
				U_LOG_W("mdp: the layer of vrcompositor connected");
			}
			continue;
		}
		if (D->client_fd < 0 || p[1].revents == 0) {
			continue;
		}
		struct q1d_msg m;
		union
		{
			struct cmsghdr h;
			char b[CMSG_SPACE(sizeof(int))];
		} c;
		struct iovec io = {&m, sizeof(m)};
		struct msghdr mh = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = &c, .msg_controllen = sizeof(c)};
		ssize_t n = recvmsg(D->client_fd, &mh, MSG_CMSG_CLOEXEC);
		int fd = -1; // (a page's memory, Q1D_PAGE; the buffers' handles are packets of their own)
		const struct cmsghdr *ch = n > 0 ? CMSG_FIRSTHDR(&mh) : NULL;
		if (ch != NULL && ch->cmsg_level == SOL_SOCKET && ch->cmsg_type == SCM_RIGHTS && ch->cmsg_len == CMSG_LEN(sizeof(int))) {
			memcpy(&fd, CMSG_DATA(ch), sizeof(fd));
		}
		if (n != (ssize_t)sizeof(m)) {
			close_fd(&fd);
			direct_disconnect(t);
			continue;
		}
		if (m.type == Q1D_PAGE && m.index < Q1D_PAGES) {
			pthread_mutex_lock(&D->lock); // (the warp holds it while the GPU reads)
			warp_free_page(t, m.index);
			if (fd >= 0) {
				D->page[m.index] = (struct direct_page){.tex = m.tex, .w = m.width, .h = m.height, .fd = fd,
				                                           .spect_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0)};
			}
			pthread_mutex_unlock(&D->lock);
			U_LOG_W("mdp: page %u from the layer: %ux%u, format %u%s", m.index, m.width, m.height, m.tex.format,
			        fd >= 0 ? "" : ": gone");
			continue;
		}
		if (m.type == Q1D_PICTURE && m.index < Q1D_STREAM_BUFS) {
			const int64_t came = os_monotonic_get_ns(); // (the lock may be the warp's for a while)
			pthread_mutex_lock(&D->lock);
			if (D->stream[m.index].ahb != NULL) {
				if (D->picture.fresh) {
					D->stats.pic_over += D->pic_wait.valid;
					close_fd(&D->pic_wait.fence);
					D->pic_wait = D->picture;
				}
				q1_frame_queue_came(&D->pic_queue);
				D->picture.valid = D->picture.fresh = true;
				D->picture.fence = fd; // (moved to pic_wait, or taken by a tick, before)
				fd = -1;
				D->picture.buf = m.index;
				D->picture.baked = m.stream.baked;
				D->picture.came_ns = came;
				for (int h = 0; h < 2; h++) {
					const struct q1d_stream_half *sh = &m.stream.half[h];
					memcpy(D->picture.half[h].uv, sh->uv, sizeof(sh->uv));
					memcpy(D->picture.half[h].inside, sh->inside, sizeof(sh->inside));
					memcpy(D->picture.half[h].place, sh->place, sizeof(sh->place));
					memcpy(D->picture.half[h].tile, sh->tile, sizeof(sh->tile));
					memcpy(D->picture.half[h].clip, sh->clip, sizeof(sh->clip));
				}
				D->pic_held |= 1u << m.index;
			}
			direct_release_pictures(D);
			pthread_mutex_unlock(&D->lock);
			close_fd(&fd);
			continue;
		}
		if (m.type == Q1D_CTRLS && m.index < Q1D_STREAM_BUFS) {
			const int64_t came = os_monotonic_get_ns();
			pthread_mutex_lock(&D->lock);
			if (D->stream[m.index].ahb != NULL) {
				D->stats.ctrls_over += D->ctrls.fresh;
				close_fd(&D->ctrls.fence);
				D->ctrls.valid = D->ctrls.fresh = true;
				D->ctrls.moved = m.count != 0;
				D->ctrls.buf = m.index;
				D->ctrls.fence = fd;
				fd = -1;
				D->ctrls.came_ns = came;
				memcpy(D->ctrls.q, m.pose, sizeof(m.pose));
				for (int h = 0; h < 2; h++) {
					memcpy(D->ctrls.cells[h], m.stream.half[h].cells, sizeof(D->ctrls.cells[h]));
				}
				D->pic_held |= 1u << m.index;
			}
			direct_release_pictures(D);
			pthread_mutex_unlock(&D->lock);
			close_fd(&fd);
			continue;
		}
		close_fd(&fd);
		if (m.type == Q1D_BUFFER && (m.half == 2 || m.half == 3) && m.index < Q1D_HUD_SETS) {
			// the head-locked overlays' buffers, after the frames' ones (same size); width 0: none any more (the layer
			// freed it: no such overlay for a while), no handle follows
			AHardwareBuffer *ahb = NULL;
			if (m.width == 0) {
				pthread_mutex_lock(&D->lock);
				struct direct_buf *b = &D->hud[m.index][m.half - 2];
				if (t->has_init_vulkan) {
					warp_settle(t, U_TIME_1S_IN_NS); // (a warp that did not finish in its tick may read it)
					warp_free_buf_vk(&t->base.c->base.vk, D->vk.dpool, b);
				}
				if (b->ahb != NULL) {
					AHardwareBuffer_release(b->ahb);
				}
				*b = (struct direct_buf){0};
				pthread_mutex_unlock(&D->lock);
				U_LOG_W("mdp: head-locked overlays' buffer %u/%u released by the layer", m.index, m.half - 2);
				continue;
			}
			if (D->recv_handle(D->client_fd, &ahb) != 0 || ahb == NULL) {
				U_LOG_E("mdp: cannot receive a buffer from the layer");
				direct_disconnect(t);
				continue;
			}
			const mdp_native_handle *nh = t->get_native_handle(ahb);
			pthread_mutex_lock(&D->lock);
			struct direct_buf *b = &D->hud[m.index][m.half - 2];
			if (b->ahb != NULL) { // (only after a reconnect, which freed its import)
				AHardwareBuffer_release(b->ahb);
			}
			*b = (struct direct_buf){.ahb = ahb, .fd = nh->data[0], .stride_px = m.stride_px, .ubwc = m.ubwc, .hud = true};
			pthread_mutex_unlock(&D->lock);
			U_LOG_W("mdp: head-locked overlays' buffer %u/%u from the layer", m.index, m.half - 2);
		} else if (m.type == Q1D_BUFFER && m.half == Q1D_STREAM_HALF && m.index < Q1D_STREAM_BUFS) {
			// a buffer for Steam Link VR's pictures (made by the layer as a stream starts, or again at another size);
			// width 0: none any more (the layer freed it: nothing composited for a while), no handle follows
			AHardwareBuffer *ahb = NULL;
			if (m.width == 0) {
				pthread_mutex_lock(&D->lock);
				struct direct_buf *b = &D->stream[m.index];
				if (t->has_init_vulkan) {
					warp_settle(t, U_TIME_1S_IN_NS); // (a warp that did not finish in its tick may read it)
					warp_free_buf_vk(&t->base.c->base.vk, D->vk.dpool, b);
				}
				if (b->ahb != NULL) {
					AHardwareBuffer_release(b->ahb);
				}
				*b = (struct direct_buf){0};
				if ((D->picture.valid && D->picture.buf == m.index) || (D->pic_wait.valid && D->pic_wait.buf == m.index)) {
					direct_forget_picture(D);
				}
				if (D->ctrls.valid && D->ctrls.buf == m.index) {
					direct_forget_ctrls(D);
				}
				D->pic_held &= ~(1u << m.index);
				pthread_mutex_unlock(&D->lock);
				U_LOG_W("mdp: stream buffer %u released by the layer", m.index);
				continue;
			}
			if (D->recv_handle(D->client_fd, &ahb) != 0 || ahb == NULL) {
				U_LOG_E("mdp: cannot receive a buffer from the layer");
				direct_disconnect(t);
				continue;
			}
			const mdp_native_handle *nh = t->get_native_handle(ahb);
			pthread_mutex_lock(&D->lock); // (the warp holds it while the GPU reads: its import can go)
			struct direct_buf *b = &D->stream[m.index];
			if (t->has_init_vulkan) {
				warp_settle(t, U_TIME_1S_IN_NS); // (a warp that did not finish in its tick may read it)
				warp_free_buf_vk(&t->base.c->base.vk, D->vk.dpool, b);
			}
			if (b->ahb != NULL) {
				AHardwareBuffer_release(b->ahb);
			}
			*b = (struct direct_buf){.ahb = ahb, .fd = nh->data[0], .stride_px = m.stride_px, .ubwc = m.ubwc,
			                         .w = m.width, .h = m.height,
			                         .hud = m.index >= Q1D_CTRLS_BUFS_AT}; // (nothing beyond its edge)
			pthread_mutex_unlock(&D->lock);
			U_LOG_W("mdp: stream buffer %u (%ux%u) from the layer", m.index, m.width, m.height);
		} else if (m.type == Q1D_BUFFER && m.index < Q1D_MAX_IMAGES && m.half < 2) {
			AHardwareBuffer *ahb = NULL;
			if (D->recv_handle(D->client_fd, &ahb) != 0 || ahb == NULL) {
				U_LOG_E("mdp: cannot receive a buffer from the layer");
				direct_disconnect(t);
				continue;
			}
			const mdp_native_handle *nh = t->get_native_handle(ahb);
			pthread_mutex_lock(&D->lock);
			struct direct_buf *b = &D->buf[m.index][m.half];
			if (b->ahb != NULL) {
				AHardwareBuffer_release(b->ahb);
			}
			b->ahb = ahb;
			b->fd = nh->data[0]; // gralloc private_handle_t: fd, fd_metadata, magic, flags, ...
			b->stride_px = m.stride_px;
			b->ubwc = m.ubwc;
			D->count = m.count < Q1D_MAX_IMAGES ? m.count : Q1D_MAX_IMAGES;
			D->in_w = m.width ? m.width : MDP_HALF;
			D->in_h = m.height;
			D->height = D->in_w == MDP_HALF ? m.height : MDP_H; // the warp's output: the panels
			D->bgra = m.bgra;
			pthread_mutex_unlock(&D->lock);
		} else if (m.type == Q1D_FRAME && m.index < D->count) {
			pthread_mutex_lock(&D->lock);
			D->held[m.index] = true;
			D->stats.received++;
			__atomic_store_n(&mdp_refresh.want, m.hz, __ATOMIC_RELAXED);
			const int64_t first_ns = D->prev_vsync > 0 ? D->prev_vsync + mdp_period_ns() + (int64_t)(D->knobs.display_delay_ms * 1e6) : 0;
			if (D->fresh && D->latest >= 0) {
				// not on the panels yet: shown at the next tick, before this one (see pend)
				if (D->pend >= 0 && D->last_tick_ns > 0) {
					D->stats.superseded++; // three in one period: the oldest is skipped (not counted panels off)
				}
				D->pend = D->latest;
				D->pend_frame = D->latest_frame;
			} else if (D->latest >= 0 && first_ns > 0 && m.pose_valid != 0 && D->keep < 0 &&
			           q1_hold_early(&D->hold, first_ns, m.time_ns, mdp_period_ns())) {
				// it will wait at the next tick, which shows the one before once more
				D->keep = D->latest;
				D->keep_frame = D->latest_frame;
			}
			if (D->last_tick_ns > 0) {
				int64_t ph = os_monotonic_get_ns() - D->last_tick_ns;
				int b = ph < 0 ? 0 : (int)(ph / (2 * (int64_t)U_TIME_1MS_IN_NS));
				D->stats.phase[b < 7 ? b : 6]++;
				q1_frame_queue_came(&D->queue);
			}
			D->latest = (int)m.index;
			D->latest_frame.frame = m.frame;
			D->latest_frame.time_ns = m.time_ns;
			D->latest_frame.first_ns = first_ns;
			D->latest_frame.pose_valid = m.pose_valid != 0;
			memcpy(D->latest_frame.q, m.pose, sizeof(m.pose));
			uint32_t hs = m.hud & 0xff;
			D->latest_frame.hud = hs > 0 && hs <= Q1D_HUD_SETS && (m.hud & 0x300) != 0 ? (int)hs - 1 : -1;
			D->latest_frame.hud_halves = (m.hud >> 8) & 3;
			memcpy(D->latest_frame.hud_rect, m.hud_rect, sizeof(m.hud_rect));
			D->latest_frame.stream = m.stream;
			if (m.stream.buf >= Q1D_STREAM_BUFS) {
				D->latest_frame.stream.buf = -1;
			}
			D->latest_frame.page = m.page;
			if (m.page.place > Q1D_PAGES) {
				D->latest_frame.page.place = 0;
			}
			D->latest_frame.ctrls = m.ctrls != 0;
			D->stats.composed += m.stream.buf >= 0 && m.stream.buf < Q1D_STREAM_BUFS;
			D->stats.hud += D->latest_frame.hud >= 0;
			D->fresh = true;
			direct_release_unused(D);
			pthread_mutex_unlock(&D->lock);
		}
	}
	return NULL;
}

static void
direct_init(struct mdp_target *t, void *nw)
{
	struct mdp_direct *D = &t->direct;
	D->client_fd = -1;
	D->listen_fd = -1;
	D->latest = -1;
	D->pend = -1;
	D->keep = -1;
	D->latest_frame.stream.buf = -1;
	D->pend_frame.stream.buf = -1;
	D->picture.fence = D->pic_wait.fence = D->pic_fence = D->ctrls.fence = -1;
	D->ctrls_read[0] = D->ctrls_read[1] = -1;
	direct_forget_picture(D);
	for (int k = 0; k < Q1D_PAGES; k++) {
		D->page[k].fd = D->page[k].spect_fd = -1;
	}
	// priority inheritance: the real-time vsync thread must not wait behind a preempted normal thread
	pthread_mutexattr_t ma;
	pthread_mutexattr_init(&ma);
	pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
	pthread_mutex_init(&D->lock, &ma);
	pthread_mutexattr_destroy(&ma);
	for (int c = 0; c < DIRECT_COMMITS; c++) {
		D->commits[c].release_fence = D->commits[c].retire_fence = -1;
		D->commits[c].image = -1;
		D->commits[c].out = -1;
	}
	*(void **)&D->recv_handle = android_dlsym(nw, "AHardwareBuffer_recvHandleFromUnixSocket");
	if (D->recv_handle == NULL) {
		U_LOG_W("mdp: no AHardwareBuffer_recvHandleFromUnixSocket: no frames from the layer of vrcompositor");
		return;
	}
	D->listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = {AF_UNIX, Q1D_SOCKET};
	unlink(Q1D_SOCKET);
	if (D->listen_fd < 0 || bind(D->listen_fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(D->listen_fd, 1) != 0) {
		U_LOG_W("mdp: cannot listen on %s: %s", Q1D_SOCKET, strerror(errno));
		close_fd(&D->listen_fd);
		return;
	}
	chmod(Q1D_SOCKET, 0777); // vrcompositor runs as another user
	D->running = true;
	D->thread_running = pthread_create(&D->thread, NULL, direct_thread_func, t) == 0;
	U_LOG_W("mdp: listening for the frames of vrcompositor on %s", Q1D_SOCKET);
}

static void
direct_destroy(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	D->running = false;
	if (D->thread_running) {
		pthread_join(D->thread, NULL);
	}
	pthread_mutex_lock(&D->lock);
	close_fd(&D->client_fd);
	direct_reset(t);
	pthread_mutex_unlock(&D->lock);
	spect_quit(t);
	if (D->listen_fd >= 0) {
		close_fd(&D->listen_fd);
		unlink(Q1D_SOCKET);
	}
}

/*
 * Tracking lost. When Meta's tracking stops (trackingservice frozen or gone), drivers/quest1 holds the head pose
 * still and no longer marks it tracked (meta_thread: no new head sample for Q1_META_STALE_MS). Before, libossdk kept
 * predicting its last sample to the time asked, with its velocity, and the view spun round and round (user,
 * 2026-11-20). The panels show a plain dark blue then, as Meta's system does, instead of a world that cannot follow
 * the head: the display controller fills both pipes with a colour (no buffer, no GPU work). Steam's dark blue, as the
 * spectator view shows while the headset is off (q1apps SPECT_IDLE_RGB; 0x0a1a40 until 2026-11-30: "not the same blue") */
#define MDP_LOST_COLOR 0xff1b2838u // ARGB

static bool
head_lost(struct mdp_target *t)
{
	struct xrt_device *xdev = t->base.c->xdev;
	struct xrt_space_relation rel = XRT_SPACE_RELATION_ZERO;
	return xdev != NULL &&
	       xrt_device_get_tracked_pose(xdev, XRT_INPUT_GENERIC_HEAD_POSE, os_monotonic_get_ns(), &rel) == XRT_SUCCESS &&
	       !(rel.relation_flags & XRT_SPACE_RELATION_ORIENTATION_TRACKED_BIT);
}

//! The layers of a commit, turned into a plain colour (MDP_LOST_COLOR, black) over the same rectangles of the panels.
static void
layers_fill(struct mdp_input_layer *layers, int n, uint32_t argb)
{
	for (int h = 0; h < n; h++) {
		struct mdp_input_layer *l = &layers[h];
		l->flags = MDP_LAYER_SOLID_FILL;
		l->bg_color = argb;
		l->src_rect = (struct mdp_rect){0, 0, l->dst_rect.w, l->dst_rect.h}; // (no scaling on a solid fill)
		l->buffer.width = l->dst_rect.w;
		l->buffer.height = l->dst_rect.h;
		l->buffer.format = MDP_RGBA_8888;
		l->buffer.planes[0].fd = -1;
		l->buffer.planes[0].stride = 0;
		l->buffer.plane_count = 0;
	}
}

//! Black on both panels (a plain fill, no buffer), for the panels kept powered while not worn (MDP_DARK_HOLD_NS).
//! Call with vsync_thread's mutex held (serialized with the frames' commits and the panels' power changes).
static bool
commit_black_locked(struct mdp_target *t)
{
	struct mdp_input_layer layers[2];
	memset(layers, 0, sizeof(layers));
	const uint32_t pipes[2] = {64, 128}; // DMA0, DMA1: one per panel, as the frames
	for (int h = 0; h < 2; h++) {
		layers[h].pipe_ndx = pipes[h];
		layers[h].alpha = 0xff;
		layers[h].blend_op = BLEND_OP_OPAQUE;
		layers[h].color_space = MDP_CSC_ITU_R_709;
		layers[h].dst_rect = (struct mdp_rect){h * MDP_HALF, 0, MDP_HALF, MDP_H};
		layers[h].buffer.fence = -1;
	}
	layers_fill(layers, 2, 0xff000000u);
	struct mdp_layer_commit c;
	memset(&c, 0, sizeof(c));
	c.version = MDP_COMMIT_VERSION_1_0;
	c.commit_v1.input_layers = layers;
	c.commit_v1.input_layer_cnt = 2;
	c.commit_v1.release_fence = -1;
	c.commit_v1.retire_fence = -1;
	if (ioctl(t->fb_fd, MSMFB_ATOMIC_COMMIT, &c) != 0) {
		U_LOG_W("mdp: black commit: %s (layer errors %d %d): panels powered down instead", strerror(errno),
		        layers[0].error_code, layers[1].error_code);
		return false;
	}
	close_fd(&c.commit_v1.release_fence);
	close_fd(&c.commit_v1.retire_fence);
	return true;
}

//! Call with D->lock held: show the two half buffers b (image `idx` of the layer, or output set `out`) on the
//! panels, true when committed. `frame`: the layer's frame to report as displayed, 0 none.
static bool
direct_commit(struct mdp_target *t, const struct direct_buf *b2, int idx, int out, uint64_t frame)
{
	struct mdp_direct *D = &t->direct;
	if (b2[0].ahb == NULL || b2[1].ahb == NULL) {
		return false;
	}
	struct mdp_input_layer layers[2];
	memset(layers, 0, sizeof(layers));
	const uint32_t pipes[2] = {64, 128}; // DMA0, DMA1: one per panel
	for (int h = 0; h < 2; h++) {
		const struct direct_buf *b = &b2[h];
		struct mdp_input_layer *l = &layers[h];
		l->pipe_ndx = pipes[h];
		l->alpha = 0xff;
		l->blend_op = BLEND_OP_OPAQUE;
		l->color_space = MDP_CSC_ITU_R_709;
		l->src_rect = (struct mdp_rect){0, 0, MDP_HALF, D->height};
		l->dst_rect = (struct mdp_rect){h * MDP_HALF, 0, MDP_HALF, D->height};
		l->buffer.width = b->stride_px;
		l->buffer.height = D->height;
		l->buffer.format = b->ubwc ? MDP_RGBA_8888_UBWC : (D->bgra ? MDP_BGRA_8888 : MDP_RGBA_8888);
		l->buffer.planes[0].fd = b->fd;
		l->buffer.planes[0].stride = b->stride_px * 4;
		l->buffer.plane_count = 1;
		l->buffer.fence = -1;
	}
	if (D->lost_now) {
		layers_fill(layers, 2, MDP_LOST_COLOR);
	}
	struct mdp_layer_commit c;
	memset(&c, 0, sizeof(c));
	c.version = MDP_COMMIT_VERSION_1_0;
	c.commit_v1.input_layers = layers;
	c.commit_v1.input_layer_cnt = 2;
	c.commit_v1.release_fence = -1;
	c.commit_v1.retire_fence = -1;

	// serialized with the panel power changes (they hold the vsync thread's mutex)
	os_thread_helper_lock(&t->vsync_thread);
	int64_t t0 = os_monotonic_get_ns();
	bool ok = t->unblanked && t->worn && ioctl(t->fb_fd, MSMFB_ATOMIC_COMMIT, &c) == 0;
	int err = errno;
	D->commit_ioctl_ns = os_monotonic_get_ns() - t0;
	bool unblanked = t->unblanked;
	os_thread_helper_unlock(&t->vsync_thread);
	if (!ok) {
		static unsigned errors;
		if (unblanked && errors++ < 5) {
			U_LOG_E("mdp: MSMFB_ATOMIC_COMMIT: %s (layer errors %d %d)", strerror(err), layers[0].error_code,
			        layers[1].error_code);
		}
		return false;
	}
	// a free slot, else the oldest commit's fences are long due: drop them
	int slot = -1;
	for (int k = 0; k < DIRECT_COMMITS && slot < 0; k++) {
		if (D->commits[k].release_fence < 0 && D->commits[k].retire_fence < 0) {
			slot = k;
		}
	}
	if (slot < 0) {
		slot = 0;
		for (int j = 1; j < DIRECT_COMMITS; j++) {
			if (D->commits[j].serial < D->commits[slot].serial) {
				slot = j;
			}
		}
		direct_displayed(D, D->commits[slot].frame);
		close_fd(&D->commits[slot].release_fence);
		close_fd(&D->commits[slot].retire_fence);
	}
	D->commits[slot].release_fence = c.commit_v1.release_fence;
	D->commits[slot].retire_fence = c.commit_v1.retire_fence;
	D->commits[slot].image = idx;
	D->commits[slot].out = out;
	D->commits[slot].frame = frame;
	D->commits[slot].serial = ++D->serial;
	return true;
}

/*
 *
 * Re-projection: the latest frame of the layer, warped to the head pose of the display time.
 *
 * Per eye a grid over the output panel: each vertex's panel point goes through the lens model to a
 * direction in the head frame of the display time, is rotated into the head frame the frame was
 * rendered in (q_delta = conj(q_render) * q_display), and back through the inverse lens model to a
 * point of the frame the layer's buffer holds (already lens-corrected by vrcompositor). The fragment
 * shader takes one bilinear sample. The lens model is the one of drivers/quest1/quest1_hmd.c
 * (hmd_compute_distortion, green channel), in the orientation Monado renders in: the panels show
 * the framebuffer turned by 180 degrees, and the left eye (view 0) is the framebuffer's right half.
 *
 */

#define Q1_PANEL_W_M 0.0594f
#define Q1_PANEL_H_M 0.0660f
#define Q1_METERS_PER_TAN_ANGLE 0.0389f
#define Q1_LENS_TO_SCREEN_X 0.002986f
// Meta's value: the lens centre 2.72 mm above the panel centre. It was mirrored here once, after driver_quest1's
// QUEST1_DIRECT_FLIP bit 16; but the driver's tangents run downwards, so its bit 16 is Meta's geometry. The mirrored
// lens centre (132 px off) made every re-projection shear (2026-11-03, measured against the driver's output).
#define Q1_LENS_TO_SCREEN_Y -0.00272f

static const float q1_k[11] = {1.0f,    1.0374f, 1.0810f, 1.1330f, 1.1970f, 1.2754f,
                               1.3771f, 1.5133f, 1.7018f, 1.9732f, 2.3000f};

//! Scale from screen radius^2 to tan-angle (Meta's CatmullRom10, as quest1_hmd.c).
static float
q1_catmull_rom10(float rsq)
{
	const float *K = q1_k;
	float f = 10.0f * rsq;
	int k = (int)floorf(f);
	k = k < 0 ? 0 : (k > 10 ? 10 : k);
	float t = f - (float)k;
	float p0, m0, p1, m1;
	if (k == 0) {
		p0 = 1.0f;
		m0 = K[1] - K[0];
		p1 = K[1];
		m1 = 0.5f * (K[2] - K[0]);
	} else if (k < 9) {
		p0 = K[k];
		m0 = 0.5f * (K[k + 1] - K[k - 1]);
		p1 = K[k + 1];
		m1 = 0.5f * (K[k + 2] - K[k]);
	} else if (k == 9) {
		p0 = K[9];
		m0 = 0.5f * (K[10] - K[8]);
		p1 = K[10];
		m1 = K[10] - K[9];
	} else {
		p0 = K[10];
		m0 = K[10] - K[9];
		p1 = p0 + m0;
		m1 = m0;
	}
	float omt = 1.0f - t;
	return (p0 * (1.0f + 2.0f * t) + m0 * t) * omt * omt + (p1 * (1.0f + 2.0f * omt) - m1 * omt) * t * t;
}
