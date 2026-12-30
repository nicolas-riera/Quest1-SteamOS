// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_warp_render.c: part of comp_window_mdp.c (included there, not built alone):
// the re-projection's rendering and snapshots.

//! The part of the output the head-locked overlays' mesh (`mesh`, no rotation) maps from `rect` of their buffer: the
//! cells whose texture coordinates (any channel) reach into it. Blending them over the whole panel cost ~2 ms of GPU
//! a vsync; SteamVR's HUD covers a small part of it. False when no cell does.
static bool
warp_hud_scissor(const struct mdp_direct *D, int h, const float *mesh, const float *rect, VkRect2D *out)
{
	const float m = 0.01f; // texture coordinates: a margin for the quads' antialiased edges
	const float r0 = rect[0] - m, r1 = rect[1] - m, r2 = rect[2] + m, r3 = rect[3] + m;
	float x0 = 2, y0 = 2, x1 = -2, y1 = -2;
	for (uint32_t i = 0; i < warp_split[h].count; i += 6) {
		const uint16_t *q = warp_split[h].idx + i;
		const float *corner[4] = {mesh + WARP_VTX_FLOATS * q[0], mesh + WARP_VTX_FLOATS * q[1], mesh + WARP_VTX_FLOATS * q[2], mesh + WARP_VTX_FLOATS * q[4]};
		float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
		for (int c = 0; c < 4; c++) {
			for (int k = 0; k < 3; k++) {
				u0 = fminf(u0, corner[c][2 + 2 * k]);
				u1 = fmaxf(u1, corner[c][2 + 2 * k]);
				v0 = fminf(v0, corner[c][3 + 2 * k]);
				v1 = fmaxf(v1, corner[c][3 + 2 * k]);
			}
		}
		if (u1 < r0 || u0 > r2 || v1 < r1 || v0 > r3) {
			continue;
		}
		for (int c = 0; c < 4; c++) {
			x0 = fminf(x0, corner[c][0]);
			x1 = fmaxf(x1, corner[c][0]);
			y0 = fminf(y0, corner[c][1]);
			y1 = fmaxf(y1, corner[c][1]);
		}
	}
	if (x1 < x0 || y1 < y0) {
		return false;
	}
	int px0 = (int)floorf((x0 + 1) * 0.5f * MDP_HALF), px1 = (int)ceilf((x1 + 1) * 0.5f * MDP_HALF);
	int py0 = (int)floorf((y0 + 1) * 0.5f * D->height), py1 = (int)ceilf((y1 + 1) * 0.5f * D->height);
	px0 = px0 < 0 ? 0 : px0;
	py0 = py0 < 0 ? 0 : py0;
	px1 = px1 > MDP_HALF ? MDP_HALF : px1;
	py1 = py1 > (int)D->height ? (int)D->height : py1;
	if (px1 <= px0 || py1 <= py0) {
		return false;
	}
	*out = (VkRect2D){{px0, py0}, {(uint32_t)(px1 - px0), (uint32_t)(py1 - py0)}};
	return true;
}

//! What the two halves' lists and meshes of a warp are made from (warp_half)
struct warp_job
{
	const struct mdp_direct *D;
	struct direct_vk *V;
	const struct warp_pipes *P;
	const float *delta_top, *delta_bot;
	const struct direct_buf *pics[2];
	const struct q1d_page *pg; //!< NULL: no panel left out
	const struct direct_ctrls *ctrls; //!< NULL: no picture of the controllers over the frame
	const struct direct_page *page; //!< its texture, or NULL
	int keyed; //!< enum warp_key
};

//! One half's vertices and the lists of its cells, into the vertex and index buffers
static void
warp_half(const struct warp_job *J, int h)
{
	const struct mdp_direct *D = J->D;
	struct direct_vk *V = J->V;
	const struct warp_pipes *P = J->P;
	const struct q1d_stream *st = &D->latest_frame.stream;
	const struct q1d_page *pg = J->pg;
	const int keyed = J->keyed;
	const size_t mesh_floats = WARP_VTX_FLOATS * WARP_ALL;
	// built in plain memory, read again for the picture's and for the cells drawn (the vertex buffer is
	// write-combined); a set for each half: the two are made at once
	static struct warp_half_mem
	{
		float cpu[WARP_VTX_FLOATS * WARP_ALL], made[WARP_VTX_FLOATS * WARP_ALL];
		struct q1_soa at, on; // (each vertex's places as arrays, quest1_warp_soa.h)
		uint16_t fmask[WARP_ALL], list[Q1_SPLIT_CELLS * 6];
		uint8_t imask[WARP_ALL], gmask[WARP_ALL];
	} mem[2];
	struct warp_half_mem *m = &mem[h];
	warp_build_mesh(D, h, J->delta_top, J->delta_bot, m->cpu, m->fmask);
	const struct q1_split *split = &warp_split[h];
	const int nv = WARP_NV + split->n;
	const size_t used = (size_t)nv * WARP_VTX_FLOATS * sizeof(float);
	memcpy(V->vptr + h * mesh_floats, m->cpu, used);
	q1_soa_from(&m->at, m->cpu, nv);
	const struct direct_buf *pic = J->pics[h];
	if (pic != NULL) {
		// (the edge drawn on, but not of a keyed picture: the room shows beyond it; nor of the home's surroundings, own_buf)
		q1_soa_picture(&st->half[h], &m->at, &m->on, !keyed && st->half[h].own_buf == 0, nv);
		q1_soa_to(&m->on, m->cpu, m->made, 0, nv);
		memcpy(V->vptr + (4 + h) * mesh_floats, m->made, used);
		q1_soa_inner(&m->on, &st->half[h], m->imask, nv);
		for (int i = 0; st->empty && i < nv; i++) { // an empty frame's border: 3 texels inside its buffer
			m->imask[i] &= (uint8_t)(0x1e | (m->fmask[i] >> 12 & 1) * 0x21);
		}
	}
	// the cells' list made in plain memory too, then copied (the index buffer's mapping is not cached: read there,
	// the split took 6 ms of CPU a warp, 2026-12-04)
	memcpy(m->list, split->idx, split->count * sizeof(uint16_t));
	V->nlist[h] = V->ncull[h] = split->count;
	V->ninner[h] = V->nfree[h] = V->ncore[h] = V->ncfree[h] = 0;
	V->page_edge[h] = V->page_in[h] = V->page_free[h] = 0;
	V->page_density[h] = 0;
	const uint32_t ncells = V->ncull[h];
	const struct q1_cover_grid held = {m->at.u0, m->at.u1, m->at.v0, m->at.v1, (float)D->in_w, (float)D->in_h, st->half[h].cells, m->fmask};
	const bool covers = st->buf >= 0 && !st->empty && st->half[h].ncover != Q1D_COVER_ALL;
	if (pg != NULL && pg->half[h].rect[2] > pg->half[h].rect[0]) {
		q1_soa_page_mask(&m->at, pg->half[h].rect, (float)D->in_w, (float)D->in_h, m->gmask, nv);
		int from;
		const int rows = q1_soa_rows(m->gmask, WARP_GRID + 1, WARP_GRID + 1, &from) * (WARP_GRID + 1);
		from *= WARP_GRID + 1;
		q1_soa_page(&pg->half[h], &m->at, &m->on, from, rows);
		V->page_density[h] = q1_soa_density(&m->on, m->gmask, WARP_GRID + 1, from / (WARP_GRID + 1), rows / (WARP_GRID + 1), (float)J->page->w,
		                                    (float)J->page->h, (float)MDP_HALF * (float)D->height / (WARP_GRID * WARP_GRID));
		q1_soa_to(&m->on, m->cpu, m->made, from, rows);
		memcpy(V->vptr + (6 + h) * mesh_floats + from * WARP_VTX_FLOATS, m->made + from * WARP_VTX_FLOATS,
		       (size_t)rows * WARP_VTX_FLOATS * sizeof(float));
		// (and the pieces at the lens' edge, if one of them shows some of it)
		bool more = false;
		for (uint32_t i = split->whole; i < split->count && !more; i += 6) {
			const uint16_t *q = m->list + i;
			more = (m->gmask[q[0]] & m->gmask[q[1]] & m->gmask[q[2]] & m->gmask[q[4]] & 0xf) == 0;
		}
		if (more) {
			q1_soa_page(&pg->half[h], &m->at, &m->on, WARP_NV, split->n);
			q1_soa_to(&m->on, m->cpu, m->made, WARP_NV, split->n);
			memcpy(V->vptr + (6 + h) * mesh_floats + WARP_NV * WARP_VTX_FLOATS, m->made + WARP_NV * WARP_VTX_FLOATS,
			       (size_t)split->n * WARP_VTX_FLOATS * sizeof(float));
		}
		V->ncull[h] = q1_page_split(m->gmask, m->list, ncells, &V->page_edge[h], &V->page_in[h]);
		if (covers) { // those the frame holds nothing over come first
			uint16_t *in = m->list + V->ncull[h] + V->page_edge[h];
			V->page_free[h] = q1_cover_split(&held, in, V->page_in[h]);
		}
	}
	if (pic != NULL && (st->empty ? P->comp[keyed][3] : P->comp_inner[keyed][0]) != VK_NULL_HANDLE) {
		const struct q1d_stream_half *sh = &st->half[h];
		V->ninner[h] = warp_split_inner(m->imask, sh->place[2] > sh->place[0] && sh->place[3] > sh->place[1], m->list,
		                                V->ncull[h]);
		if (covers && P->comp[keyed][3] != VK_NULL_HANDLE) {
			V->nfree[h] = q1_cover_split(&held, m->list, V->ninner[h]);
		}
		if (sh->place[2] > sh->place[0] && sh->place[3] > sh->place[1] && P->comp_core[keyed][0] != VK_NULL_HANDLE &&
		    P->comp_core[keyed][1] != VK_NULL_HANDLE) {
			uint16_t *rest = m->list + V->ninner[h];
			V->ncore[h] = warp_split_core(m->imask, rest, V->ncull[h] - V->ninner[h]);
			V->ncfree[h] = st->empty ? V->ncore[h] : covers ? q1_cover_split(&held, rest, V->ncore[h]) : 0;
		}
	}
	memcpy(V->iptr + V->nidx * h, m->list, ncells * sizeof(uint16_t));
	V->nctrls[h] = 0;
	if (J->ctrls != NULL) {
		const float tan[4] = {D->tan_l[h], D->tan_r[h], D->tan_u[h], D->tan_d[h]};
		struct q1d_stream_half where = {.uv = {0, 0, 1, 1}};
		q1_ctrls_h(D->latest_frame.q, J->ctrls->q, tan, where.h);
		q1_soa_picture(&where, &m->at, &m->on, false, nv);
		V->nctrls[h] = q1_ctrls_cells(&m->on, J->ctrls->cells[h], (float)D->in_w, (float)D->in_h, split->idx, split->count, m->list);
		if (V->nctrls[h] > 0) {
			q1_ctrls_half(&m->on, h, nv);
			q1_soa_to(&m->on, m->cpu, m->made, 0, nv);
			memcpy(V->vptr + (8 + h) * mesh_floats, m->made, used);
			memcpy(V->iptr + V->nidx * (2 + h), m->list, V->nctrls[h] * sizeof(uint16_t));
		}
	}
}

//! The left half is made by a thread of its own while the vsync thread makes the right one: at 104 Hz a warp has 6 ms from its tick to its
//! commit, the GPU needs 4 to 5 of them, and the meshes one after the other 1.3 (2026-12-24)
static struct
{
	pthread_t thread;
	sem_t go, done;
	int state; //!< 0 not made yet, 1 runs, -1 cannot
	const struct warp_job *job;
} warp_helper;

static void *
warp_helper_func(void *ptr)
{
	(void)ptr;
	pthread_setname_np(pthread_self(), "Quest1 warp 2");
	struct sched_param sp = {.sched_priority = MDP_VSYNC_RT_PRIO};
	pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
	cpu_set_t big;
	CPU_ZERO(&big);
	for (int c = 4; c < 8; c++) {
		CPU_SET(c, &big);
	}
	pthread_setaffinity_np(pthread_self(), sizeof(big), &big);
	for (;;) {
		while (sem_wait(&warp_helper.go) != 0) {
		}
		warp_half(warp_helper.job, 1);
		sem_post(&warp_helper.done);
	}
	return NULL;
}

static void
warp_halves(const struct warp_job *job)
{
	if (warp_helper.state == 0) {
		lens_inverse_init(); // (a table of both)
		warp_helper.state = sem_init(&warp_helper.go, 0, 0) == 0 && sem_init(&warp_helper.done, 0, 0) == 0 &&
		                            pthread_create(&warp_helper.thread, NULL, warp_helper_func, NULL) == 0
		                        ? 1
		                        : -1;
	}
	warp_helper.job = job;
	if (warp_helper.state == 1) {
		sem_post(&warp_helper.go);
	}
	warp_half(job, 0);
	if (warp_helper.state == 1) {
		while (sem_wait(&warp_helper.done) != 0) {
		}
	} else {
		warp_half(job, 1);
	}
}

//! The cells of half h that show a panel read from its own texture (`pic`: the picture under it, or NULL), in the open pass. After the
//! head-locked overlays, whose pass of a frame without a picture draws every cell in their scissor: the layer leaves a panel out only when
//! none of them lies over it, but a turn of the head can bring the two together for a frame (2026-12-24: Remote Play's watching icon).
static void
warp_draw_page(struct mdp_target *t,
               VkCommandBuffer cmd,
               int h,
               const struct warp_pipes *P,
               const struct direct_page *page,
               const struct q1d_page_half *ph,
               const struct direct_buf *src,
               const struct direct_buf *pic,
               const struct direct_buf *room,
               const float lift[2])
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;
	const struct q1d_stream *st = &D->latest_frame.stream;
	if (V->page_edge[h] + V->page_in[h] == 0) {
		return;
	}
	const VkRect2D whole = {{0, 0}, {MDP_HALF, D->height}};
	vk->vkCmdSetScissor(cmd, 0, 1, &whole);
	vk->vkCmdBindIndexBuffer(cmd, V->ibuf, (VkDeviceSize)V->nidx * h * sizeof(uint16_t), VK_INDEX_TYPE_UINT16);
	VkDescriptorImageInfo ci[4] = {
	    {V->sampler, src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
	    {V->comp_sampler, pic != NULL ? pic->view : src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
	    {V->comp_sampler, page->view[V->page_level], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
	    {V->comp_sampler, room != NULL ? room->view : src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
	const bool keyed = pic != NULL && st->key >= 1 && st->key <= 6;
	VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = V->page_set[h],
	                          .descriptorCount = 4, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = ci};
	vk->vkUpdateDescriptorSets(vk->device, 1, &w, 0, NULL);
	struct warp_page_push pc = {.c = {.scale = {1, 1, 1, 2}, .post = {1, 1, 1, 0}, .fsize = {0, 0, lift[0], lift[1]}}};
	if (pic != NULL) {
		const struct q1d_stream_half *sh = &st->half[h];
		memcpy(pc.c.inside, sh->inside, sizeof(pc.c.inside));
		memcpy(pc.c.place, sh->place, sizeof(pc.c.place));
		memcpy(pc.c.tile, sh->tile, sizeof(pc.c.tile));
		for (int k = 0; k < 3; k++) {
			pc.c.scale[k] = st->scale[k];
			pc.c.post[k] = st->post[k];
		}
		pc.c.scale[3] = !st->srgb ? 0.0f : st->trivial ? 2.0f : 1.0f;
		pc.c.post[3] = st->floor_;
		memcpy(pc.c.key, (float[4]){st->key_lo, st->key_hi, st->key_min, (float)(st->key + (room != NULL ? 8u << h : 0u))}, sizeof(pc.c.key));
	}
	memcpy(pc.rect, ph->rect, sizeof(pc.rect));
	const VkDeviceSize mesh = WARP_VTX_FLOATS * WARP_ALL * sizeof(float);
	const VkDeviceSize off[3] = {(VkDeviceSize)h * mesh, (VkDeviceSize)(pic != NULL ? 4 + h : h) * mesh, (VkDeviceSize)(6 + h) * mesh};
	const VkBuffer bufs[3] = {V->vbuf, V->vbuf, V->vbuf};
	vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->page_pl, 0, 1, &V->page_set[h], 0, NULL);
	vk->vkCmdPushConstants(cmd, V->page_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
	vk->vkCmdBindVertexBuffers(cmd, 0, 3, bufs, off);
	const uint32_t at = V->ncull[h], in = at + V->page_edge[h];
	const uint32_t run[3][2] = {[WARP_PAGE_EDGE] = {at, V->page_edge[h]},
	                            [WARP_PAGE_FREE] = {in, V->page_free[h]},
	                            [WARP_PAGE_IN] = {in + V->page_free[h], V->page_in[h] - V->page_free[h]}};
	for (int k = 0; k < 3; k++) {
		if (run[k][1] > 0) {
			vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, P->page[pic == NULL ? 0 : !keyed ? 1 : st->baked ? 3 : 2][k]);
			vk->vkCmdDrawIndexed(cmd, run[k][1], 1, run[k][0], 0, 0);
		}
	}
}

//! The controllers' picture over half h, in the open pass, after everything else
static void
warp_draw_ctrls(struct mdp_target *t, VkCommandBuffer cmd, int h, const struct warp_pipes *P, const struct direct_buf *b, const float lift[2])
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;
	if (b == NULL || V->nctrls[h] == 0) {
		return;
	}
	const VkRect2D whole = {{0, 0}, {MDP_HALF, D->height}};
	const float half = 0.5f / (float)b->h; // (half a texel inside: the other eye's rows are next to them)
	const float pc[4] = {lift[0], lift[1], 0.5f * (float)h + half, 0.5f * (float)(h + 1) - half};
	const VkDeviceSize off = (VkDeviceSize)(8 + h) * WARP_VTX_FLOATS * WARP_ALL * sizeof(float);
	vk->vkCmdSetScissor(cmd, 0, 1, &whole);
	vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, P->ctrls);
	vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->ctrls_pl, 0, 1, &b->set, 0, NULL);
	vk->vkCmdPushConstants(cmd, V->ctrls_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), pc);
	vk->vkCmdBindVertexBuffers(cmd, 0, 1, &V->vbuf, &off);
	vk->vkCmdBindIndexBuffer(cmd, V->ibuf, (VkDeviceSize)V->nidx * (2 + h) * sizeof(uint16_t), VK_INDEX_TYPE_UINT16);
	vk->vkCmdDrawIndexed(cmd, V->nctrls[h], 1, 0, 0, 0);
}

//! Call with D->lock held, before the warp's submission: whether it has to wait for `done`, which gets the sync file `*fence` of something the
//! layer's queue still draws (the picture's copy, the controllers)
static bool
warp_fence_wait(struct mdp_target *t, int *fence, VkSemaphore done, uint32_t *count)
{
	struct vk_bundle *vk = &t->base.c->base.vk;
	if (*fence < 0) {
		return false;
	}
	struct pollfd p = {*fence, POLLIN, 0};
	if (poll(&p, 1, 0) != 0) {
		close_fd(fence);
		return false;
	}
	*count += 1;
	const VkImportSemaphoreFdInfoKHR ii = {.sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, .semaphore = done,
	                                       .flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
	                                       .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT, .fd = *fence};
	if (done != VK_NULL_HANDLE && vk->vkImportSemaphoreFdKHR(vk->device, &ii) == VK_SUCCESS) {
		*fence = -1; // (the driver's now)
		return true;
	}
	static int logged;
	if (logged++ < 2) {
		U_LOG_W("mdp: warp: a picture's sync file is not taken by the driver: waited for on the CPU");
	}
	(void)poll(&p, 1, 5);
	close_fd(fence);
	return false;
}

//! Call with D->lock held: draw the latest frame warped by `delta` into output set `o`. GPU time in ms.
static bool
warp_render(struct mdp_target *t, int o, const float *delta_top, const float *delta_bot, double *gpu_ms)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;
	struct direct_buf *src = D->buf[D->latest];
	if (!warp_settle(t, 0)) {
		return false; // the GPU still has the last warp (logged below): the panels keep what they show
	}
	warp_pages(t);
	// the darkest levels lifted (quest1_black_lift.h), or the pipelines without a trace of it
	const bool lifted = D->lift > 0 && warp_lift_ready(t);
	const struct warp_pipes *P = &V->pipes[lifted];
	const float lift[2] = {lifted ? D->lift : 0.0f, lifted ? q1_black_lift_inv_knee(D->lift) : 0.0f};
	for (int h = 0; h < 2; h++) {
		if (src[h].image == VK_NULL_HANDLE && !warp_import(t, &src[h], false)) {
			U_LOG_E("mdp: warp: cannot import the layer's buffer");
			return false;
		}
	}
	// the frame's head-locked overlays, if the layer drew them apart
	struct direct_buf *hud = D->latest_frame.hud >= 0 && P->hud != VK_NULL_HANDLE ? D->hud[D->latest_frame.hud] : NULL;
	uint32_t hud_halves = D->latest_frame.hud_halves;
	for (int h = 0; hud != NULL && h < 2; h++) {
		if (!(hud_halves & (1u << h))) {
			continue;
		}
		if (hud[h].ahb == NULL || (hud[h].image == VK_NULL_HANDLE && !warp_import(t, &hud[h], false))) {
			static int logged;
			if (logged++ < 4) {
				U_LOG_E("mdp: warp: no head-locked overlays' buffer %d/%d", D->latest_frame.hud, h);
			}
			hud = NULL;
			break;
		}
		// their set with the frame's buffer of this half (the last pass that read it has finished: warp_render waits)
		if (hud[h].combo == VK_NULL_HANDLE) {
			VkDescriptorSetAllocateInfo dai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
			                                   .descriptorPool = V->dpool, .descriptorSetCount = 1, .pSetLayouts = &V->hud_dsl};
			if (vk->vkAllocateDescriptorSets(vk->device, &dai, &hud[h].combo) != VK_SUCCESS) {
				hud[h].combo = VK_NULL_HANDLE;
				hud = NULL;
				break;
			}
		}
		VkDescriptorImageInfo ii[2] = {{V->sampler, src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		                               {V->hud_sampler, hud[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
		VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = hud[h].combo,
		                          .descriptorCount = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		                          .pImageInfo = ii};
		vk->vkUpdateDescriptorSets(vk->device, 1, &w, 0, NULL);
	}
	// Steam Link VR's picture, put under the frame (Q1D_FRAME's stream): one pass with the warp's, which vrcompositor's
	// distortion pass did before (2026-12-04)
	const struct q1d_stream *st = &D->latest_frame.stream;
	struct direct_buf *pics[2] = {NULL, NULL};
	for (int h = 0; h < 2 && st->buf >= 0 && P->comp[0][0] != VK_NULL_HANDLE; h++) {
		// (the surroundings of SteamVR's home: a buffer for each half, or none)
		const int32_t from = st->half[h].own_buf != 0 ? (int32_t)st->half[h].own_buf - 1 : st->buf;
		if (st->half[h].none || from < 0 || from >= Q1D_STREAM_BUFS) {
			continue;
		}
		struct direct_buf *b = &D->stream[from];
		if (b->ahb == NULL || (b->image == VK_NULL_HANDLE && !warp_import(t, b, false))) {
			static int logged;
			if (logged++ < 4) {
				U_LOG_E("mdp: warp: no stream buffer %d: the frame alone", from);
			}
			continue;
		}
		pics[h] = b;
	}
	int keyed = st->buf < 0 || st->key < 1 || st->key > 6 ? WARP_KEY_NONE : st->baked ? WARP_KEY_BAKED : WARP_KEYED;
	struct direct_buf *rooms[2] = {NULL, NULL}; // the room view behind the keyed picture, when the layer drew it apart
	for (int h = 0; h < 2 && keyed; h++) {
		const uint32_t from = st->half[h].room;
		struct direct_buf *b = pics[h] != NULL && from > Q1D_ROOM_BUFS_AT && from <= Q1D_STREAM_BUFS ? &D->stream[from - 1] : NULL;
		if (b != NULL && b->ahb != NULL && (b->image != VK_NULL_HANDLE || warp_import(t, b, false))) {
			rooms[h] = b;
		}
	}
	// (its room behind both eyes, and no colour work: what a room view over a stream is)
	if (keyed == WARP_KEY_BAKED && st->srgb && st->trivial && rooms[0] != NULL && rooms[1] != NULL && P->comp[WARP_KEY_PLAIN][0] != VK_NULL_HANDLE &&
	    P->comp[WARP_KEY_PLAIN][2] != VK_NULL_HANDLE && P->comp[WARP_KEY_PLAIN][3] != VK_NULL_HANDLE && P->comp_inner[WARP_KEY_PLAIN][0] != VK_NULL_HANDLE) {
		keyed = WARP_KEY_PLAIN;
	}
	// a panel of SteamVR's left out of the frame (quest1_page.h): read from its own texture, in the same pass
	const struct q1d_page *pg = &D->latest_frame.page;
	const struct direct_page *page = pg->place >= 1 && pg->place <= Q1D_PAGES && P->page[0][0] != VK_NULL_HANDLE &&
	                                         D->page[pg->place - 1].view[0] != VK_NULL_HANDLE
	                                     ? &D->page[pg->place - 1]
	                                     : NULL;
	// the controllers and their laser, left out of the frame
	struct direct_buf *ctrls = D->ctrls_show && P->ctrls != VK_NULL_HANDLE && D->lens ? &D->stream[D->ctrls.buf] : NULL;
	if (ctrls != NULL && (ctrls->ahb == NULL || (ctrls->image == VK_NULL_HANDLE && !warp_import(t, ctrls, false)))) {
		static int logged;
		if (logged++ < 4) {
			U_LOG_E("mdp: warp: cannot read the controllers' picture");
		}
		ctrls = NULL;
	}
	const size_t mesh_floats = WARP_VTX_FLOATS * WARP_ALL;
	// the head-locked overlays' mesh does not move: made once
	if (hud != NULL && (V->hud_mesh[0] != D->in_w || V->hud_mesh[1] != D->in_h)) {
		static uint16_t unused[WARP_ALL];
		static const float identity[4] = {0, 0, 0, 1};
		if (V->hud_cpu == NULL) {
			V->hud_cpu = malloc(2 * mesh_floats * sizeof(float));
		}
		if (V->hud_cpu == NULL) {
			hud = NULL;
		} else {
			for (int h = 0; h < 2; h++) {
				warp_build_mesh(D, h, identity, identity, V->hud_cpu + h * mesh_floats, unused);
			}
			memcpy(V->vptr + 2 * mesh_floats, V->hud_cpu, 2 * mesh_floats * sizeof(float));
			V->hud_mesh[0] = D->in_w, V->hud_mesh[1] = D->in_h;
		}
	}
	int64_t tm0 = os_monotonic_get_ns();
	const struct warp_job job = {
	    .D = D, .V = V, .P = P, .delta_top = delta_top, .delta_bot = delta_bot, .pics = {pics[0], pics[1]},
	    .pg = page != NULL ? pg : NULL, .page = page,
	    .ctrls = ctrls != NULL ? &D->ctrls : NULL,
	    .keyed = keyed,
	};
	warp_halves(&job);
	if (page != NULL) { // (the same for both eyes)
		const uint32_t was = V->page_level;
		V->page_level = q1_page_level(was, fmaxf(V->page_density[0], V->page_density[1]), pg->levels != 0 && page->view[1] != VK_NULL_HANDLE ? 2 : 1);
		static int logged;
		if (V->page_level != was && logged++ < 20) {
			U_LOG_W("mdp: warp: a panel of %ux%u, %.2f texels a pixel: its level %u is read", page->w, page->h,
			        fmaxf(V->page_density[0], V->page_density[1]), V->page_level);
		}
	}
	static int inner_logged;
	if (V->ninner[0] > 0 && !inner_logged++) {
		U_LOG_W("mdp: warp: Steam Link VR's picture: %u of %u cells drawn without the per-pixel tests", V->ninner[0] / 6,
		        V->ncull[0] / 6);
	}
	static int cull_logged;
	if (!cull_logged++) {
		U_LOG_W("mdp: warp: %u and %u of %u cells drawn whole, and %u and %u pieces at the lens' edge (the others show only the frame's black border)",
		        warp_split[0].whole / 6, warp_split[1].whole / 6, WARP_GRID * WARP_GRID, (warp_split[0].count - warp_split[0].whole) / 6,
		        (warp_split[1].count - warp_split[1].whole) / 6);
	}
	D->tick_mesh_ns = os_monotonic_get_ns() - tm0;
	D->stats.mesh_ms_sum += (double)D->tick_mesh_ns / 1e6;

	vk->vkResetCommandPool(vk->device, V->cpool, 0);
	VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
	                               .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
	VkCommandBuffer cmd = V->cmd;
	vk->vkBeginCommandBuffer(cmd, &bi);
	vk->vkCmdResetQueryPool(cmd, V->qp, 0, 2);
	vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, V->qp, 0);
	for (int h = 0; h < 2; h++) {
		VkImageMemoryBarrier ib = {
		    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		    .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
		    .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
		    .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, // the layer rendered it in another process
		    .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		    .image = src[h].image,
		    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
		};
		vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
		                         NULL, 0, NULL, 1, &ib);
		if (hud != NULL && (hud_halves & (1u << h))) {
			ib.image = hud[h].image;
			vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
			                         0, NULL, 0, NULL, 1, &ib);
		}
		struct direct_buf *pic = pics[h];
		if (pic != NULL && (h == 0 || pic != pics[0])) {
			ib.image = pic->image;
			vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
			                         0, NULL, 0, NULL, 1, &ib);
		}
		if (rooms[h] != NULL && (h == 0 || rooms[h] != rooms[0])) {
			ib.image = rooms[h]->image;
			vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
			                         0, NULL, 0, NULL, 1, &ib);
		}
		if (ctrls != NULL && h == 0) {
			ib.image = ctrls->image;
			vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
			                         0, NULL, 0, NULL, 1, &ib);
		}
		if (page != NULL && h == 0) { // (written by Steam's browser, another process, at any time: as vrcompositor reads it)
			ib.image = page->image;
			vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
			                         0, NULL, 0, NULL, 1, &ib);
		}
		const VkClearValue black = {.color = {.float32 = {0.0f, 0.0f, 0.0f, 1.0f}}};
		VkRenderPassBeginInfo rpbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		                              .renderPass = V->rp,
		                              .framebuffer = D->out[o][h].fb,
		                              .renderArea = {{0, 0}, {MDP_HALF, D->height}},
		                              .clearValueCount = 1,
		                              .pClearValues = &black};
		vk->vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
		VkViewport vp = {0, 0, (float)MDP_HALF, (float)D->height, 0, 1};
		VkRect2D sc = {{0, 0}, {MDP_HALF, D->height}};
		vk->vkCmdSetViewport(cmd, 0, 1, &vp);
		vk->vkCmdSetScissor(cmd, 0, 1, &sc);
		VkDeviceSize off = (VkDeviceSize)h * WARP_VTX_FLOATS * sizeof(float) * WARP_ALL;
		// the cells that show anything (warp_split); the head-locked overlays' pass draws them all, in its scissor
		vk->vkCmdBindIndexBuffer(cmd, V->ibuf, (VkDeviceSize)V->nidx * h * sizeof(uint16_t), VK_INDEX_TYPE_UINT16);
		const bool hud_h = hud != NULL && (hud_halves & (1u << h));
		// an empty frame (no eye pass: nothing over the picture): its buffer is not read. The head-locked overlays' variant
		// runs only in their scissor, drawn again there after the whole panel without them (below): over the whole
		// panel it read them in every pixel, and Remote Play's watching icon (a head-locked overlay shown for the whole
		// of a spectator session) took the warp from 4.35 to 7.3 ms a vsync, Monado below 72 fresh frames a second
		// (2026-12-16). The HUD pass of a frame without a picture cannot do it: it reads the frame alone.
		const int cvar = st->empty ? 2 : 0;
		VkPipeline cpipe = pic != NULL ? P->comp[keyed][cvar] : VK_NULL_HANDLE;
		if (cpipe != VK_NULL_HANDLE) {
			// the frame (the overlays), the picture under them, the head-locked overlays over them: one pass
			VkDescriptorImageInfo ci[4] = {
			    {V->sampler, src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			    {V->comp_sampler, pic->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			    {V->hud_sampler, hud_h ? hud[h].view : src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			    {V->comp_sampler, rooms[h] != NULL ? rooms[h]->view : src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
			VkWriteDescriptorSet cw = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = V->comp_set[h],
			                           .descriptorCount = 4, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			                           .pImageInfo = ci};
			vk->vkUpdateDescriptorSets(vk->device, 1, &cw, 0, NULL);
			const struct q1d_stream_half *sh = &st->half[h];
			struct warp_compose_push pc = {
			    .key = {st->key_lo, st->key_hi, st->key_min, (float)(st->key + (rooms[h] != NULL ? 8u << h : 0u))},
			    .scale = {st->scale[0], st->scale[1], st->scale[2], !st->srgb ? 0.0f : st->trivial ? 2.0f : 1.0f},
			    .post = {st->post[0], st->post[1], st->post[2], st->floor_},
			    .fsize = {(float)(src[h].w ? src[h].w : D->in_w), (float)(src[h].w ? src[h].h : D->in_h), lift[0], lift[1]},
			};
			memcpy(pc.inside, sh->inside, sizeof(pc.inside));
			memcpy(pc.place, sh->place, sizeof(pc.place));
			memcpy(pc.tile, sh->tile, sizeof(pc.tile));
			vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cpipe);
			vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->comp_pl, 0, 1, &V->comp_set[h], 0, NULL);
			vk->vkCmdPushConstants(cmd, V->comp_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
			VkDeviceSize coff[3] = {off, (VkDeviceSize)(4 + h) * mesh_floats * sizeof(float),
			                        hud_h ? (VkDeviceSize)(2 + h) * mesh_floats * sizeof(float) : off};
			VkBuffer cbufs[3] = {V->vbuf, V->vbuf, V->vbuf};
			vk->vkCmdBindVertexBuffers(cmd, 0, 3, cbufs, coff);
			if (V->nfree[h] > 0) { // the cells where the frame holds nothing: the picture alone (q1_cover_split)
				vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, P->comp[keyed][3]);
				vk->vkCmdDrawIndexed(cmd, V->nfree[h], 1, 0, 0, 0);
				vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cpipe);
			}
			if (V->ninner[h] > V->nfree[h]) { // the inner cells next, without the per-pixel tests (warp_split_inner)
				vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
				                      st->empty ? P->comp[keyed][3] : P->comp_inner[keyed][0]);
				vk->vkCmdDrawIndexed(cmd, V->ninner[h] - V->nfree[h], 1, V->nfree[h], 0, 0);
				vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cpipe);
			}
			if (V->ncore[h] > 0) { // those wholly in the sharp inset: it alone is read
				if (V->ncfree[h] > 0) {
					vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, P->comp_core[keyed][1]);
					vk->vkCmdDrawIndexed(cmd, V->ncfree[h], 1, V->ninner[h], 0, 0);
				}
				if (V->ncore[h] > V->ncfree[h]) {
					vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, P->comp_core[keyed][0]);
					vk->vkCmdDrawIndexed(cmd, V->ncore[h] - V->ncfree[h], 1, V->ninner[h] + V->ncfree[h], 0, 0);
				}
				vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cpipe);
			}
			const uint32_t outer = V->ninner[h] + V->ncore[h]; // the frame's edge, the picture's view's, the inset's
			if (V->ncull[h] > outer) {
				vk->vkCmdDrawIndexed(cmd, V->ncull[h] - outer, 1, outer, 0, 0);
			}
			VkRect2D csc;
			VkPipeline hpipe = P->comp[keyed][1];
			if (hud_h && hpipe != VK_NULL_HANDLE &&
			    warp_hud_scissor(D, h, V->hud_cpu + h * mesh_floats, D->latest_frame.hud_rect[h], &csc)) {
				vk->vkCmdSetScissor(cmd, 0, 1, &csc);
				// (an empty frame with head-locked overlays: its buffer holds what the eye's pass cleared it to)
				if (V->ninner[h] > 0 && P->comp_inner[keyed][1] != VK_NULL_HANDLE) {
					vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, P->comp_inner[keyed][1]);
					vk->vkCmdDrawIndexed(cmd, V->ninner[h], 1, 0, 0, 0);
					vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hpipe);
					if (V->ncull[h] > V->ninner[h]) {
						vk->vkCmdDrawIndexed(cmd, V->ncull[h] - V->ninner[h], 1, V->ninner[h], 0, 0);
					}
				} else {
					vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, hpipe);
					vk->vkCmdDrawIndexed(cmd, V->ncull[h], 1, 0, 0, 0);
				}
			}
			warp_draw_page(t, cmd, h, P, page, &pg->half[h], src, pic, rooms[h], lift);
			warp_draw_ctrls(t, cmd, h, P, ctrls, lift);
			vk->vkCmdEndRenderPass(cmd);
			continue;
		}
		vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, P->warp);
		vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->pl, 0, 1, &src[h].set, 0, NULL);
		if (lifted) {
			vk->vkCmdPushConstants(cmd, V->pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(lift), lift);
		}
		vk->vkCmdBindVertexBuffers(cmd, 0, 1, &V->vbuf, &off);
		vk->vkCmdDrawIndexed(cmd, V->ncull[h], 1, 0, 0, 0);
		VkRect2D hsc;
		if (hud != NULL && (hud_halves & (1u << h)) &&
		    warp_hud_scissor(D, h, V->hud_cpu + h * mesh_floats, D->latest_frame.hud_rect[h], &hsc)) {
			vk->vkCmdSetScissor(cmd, 0, 1, &hsc);
			vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, P->hud);
			vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->hud_pl, 0, 1, &hud[h].combo, 0, NULL);
			if (lifted) {
				vk->vkCmdPushConstants(cmd, V->hud_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(lift), lift);
			}
			VkDeviceSize hoff[2] = {off, (VkDeviceSize)(2 + h) * mesh_floats * sizeof(float)};
			VkBuffer hbufs[2] = {V->vbuf, V->vbuf};
			vk->vkCmdBindVertexBuffers(cmd, 0, 2, hbufs, hoff);
			vk->vkCmdDrawIndexed(cmd, V->nlist[h], 1, 0, 0, 0);
		}
		warp_draw_page(t, cmd, h, P, page, &pg->half[h], src, pic, rooms[h], lift);
		warp_draw_ctrls(t, cmd, h, P, ctrls, lift);
		vk->vkCmdEndRenderPass(cmd);
	}
	vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, V->qp, 1);
	vk->vkEndCommandBuffer(cmd);

	VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
	const VkPipelineStageFlags reads[2] = {VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT};
	VkSemaphore waits[2];
	uint32_t uncounted = 0;
	if (warp_fence_wait(t, &D->pic_fence, V->pic_done, &D->stats.pic_gpu_waits)) {
		waits[si.waitSemaphoreCount++] = V->pic_done;
	}
	if (ctrls != NULL && warp_fence_wait(t, &D->ctrls.fence, V->ctrls_done, &uncounted)) {
		waits[si.waitSemaphoreCount++] = V->ctrls_done;
	}
	si.pWaitSemaphores = waits;
	si.pWaitDstStageMask = reads;
	int64_t tw0 = os_monotonic_get_ns();
	vk_queue_lock(vk->main_queue);
	VkResult r = vk->vkQueueSubmit(vk->main_queue->queue, 1, &si, V->fence);
	vk_queue_unlock(vk->main_queue);
	if (r != VK_SUCCESS) {
		U_LOG_E("mdp: warp: vkQueueSubmit: %d", r);
		warp_check_lost(r);
		return false;
	}
	V->pending = true;
	bool done = warp_settle(t, 50 * U_TIME_1MS_IN_NS);
	D->tick_wait_ns = os_monotonic_get_ns() - tw0;
	D->stats.wait_ms_sum += (double)D->tick_wait_ns / 1e6;
	if (!done) {
		U_LOG_E("mdp: warp: the GPU did not finish in 50 ms");
		return false;
	}
	uint64_t ts[2];
	if (vk->vkGetQueryPoolResults(vk->device, V->qp, 0, 2, sizeof(ts), ts, sizeof(uint64_t),
	                              VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
		*gpu_ms = (double)(ts[1] - ts[0]) * vk->features.timestamp_period * 1e-6;
		D->tick_gpu_ms = *gpu_ms;
	}
	return true;
}

//! debug: `touch /tmp/quest1-snap-monado` writes what the next warped commit shows to /tmp/quest1-snap-monado.ppm
static void
warp_snapshot(struct mdp_direct *D, int o)
{
	if (!__atomic_load_n(&mdp_files.snap, __ATOMIC_RELAXED) || unlink(MDP_SNAP_TRIGGER) != 0) {
		return;
	}
	__atomic_store_n(&mdp_files.snap, 0, __ATOMIC_RELAXED);
	if (D->out[o][0].ubwc || D->out[o][1].ubwc) {
		U_LOG_W("mdp: snapshot of a UBWC buffer not supported");
		return;
	}
	uint32_t w = MDP_W, h = D->height;
	uint8_t *p[2];
	size_t size[2];
	for (int k = 0; k < 2; k++) {
		size[k] = (size_t)D->out[o][k].stride_px * 4 * h;
		p[k] = mmap(NULL, size[k], PROT_READ, MAP_SHARED, D->out[o][k].fd, 0);
	}
	FILE *f = p[0] != MAP_FAILED && p[1] != MAP_FAILED ? fopen("/tmp/quest1-snap-monado.ppm.tmp", "wb") : NULL;
	if (f) {
		fprintf(f, "P6\n%u %u\n255\n", w, h);
		uint8_t *row = malloc(w * 3);
		for (uint32_t y = 0; y < h; y++) {
			for (uint32_t x = 0; x < w; x++) {
				int k = x >= MDP_HALF;
				memcpy(row + x * 3, p[k] + (size_t)y * D->out[o][k].stride_px * 4 + (x - k * MDP_HALF) * 4, 3);
			}
			fwrite(row, 1, w * 3, f);
		}
		free(row);
		fclose(f);
		rename("/tmp/quest1-snap-monado.ppm.tmp", "/tmp/quest1-snap-monado.ppm");
		U_LOG_W("mdp: snapshot written");
	}
	for (int k = 0; k < 2; k++) {
		if (p[k] != MAP_FAILED) {
			munmap(p[k], size[k]);
		}
	}
}
