// quest1_pagecut: a big panel of SteamVR's (Steam's page on the dashboard) left out of the eyes, for Monado to read its texture itself.
// Part of quest1_scanout.c (included by it, after quest1_eyerect.c: one translation unit with quest1_compat.c).
//
// Why (2026-12-24, docs/performance.md): over a stream at 104 Hz vrcompositor and Monado took all of the GPU, and Steam's page moved
// 8 times a second. The page alone was ~2 ms of the frame's 9.6: drawn into both eyes (1.3 ms, all of it memory: a blended pixel is read
// and written), its part of them cleared before, and read again by the warp. It also lost its detail on the way: 1920 texels became
// ~750 pixels of the eye, spread again over ~1100 of the panel. Monado's warp, which writes every pixel anyway, now reads the page's own
// texture there (quest1_page.h), once.
//
// - The layer knows vrcompositor's draw by its fragment shader, and where it lies by its uniforms and its mesh. Inside of an upright
//   rectangle the page is not drawn; around it, its bent and smoothed edges are, as ever, by the same draw in four scissors.
// - Everything else of the frame is drawn as ever and laid over the page by Monado. What lies *behind* the page would show then, as
//   nothing of the page is in the depth buffer. All of it behind: that part of the eye is made transparent again when the page comes, or not
//   drawn when it comes after. Through the page, or of an unknown place: the frame, and those of a second after, have the page drawn whole.
//   2026-12-24, worn over a stream: a second panel, 2 m away, with a corner behind Steam's page had it drawn whole each time the
//   dashboard opened or a tab changed: 67 frames a second of 90, and the stream shook while the head turned.
// - The texture is the image vrcompositor made and gave Steam's browser to draw into; Monado makes the same image over the same memory.
//   Who writes it and when is as before: vrcompositor's draw read it at any time too.
// - The room view (the PC's picture keyed) is behind everything: no other case than the one above.
// - Whatever is not known (another mesh, a colour or opacity of its own, a page turned, a head-locked overlay over the page,
//   an older Monado) is drawn as SteamVR does. A head-locked overlay elsewhere is in nobody's way: Remote Play's watching icon is one, for
//   the whole of a session, and had every page drawn by SteamVR meanwhile (2026-12-24; quest1_page_hud.h).
// "drawpage" in /tmp/quest1-layer turns it off.

#include "quest1_appcopy.h"
#include "quest1_page.h"
#include "quest1_page_hud.h"
#include "quest1_page_ring.h"

#define QPG_IMGS 32
#define QPG_VIEWS 128
#define QPG_SETS 65536 //!< that many different sets were written: forgotten, and learnt again
#define QPG_PIXELS (1280u * 720u) //!< a smaller panel is not worth it
#define QPG_HOLD_NS 1000000000ull

static uint32_t qd_page_shown(uint32_t place); // quest1_display_vblank.c

static struct
{
	pthread_mutex_t lock;
	struct qpg_img
	{
		uint64_t img;
		VkDeviceMemory mem;
		uint32_t w, h;
		struct q1d_tex tex; //!< memory_size 0: its memory is not known
		struct q1_page_ring ring;
	} img[QPG_IMGS];
	uint64_t shown;    //!< the image the panel showed last, and when
	uint64_t shown_ns;
	struct
	{
		uint64_t view, img;
	} view[QPG_VIEWS];
	unsigned next_view;
	//! What a descriptor set's binding 9 holds: the two halves of the view's handle. (2026-12-25: a table of 1024 places, one a set. The set of a
	//! panel that stands still is written once, and any other set of its place took it: SteamVR's settings went back to vrcompositor 0.1 s
	//! after each of their pictures, and came to Monado again with the next one.)
	struct q1_sizes set;
	//! Q1D_PAGE's places
	struct
	{
		uint64_t img;   //!< 0: none
		uint32_t id;
		int sent_sock;  //!< Monado has it, on socket sent_sock - 1
		uint64_t used_ns;
		bool gone;      //!< Monado is to forget it
	} place[Q1D_PAGES];
	uint32_t next_id;
	struct q1d_page frame[QD_MAX_IMAGES]; //!< each image's frame's
	_Atomic uint64_t hold_ns;             //!< something that forbids it was seen
	struct
	{
		uint64_t ns;    //!< when, 0: never
		float u[136], mesh[4];
		bool curved;
	} last[2];                            //!< by eye, the last panel left out, as it was drawn
	float hud[2][4];                      //!< where the last frame had head-locked overlays, by eye (u0, v0, u1, v1)
	uint64_t hud_ns;                      //!< when
	_Atomic unsigned n_cut, n_whole, n_behind, n_held;
} qpg = {PTHREAD_MUTEX_INITIALIZER};

static _Atomic bool qpg_is_off; // (read with the others, qbd_off)

//! Something that forbids it was drawn: the panels are drawn whole for a while.
static void qpg_hold(void) { atomic_store(&qpg.hold_ns, now_ns()); }

// --- which texture a draw reads ---------------------------------------------------------------------------------------

//! Under qpg.lock.
static struct qpg_img *qpg_find(uint64_t img)
{
	for (int i = 0; i < QPG_IMGS && img; i++)
		if (qpg.img[i].img == img)
			return &qpg.img[i];
	return NULL;
}

//! vkCreateImage: an image that other programs get
static void qpg_note_image(VkImage img, const VkImageCreateInfo *ci)
{
	const VkExternalMemoryImageCreateInfo *ext = find_struct(ci->pNext, VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO);
	if (!qs_scene_w)
		return;
	pthread_mutex_lock(&qpg.lock);
	struct qpg_img *e = qpg_find((uint64_t)img); // (a handle used again)
	if (e)
		e->img = 0;
	if (ext && ext->handleTypes == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT && ci->imageType == VK_IMAGE_TYPE_2D &&
	    ci->tiling == VK_IMAGE_TILING_OPTIMAL && ci->samples == VK_SAMPLE_COUNT_1_BIT && ci->arrayLayers == 1 &&
	    (ci->format == VK_FORMAT_R8G8B8A8_SRGB || ci->format == VK_FORMAT_B8G8R8A8_SRGB) &&
	    ci->extent.width * ci->extent.height >= QPG_PIXELS) {
		for (int i = 0; i < QPG_IMGS; i++)
			if (!qpg.img[i].img) {
				qpg.img[i] = (struct qpg_img){(uint64_t)img, VK_NULL_HANDLE, ci->extent.width, ci->extent.height,
				                              {0, (uint32_t)ci->format, ci->mipLevels, ci->usage, ci->flags, 0, 0}, {0}};
				break;
			}
	}
	pthread_mutex_unlock(&qpg.lock);
}

//! vkAllocateMemory: the memory of one of them
static void qpg_note_memory(VkDeviceMemory mem, const VkMemoryAllocateInfo *ai)
{
	const VkMemoryDedicatedAllocateInfo *ded = find_struct(ai->pNext, VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
	const VkExportMemoryAllocateInfo *ex = find_struct(ai->pNext, VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO);
	if (!qs_scene_w || !ded || !ded->image || !ex || !(ex->handleTypes & VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT))
		return;
	pthread_mutex_lock(&qpg.lock);
	struct qpg_img *e = qpg_find((uint64_t)ded->image);
	if (e) {
		e->mem = mem;
		e->tex.memory_type = ai->memoryTypeIndex;
		e->tex.memory_size = ai->allocationSize;
	}
	pthread_mutex_unlock(&qpg.lock);
}

//! vkDestroyImage
static void qpg_forget_image(VkImage img)
{
	if (!qs_scene_w || !img)
		return;
	pthread_mutex_lock(&qpg.lock);
	struct qpg_img *e = qpg_find((uint64_t)img);
	if (e) {
		e->img = 0;
		for (int i = 0; i < Q1D_PAGES; i++)
			if (qpg.place[i].img == (uint64_t)img)
				qpg.place[i].gone = true;
	}
	pthread_mutex_unlock(&qpg.lock);
}

//! vkDestroyImageView
static void qpg_forget_view(VkImageView view)
{
	if (!qs_scene_w || !view)
		return;
	pthread_mutex_lock(&qpg.lock);
	for (int i = 0; i < QPG_VIEWS; i++)
		if (qpg.view[i].view == (uint64_t)view)
			qpg.view[i].view = 0;
	pthread_mutex_unlock(&qpg.lock);
}

//! vkCreateImageView
static void qpg_note_view(VkImageView view, const VkImageViewCreateInfo *ci)
{
	if (!qs_scene_w)
		return;
	pthread_mutex_lock(&qpg.lock);
	for (int i = 0; i < QPG_VIEWS; i++)
		if (qpg.view[i].view == (uint64_t)view)
			qpg.view[i].view = 0;
	const struct qpg_img *e = qpg_find((uint64_t)ci->image);
	if (e && ci->subresourceRange.baseMipLevel == 0 && (uint32_t)ci->format == e->tex.format) {
		// a free place, else the oldest one's (until 2026-12-24 always that: a page that stays open lost its own way after 128 more)
		unsigned i = 0;
		while (i < QPG_VIEWS && qpg.view[i].view)
			i++;
		if (i == QPG_VIEWS)
			i = qpg.next_view++ % QPG_VIEWS;
		qpg.view[i].view = (uint64_t)view;
		qpg.view[i].img = (uint64_t)ci->image;
	}
	pthread_mutex_unlock(&qpg.lock);
}

//! vkUpdateDescriptorSets
static void qpg_note_writes(uint32_t n, const VkWriteDescriptorSet *w)
{
	if (!qs_scene_w)
		return;
	for (uint32_t i = 0; i < n; i++) {
		if (w[i].dstBinding != 9 || w[i].descriptorType != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || !w[i].descriptorCount)
			continue;
		pthread_mutex_lock(&qpg.lock);
		if (qpg.set.n >= QPG_SETS) {
			free(qpg.set.e);
			qpg.set = (struct q1_sizes){0};
		}
		const uint64_t view = (uint64_t)w[i].pImageInfo[0].imageView;
		q1_sizes_put(&qpg.set, (uint64_t)w[i].dstSet, (uint32_t)view, (uint32_t)(view >> 32));
		pthread_mutex_unlock(&qpg.lock);
	}
}

//! vkCmdPipelineBarrier: vrcompositor is about to draw the half-size level of one of them, and the smaller ones from it
static void qpg_note_levels(uint32_t n, const VkImageMemoryBarrier *b)
{
	if (!qs_scene_w)
		return;
	for (uint32_t i = 0; i < n; i++) {
		if (b[i].newLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL || b[i].subresourceRange.baseMipLevel != 1)
			continue;
		pthread_mutex_lock(&qpg.lock);
		struct qpg_img *e = qpg_find((uint64_t)b[i].image);
		if (e)
			e->ring.made++;
		pthread_mutex_unlock(&qpg.lock);
	}
}

//! Under qpg.lock: the panel shows this image now. Whether its half-size level is as new as its full size
static bool qpg_shown(struct qpg_img *e)
{
	const uint64_t t = now_ns();
	const struct qpg_img *was = qpg.shown != e->img && t - qpg.shown_ns < 100000000ull ? qpg_find(qpg.shown) : NULL;
	qpg.shown = e->img;
	qpg.shown_ns = t;
	return q1_ring_shown(&e->ring, was && was->w == e->w && was->h == e->h);
}

//! Under qpg.lock: the image that `set` has at binding 9, if it is one of those.
static struct qpg_img *qpg_of_set(uint64_t set)
{
	uint32_t lo, hi;
	if (!q1_sizes_get(&qpg.set, set, &lo, &hi))
		return NULL;
	const uint64_t view = (uint64_t)hi << 32 | lo;
	for (int i = 0; i < QPG_VIEWS; i++)
		if (qpg.view[i].view && qpg.view[i].view == view)
			return qpg_find(qpg.view[i].img);
	return NULL;
}

//! The texture that `set` has at binding 9 (a controller's: quest1_ctrls.c), 0: not known
static uint64_t qpg_view_of(uint64_t set)
{
	uint32_t lo, hi;
	pthread_mutex_lock(&qpg.lock);
	const bool have = set && q1_sizes_get(&qpg.set, set, &lo, &hi);
	pthread_mutex_unlock(&qpg.lock);
	return have ? (uint64_t)hi << 32 | lo : 0;
}

//! Under qpg.lock: the place of an image Monado has and can read, -1 (and it is given one, for a later frame).
static int qpg_place(const struct qpg_img *e)
{
	const uint64_t t = now_ns();
	int old = 0;
	for (int i = 0; i < Q1D_PAGES; i++) {
		if (qpg.place[i].img == e->img && !qpg.place[i].gone) {
			qpg.place[i].used_ns = t;
			return qpg.place[i].sent_sock && qd_page_shown((uint32_t)i) == qpg.place[i].id ? i : -1;
		}
		if (qpg.place[i].used_ns < qpg.place[old].used_ns)
			old = i;
	}
	if (t - qpg.place[old].used_ns < QPG_HOLD_NS)
		return -1; // (more panels at once than places)
	qpg.place[old] = (typeof(qpg.place[0])){.img = e->img, .id = ++qpg.next_id, .used_ns = t};
	return -1;
}

// --- the draws --------------------------------------------------------------------------------------------------------

//! How far in front of the eye the box lo..hi is, with a draw's uniforms: its middle, and its nearest corner
static void qpg_depth(const float *u, const float lo[3], const float hi[3], struct q1_page_other *o)
{
	const float *M = u, *V = u + 16;
	float z = V[11], half = 0;
	for (int r = 0; r < 3; r++)
		z += V[8 + r] * M[r * 4 + 3];
	for (int k = 0; k < 3; k++) {
		const float a = V[8] * M[k] + V[9] * M[4 + k] + V[10] * M[8 + k]; // (the eye's depth along this side of the box)
		z += a * 0.5f * (lo[k] + hi[k]);
		half += fabsf(a) * 0.5f * (hi[k] - lo[k]);
	}
	o->mid = -z;
	o->near = -z - half;
}

//! The panel of a draw of n indices with the uniforms u, `mesh` its texture coordinates by its position. False: not one to leave out
static bool qpg_panel(const float *u, const float mesh[4], bool curved, struct q1d_page_half *p)
{
	const uint32_t *i = (const uint32_t *)(const void *)u;
	for (int k = 96; k < 100; k++) // its colour and opacity
		if (u[k] != 1)
			return false;
	// not decoded, not turned, not its luma, its alpha read, premultiplied, not as a mask, its edges smoothed by its own texture
	if (u[120] != 0 || (curved && u[125] != 0) || i[127] || i[128] || !i[129] || i[130] || u[134] != 0)
		return false;
	// the mesh's own transform: a scale, and moves (the flat panels' vertex shader has none)
	static const float one[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	const float *m3 = curved ? u + 48 : one;
	if (m3[1] || m3[2] || m3[4] || m3[6] || m3[8] || m3[9] || m3[11] || m3[12] || m3[13] || m3[14] || m3[15] != 1)
		return false;
	const struct q1_page_draw d = {
	    .model = u, .view = u + 16, .proj = u + 32,
	    .sy = m3[5], .ty = m3[7], .sx = m3[0], .tx = m3[3],
	    .curved = curved, .radius = u[121], .span = u[122], .start = u[123],
	    .ax = mesh[0], .bx = mesh[1], .ay = mesh[2], .by = mesh[3],
	    .uv0 = {u[104], u[105]}, .uv1 = {u[106], u[107]},
	};
	return q1_page_make(&d, (int)qs_scene_w, (int)qs_scene_h, p);
}

//! Whether a head-locked overlay lies over this part of the eye: Monado draws those in a pass of their own, that knows nothing of the page
static bool qpg_hud_over(int eye, const float rect[4])
{
	pthread_mutex_lock(&qpg.lock);
	const float *h = qpg.hud[eye & 1];
	const bool over = qpg.hud_ns && now_ns() - qpg.hud_ns < QPG_HOLD_NS && q1_hud_over_page(h, rect);
	static bool logged;
	if (over && !logged) {
		logged = true;
		LOG("page: a head-locked overlay (%.2f %.2f %.2f %.2f) lies over the panel (%.2f %.2f %.2f %.2f): SteamVR draws it\n", h[0], h[1],
		    h[2], h[3], rect[0], rect[1], rect[2], rect[3]);
	}
	pthread_mutex_unlock(&qpg.lock);
	return over;
}

//! The page's part that is not drawn, in pixels: two inside of its rectangle, for the taps at its edge (Monado counts on it: Q1_PAGE_JOIN)
static struct qhr qpg_hole(const struct q1d_page_half *p)
{
	const float w = (float)qs_scene_w, h = (float)qs_scene_h;
	return (struct qhr){(int)ceilf(p->rect[0] * w) + 2, (int)ceilf(p->rect[1] * h) + 2, (int)floorf(p->rect[2] * w) - 2,
	                    (int)floorf(p->rect[3] * h) - 2};
}

//! In the open pass over `area` of the eye: what was drawn behind the panel goes, inside of the part that Monado shows
static void qpg_clear(VkCommandBuffer cb, const struct qhr *o, VkRect2D area, const float (*part)[4], unsigned n)
{
	struct device *d = device_of(cb);
	static PFN_vkCmdClearAttachments clear;
	if (!clear)
		clear = (PFN_vkCmdClearAttachments)d->gdpa(d->handle, "vkCmdClearAttachments");
	const int ax1 = area.offset.x + (int)area.extent.width, ay1 = area.offset.y + (int)area.extent.height;
	VkClearRect r[QPG_CLEARS];
	uint32_t nr = 0;
	for (unsigned k = 0; k < n && k < QPG_CLEARS; k++) {
		// (not a pixel more: what lies in front of the panel may be right beside it)
		const float w = (float)qs_scene_w, h = (float)qs_scene_h;
		const struct qhr q = {(int)(part[k][0] * w), (int)(part[k][1] * h), (int)ceilf(part[k][2] * w), (int)ceilf(part[k][3] * h)};
		const int x0 = q.x0 > o->x0 ? q.x0 : o->x0, y0 = q.y0 > o->y0 ? q.y0 : o->y0;
		const int x1 = q.x1 < o->x1 ? q.x1 : o->x1, y1 = q.y1 < o->y1 ? q.y1 : o->y1;
		const int l = x0 > area.offset.x ? x0 : area.offset.x, t = y0 > area.offset.y ? y0 : area.offset.y;
		const int e = x1 < ax1 ? x1 : ax1, b = y1 < ay1 ? y1 : ay1;
		if (e > l && b > t)
			r[nr++] = (VkClearRect){{{l, t}, {(uint32_t)(e - l), (uint32_t)(b - t)}}, 0, 1};
	}
	const VkClearAttachment none = {VK_IMAGE_ASPECT_COLOR_BIT, 0, {.color = {.float32 = {0, 0, 0, 0}}}};
	if (nr)
		clear(cb, 1, &none, nr, r);
}

//! The whole cells that it empties, added to `gone`
static void qpg_gone(const struct qhr *hole, const float (*part)[4], unsigned n, struct qer_cells *gone)
{
	const int w = (int)qs_scene_w, h = (int)qs_scene_h;
	for (unsigned k = 0; k < n; k++) {
		const int x0 = (int)ceilf(part[k][0] * (float)w), y0 = (int)ceilf(part[k][1] * (float)h);
		const int x1 = (int)(part[k][2] * (float)w), y1 = (int)(part[k][3] * (float)h);
		const struct qhr r = {((x0 > hole->x0 ? x0 : hole->x0) + 31) / 32 * 32, ((y0 > hole->y0 ? y0 : hole->y0) + 31) / 32 * 32,
		                      (x1 < hole->x1 ? x1 : hole->x1) / 32 * 32, (y1 < hole->y1 ? y1 : hole->y1) / 32 * 32};
		qer_add(gone, r, w, h);
	}
}

//! Before a draw `o` (NULL: not known where) with the uniforms of s, in an eye that holds things already: the panel is not there yet, but it was
//! in the last frame, and it stays where it is in the room. When all there is so far lies behind it, its part is made transparent now, and what
//! comes in front of it stays (2026-12-24: the room view is behind everything, and any controller over the page had it drawn whole).
static void qpg_ahead(VkCommandBuffer cb, const typeof(qs_cbst[0]) *s, const struct q1_page_other *o, struct qer_cells *gone)
{
	if (!o || !s->have_u || !s->nother || s->nother > QPG_OTHERS || s->pg_nahead || s->pg_none || s->pg_place || s->pg_would || qpg_is_off)
		return;
	float u[136], mesh[4];
	pthread_mutex_lock(&qpg.lock);
	const typeof(qpg.last[0]) *was = &qpg.last[s->eye & 1];
	const bool lately = was->ns && now_ns() - was->ns < 100000000ull, curved = was->curved;
	memcpy(u, was->u, sizeof(u));
	memcpy(mesh, was->mesh, sizeof(mesh));
	pthread_mutex_unlock(&qpg.lock);
	struct q1d_page_half p;
	memcpy(u + 16, s->u + 16, 32 * sizeof(float)); // (this frame's view and projection)
	if (!lately || !qpg_panel(u, mesh, curved, &p))
		return;
	float part[4], clear[QPG_CLEARS][4];
	unsigned n = 0;
	if (q1_page_other_is(&p, o, part) == Q1_PAGE_OVER_HIDDEN || !q1_page_fits(&p, s->other, s->nother, clear, QPG_CLEARS, &n) || !n)
		return; // (one more behind it, or nothing to clear)
	const struct qhr hole = qpg_hole(&p);
	qpg_clear(cb, &hole, s->area, (const float(*)[4])clear, n);
	qpg_gone(&hole, (const float(*)[4])clear, n, gone);
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	if (e) {
		memcpy(e->pg_ahead, p.rect, sizeof(e->pg_ahead));
		e->pg_nahead = s->nother;
	}
	pthread_mutex_unlock(&qs_cbst_lock);
}

//! The panel's part no larger than what was made transparent ahead: around it, it is drawn. False: too little is left
static bool qpg_within(struct q1d_page_half *p, const float r[4])
{
	p->rect[0] = fmaxf(p->rect[0], r[0]), p->rect[1] = fmaxf(p->rect[1], r[1]);
	p->rect[2] = fminf(p->rect[2], r[2]), p->rect[3] = fminf(p->rect[3], r[3]);
	return (p->rect[2] - p->rect[0]) * (float)qs_scene_w >= 200 && (p->rect[3] - p->rect[1]) * (float)qs_scene_h >= 120;
}

//! A draw of the frame's own, `o` (NULL: not known where), in the eye's passes that Monado puts over another picture. True: it is a panel
//! left out inside of p->rect, or something that such a panel hides there; qpg_draw, which comes next, draws what is around.
static bool qpg_cut(VkCommandBuffer cb, const typeof(qs_cbst[0]) *s, const struct q1_page_other *o, bool indexed, const float *mesh, bool curved,
                    struct q1d_page_half *p, struct qer_cells *gone)
{
	// (not where the eye's own buffer holds SteamVR's surroundings, drawn into the frame while the head moves: opaque, they would lie
	// over the page, whose inside showed the sky; review, 2026-12-24)
	const bool over = s->compose || s->bd_mode != QBD_FRAME;
	const bool one = over && s->pg_place == 0 && !s->pg_would && o && indexed && mesh && !s->pg_none && s->nother <= QPG_OTHERS;
	bool cut = false, would = false;
	float clear[QPG_CLEARS][4];
	unsigned nclear = 0;
	int place = -1;
	if (one && !qpg_is_off) {
		const char *name = qd_pipeline_name((VkPipeline)s->pipe);
		if (name && strcmp(name, "distort_geom_ps.spv") == 0 && qpg_panel(s->u, mesh, curved, p)) {
			would = true;
			if (qpg_hud_over(s->eye, p->rect))
				qpg_hold();
		}
		if (would && ns_since(&qpg.hold_ns) <= QPG_HOLD_NS)
			atomic_fetch_add(&qpg.n_held, 1);
		// held: drawn whole, but what is drawn after it is looked at all the same, or the page went away for a frame each second
		if (would && ns_since(&qpg.hold_ns) > QPG_HOLD_NS) {
			would = false;
			float part[4];
			const unsigned na = s->pg_nahead;
			cut = !na || qpg_within(p, s->pg_ahead);
			for (unsigned k = 0; k < na && cut; k++) // (behind it still, and gone from there)
				cut = q1_page_other_is(p, &s->other[k], part) != Q1_PAGE_OVER_MIXED;
			cut = cut && q1_page_fits(p, s->other + na, s->nother - na, clear, QPG_CLEARS, &nclear);
			if (!cut)
				atomic_fetch_add(&qpg.n_behind, 1);
			pthread_mutex_lock(&qpg.lock);
			struct qpg_img *e = cut ? qpg_of_set(s->set0) : NULL;
			place = e && e->tex.memory_size ? qpg_place(e) : -1;
			struct q1d_page *f = &qpg.frame[s->idx];
			cut = place >= 0 && (f->place == 0 || f->place == (uint32_t)place + 1);
			if (cut) {
				typeof(qpg.last[0]) *was = &qpg.last[s->eye & 1];
				was->ns = now_ns();
				was->curved = curved;
				memcpy(was->u, s->u, sizeof(was->u));
				memcpy(was->mesh, mesh, sizeof(was->mesh));
				f->place = (uint32_t)place + 1;
				f->levels = qpg_shown(e);
				f->half[s->eye] = *p;
			}
			pthread_mutex_unlock(&qpg.lock);
			atomic_fetch_add(cut ? &qpg.n_cut : &qpg.n_whole, 1);
		}
	}
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	if (e && cut) {
		e->pg_place = place + 1;
		e->pg_half = *p;
		e->pg_draw = true;
		e->pg_nclear = nclear;
		const struct qhr hole = qpg_hole(p);
		qpg_gone(&hole, (const float(*)[4])clear, nclear, gone);
		memcpy(e->pg_clear, clear, sizeof(e->pg_clear));
	} else if (e && would) {
		e->pg_would = true;
		e->pg_half = *p;
	} else if (e && !o) {
		e->pg_none = true;
	} else if (e && e->nother < QPG_OTHERS) {
		e->other[e->nother++] = *o;
	} else if (e) {
		e->nother = QPG_OTHERS + 1; // (too many to look at)
	}
	pthread_mutex_unlock(&qs_cbst_lock);
	if (cut || !(s->pg_place || s->pg_would))
		return cut;
	// after the panel
	float part[4];
	const enum q1_page_over is = o ? q1_page_other_is(&s->pg_half, o, part) : Q1_PAGE_OVER_MIXED;
	if (is == Q1_PAGE_OVER_HIDDEN && indexed) {
		if (!s->pg_place)
			return false; // (the panel is drawn whole: its depth hides it)
		*p = s->pg_half;
		pthread_mutex_lock(&qs_cbst_lock);
		e = qs_cbst_get(cb, false);
		if (e)
			e->pg_draw = true;
		pthread_mutex_unlock(&qs_cbst_lock);
		return e != NULL;
	}
	if (is != Q1_PAGE_OVER_NOT) { // it shows through in this frame, and the next ones have the panel drawn
		atomic_store(&qpg.hold_ns, now_ns());
		atomic_fetch_add(&qpg.n_behind, 1);
	}
	return false;
}

//! The panel's draw, or that of something behind it, around the part that Monado shows. False: not one.
static bool qpg_draw(VkCommandBuffer cb, uint32_t n, uint32_t ic, uint32_t fi, int32_t vo, uint32_t fin, PFN_vkCmdDrawIndexed next)
{
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool on = e && e->pg_draw;
	if (e)
		e->pg_draw = false;
	const struct q1d_page_half p = on ? e->pg_half : (struct q1d_page_half){{0}};
	const VkRect2D was = on ? e->scissor : (VkRect2D){{0, 0}, {0, 0}};
	const unsigned nclear = on ? e->pg_nclear : 0;
	float clear[QPG_CLEARS][4];
	if (nclear) {
		memcpy(clear, e->pg_clear, sizeof(clear));
		e->pg_nclear = 0;
	}
	const VkRect2D area = on ? e->area : (VkRect2D){{0, 0}, {0, 0}};
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!on)
		return false;
	static PFN_vkCmdSetScissor scissor;
	if (!scissor)
		scissor = (PFN_vkCmdSetScissor)device_of(cb)->gdpa(device_of(cb)->handle, "vkCmdSetScissor");
	const struct qhr o = qpg_hole(&p);
	const int w = (int)qs_scene_w, h = (int)qs_scene_h, x0 = o.x0, y0 = o.y0, x1 = o.x1, y1 = o.y1;
	const VkRect2D r[4] = {{{0, 0}, {(uint32_t)w, (uint32_t)y0}},
	                       {{0, y1}, {(uint32_t)w, (uint32_t)(h - y1)}},
	                       {{0, y0}, {(uint32_t)x0, (uint32_t)(y1 - y0)}},
	                       {{x1, y0}, {(uint32_t)(w - x1), (uint32_t)(y1 - y0)}}};
	const VkRect2D whole = {{0, 0}, {(uint32_t)w, (uint32_t)h}}, all = was.extent.width ? was : whole;
	if (nclear)
		qpg_clear(cb, &o, area, (const float(*)[4])clear, nclear);
	for (int k = 0; k < 4; k++) { // (in the scissor it had)
		const int l = r[k].offset.x > all.offset.x ? r[k].offset.x : all.offset.x;
		const int t = r[k].offset.y > all.offset.y ? r[k].offset.y : all.offset.y;
		const int e1 = r[k].offset.x + (int)r[k].extent.width, a1 = all.offset.x + (int)all.extent.width;
		const int e2 = r[k].offset.y + (int)r[k].extent.height, a2 = all.offset.y + (int)all.extent.height;
		const VkRect2D s = {{l, t}, {(uint32_t)((e1 < a1 ? e1 : a1) - l), (uint32_t)((e2 < a2 ? e2 : a2) - t)}};
		if ((e1 < a1 ? e1 : a1) <= l || (e2 < a2 ? e2 : a2) <= t)
			continue;
		scissor(cb, 0, 1, &s);
		next(cb, n, ic, fi, vo, fin);
	}
	scissor(cb, 0, 1, &all);
	return true;
}

// --- to Monado --------------------------------------------------------------------------------------------------------

//! Swapchain image idx gets a frame.
static void qpg_reserved(int idx)
{
	if (idx < 0 || idx >= QD_MAX_IMAGES)
		return;
	pthread_mutex_lock(&qpg.lock);
	memset(&qpg.frame[idx], 0, sizeof(qpg.frame[idx]));
	pthread_mutex_unlock(&qpg.lock);
}

//! A new connection to Monado, which mostly gets the old one's number: the textures go again.
static void qpg_mon_connected(void)
{
	pthread_mutex_lock(&qpg.lock);
	for (int i = 0; i < Q1D_PAGES; i++)
		qpg.place[i].sent_sock = 0;
	pthread_mutex_unlock(&qpg.lock);
}

//! qs_mon_present, sc->mutex held: the panel left out of image idx's frame. The textures go first, once each.
static void qpg_frame_locked(struct qd_swapchain *sc, uint32_t idx, struct q1d_msg *f)
{
	pthread_mutex_lock(&qpg.lock);
	if (f->hud) { // (for the next frames: this one is drawn)
		for (int h = 0; h < 2; h++) {
			if (f->hud & (0x100u << h))
				memcpy(qpg.hud[h], f->hud_rect[h], sizeof(qpg.hud[h]));
			else
				memset(qpg.hud[h], 0, sizeof(qpg.hud[h]));
		}
		qpg.hud_ns = now_ns();
	}
	for (uint32_t i = 0; i < Q1D_PAGES; i++) {
		typeof(qpg.place[0]) *pl = &qpg.place[i];
		const struct qpg_img *e = pl->gone ? NULL : qpg_find(pl->img);
		if (!pl->id || (e && pl->sent_sock == sc->mon_sock + 1))
			continue;
		struct q1d_msg m;
		memset(&m, 0, sizeof(m));
		m.type = Q1D_PAGE;
		m.index = i;
		m.stream.buf = -1;
		union
		{
			struct cmsghdr h;
			char b[CMSG_SPACE(sizeof(int))];
		} c;
		memset(&c, 0, sizeof(c));
		struct iovec io = {&m, sizeof(m)};
		struct msghdr mh = {.msg_iov = &io, .msg_iovlen = 1};
		int fd = -1;
		if (e) {
			static PFN_vkGetMemoryFdKHR get;
			if (!get)
				get = (PFN_vkGetMemoryFdKHR)device_of(sc->device)->gdpa(sc->device, "vkGetMemoryFdKHR");
			const VkMemoryGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, e->mem,
			                                 VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
			if (!get || get(sc->device, &gi, &fd) != VK_SUCCESS || fd < 0) {
				pl->sent_sock = sc->mon_sock + 1; // (never ready: drawn as ever)
				continue;
			}
			m.width = e->w;
			m.height = e->h;
			m.tex = e->tex;
			m.tex.id = pl->id;
			mh.msg_control = &c;
			mh.msg_controllen = sizeof(c);
			c.h = (struct cmsghdr){.cmsg_len = CMSG_LEN(sizeof(int)), .cmsg_level = SOL_SOCKET, .cmsg_type = SCM_RIGHTS};
			memcpy(CMSG_DATA(&c.h), &fd, sizeof(fd));
		}
		const bool ok = sendmsg(sc->mon_sock, &mh, MSG_NOSIGNAL) == (ssize_t)sizeof(m);
		if (fd >= 0)
			close(fd);
		if (e)
			pl->sent_sock = ok ? sc->mon_sock + 1 : 0;
		else
			*pl = (typeof(qpg.place[0])){0};
		if (e && ok)
			LOG("page: a panel's texture (%ux%u, format %u) goes to Monado\n", e->w, e->h, e->tex.format);
	}
	if (qpg.frame[idx].place)
		f->page = qpg.frame[idx];
	pthread_mutex_unlock(&qpg.lock);
}

//! Logged with the backdrop's statistics.
static void qpg_stats(void)
{
	const unsigned c = atomic_exchange(&qpg.n_cut, 0), w = atomic_exchange(&qpg.n_whole, 0), b = atomic_exchange(&qpg.n_behind, 0);
	const unsigned h = atomic_exchange(&qpg.n_held, 0);
	if (c || w || h)
		LOG("page: of the eyes of 5 s, %u left it to Monado, %u had it drawn, %u more for a second after (%u: something through it)\n", c, w, h, b);
}
