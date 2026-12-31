// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_warp_half.c: warp_half as it stands in comp_window_mdp_warp_render.c, which makes one panel's vertices and lists of cells for each vsync, with
// plain memory in the place of Vulkan's: tests/test_warp_mesh.py takes it out of its file (Q1_REAL_HALF). For the scenes that a warp has: every cell is
// drawn once, and each vertex of a cell has the places that the functions for one vertex give. With arguments it is a bench of it instead, for the
// headset's CPU (docs/direct-scanout.md): test_warp_half CPU TIMES, each scene's time for one half.
#ifndef Q1_REAL_HALF
#error "built by tests/test_warp_mesh.py"
#endif
#include Q1_REAL_HALF

#include <time.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c) && fails++ < 10) \
			printf("%s:%d: %s (%s)\n", __FILE__, __LINE__, #c, scene); \
	} while (0)
static const char *scene = "";

static struct mdp_direct D = {.lens = true, .in_w = 1216, .in_h = 1344, .height = 1600, .tan_l = {-0.9004f, -1.2799f}, .tan_r = {1.2799f, 0.9004f},
                              .tan_u = {1.0724f, 1.0724f}, .tan_d = {-1.3270f, -1.3270f}};
static struct direct_vk V;

static double
now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e6 + (double)t.tv_nsec * 1e-3;
}

static int
by_time(const void *a, const void *b)
{
	const double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

static int
by_cell(const void *a, const void *b)
{
	return memcmp(a, b, 6 * sizeof(uint16_t));
}

static void
quat(float yaw, float pitch, float q[4])
{
	const float k = 3.14159265f / 360, a = sinf(yaw * k), b = cosf(yaw * k), c = sinf(pitch * k), d = cosf(pitch * k);
	q[0] = b * c, q[1] = a * d, q[2] = -a * c, q[3] = b * d;
}

//! Steam's page as wide as in its usual place: it reaches the lens' edge
static bool
page_of(int h, struct q1d_page_half *p)
{
	const float tl = D.tan_l[h], tr = D.tan_r[h], tu = D.tan_u[h], td = D.tan_d[h], c = cosf(0.05f), s = sinf(0.05f), big = 2.6f;
	const float view[16] = {c, 0, s, 0, 0, 1, 0, 0, -s, 0, c, 0, 0, 0, 0, 1};
	const float model[16] = {big, 0, 0, 0.1f, 0, big, 0, -0.1f, 0, 0, big, -1.6f, 0, 0, 0, 1};
	const float proj[16] = {2 / (tr - tl), 0, (tr + tl) / (tr - tl), 0, 0, 2 / (tu - td), (tu + td) / (tu - td), 0, 0, 0, -1, -0.1f, 0, 0, -1, 0};
	const struct q1_page_draw d = {.model = model, .view = view, .proj = proj, .sy = 0.5625f, .sx = 1, .curved = true, .radius = 1.2f,
	                               .span = 1 / 1.2f, .start = 0.5f / 1.2f, .ax = 0.5f, .bx = 1, .ay = 0.5f, .by = 1, .uv0 = {0, 1}, .uv1 = {1, 0}};
	return q1_page_make(&d, 1216, 1344, p);
}

//! What warp_half made for half h, looked at vertex by vertex
static void
check(const struct warp_job *J, int h)
{
	const struct q1_split *s = &warp_split[h];
	const size_t mesh = WARP_VTX_FLOATS * WARP_ALL;
	const float *frame = V.vptr + h * mesh, *pic = V.vptr + (4 + h) * mesh, *page = V.vptr + (6 + h) * mesh, *ctrls = V.vptr + (8 + h) * mesh;
	const uint16_t *list = V.iptr + V.nidx * h;
	static uint16_t a[Q1_SPLIT_CELLS * 6], b[Q1_SPLIT_CELLS * 6];
	CHECK(V.nlist[h] == s->count && V.ncull[h] + V.page_edge[h] + V.page_in[h] == s->count && s->count > s->whole);
	memcpy(a, list, s->count * sizeof(*a)), memcpy(b, s->idx, s->count * sizeof(*b));
	qsort(a, s->count / 6, 6 * sizeof(*a), by_cell), qsort(b, s->count / 6, 6 * sizeof(*b), by_cell);
	CHECK(memcmp(a, b, s->count * sizeof(*a)) == 0);
	const struct q1d_stream_half *sh = &D.latest_frame.stream.half[h];
	for (uint32_t i = 0; i < s->count; i++) {
		const int n = list[i];
		const float *f = frame + 8 * n;
		CHECK(f[0] == s->x[n] && f[1] == s->y[n]);
		for (int k = 0; k < 3; k++) {
			const float u = f[2 + 2 * k], v = f[3 + 2 * k], x = 2 * u - 1, y = 1 - 2 * v;
			CHECK(u > -0.05f && u < 1.05f && v > -0.05f && v < 1.05f);
			if (J->pics[h] != NULL) { // (nothing here is far enough for the fill's end)
				const float *m = sh->h, w = x * m[2] + y * m[5] + m[8], t = sh->own_buf ? -10 : 1.0f / 1024;
				const float pu = q1_warp_picture_fill(0.5f + 0.5f * (x * m[0] + y * m[3] + m[6]) / w, t, 1e9f);
				const float pv = q1_warp_picture_fill(0.5f - 0.5f * (x * m[1] + y * m[4] + m[7]) / w, t, 1e9f);
				CHECK(fabsf(pic[8 * n + 2 + 2 * k] - pu) < 1e-5f && fabsf(pic[8 * n + 3 + 2 * k] - pv) < 1e-5f && pic[8 * n] == s->x[n]);
			}
			if (i >= V.ncull[h]) {
				float uv[2];
				CHECK(q1_page_uv(&J->pg->half[h], u, v, uv, NULL));
				CHECK(fabsf(page[8 * n + 2 + 2 * k] - uv[0]) < 2e-4f && fabsf(page[8 * n + 3 + 2 * k] - uv[1]) < 2e-4f);
			}
		}
	}
	int cut = 0; // pieces with some of the page
	for (uint32_t i = 0; J->pg != NULL && i < s->count; i += 6) {
		uint8_t m = 0xff;
		for (int k = 0; k < 5; k++) {
			m &= q1_page_mask(frame + 8 * list[i + k] + 2, J->pg->half[h].rect, 1216, 1344);
			cut += k == 0 && i >= V.ncull[h] && list[i] >= s->cuts;
		}
		CHECK(i < V.ncull[h] ? (m & 0xf) != 0 : (m & 0xf) == 0 && (i >= V.ncull[h] + V.page_edge[h]) == (m >> 4 & 1));
	}
	CHECK(J->pg == NULL || (cut > 0 && V.page_in[h] > 1200 && V.page_density[h] > 0.5f && V.page_density[h] < 3));
	CHECK((J->ctrls != NULL) == (V.nctrls[h] > 0));
	for (uint32_t i = 0; i < V.nctrls[h]; i++) {
		const int n = V.iptr[V.nidx * (2 + h) + i];
		CHECK(n < s->n && ctrls[8 * n] == s->x[n] && ctrls[8 * n + 5] > 0.5f * (float)h - 0.05f && ctrls[8 * n + 5] < 0.5f * (float)h + 0.55f);
	}
}

int
main(int argc, char **argv)
{
	const int times = argc > 2 ? atoi(argv[2]) : 1;
	if (argc > 1) {
		cpu_set_t c;
		CPU_ZERO(&c);
		CPU_SET(atoi(argv[1]), &c);
		if (sched_setaffinity(0, sizeof(c), &c) != 0) {
			perror("the CPU");
		}
	}
	static struct warp_pipes P;
	V.vptr = aligned_alloc(64, (size_t)10 * WARP_VTX_FLOATS * WARP_ALL * sizeof(float));
	V.nidx = Q1_SPLIT_CELLS * 6, V.iptr = aligned_alloc(64, 4 * V.nidx * sizeof(uint16_t));
	memset(V.vptr, 0x7f, (size_t)10 * WARP_VTX_FLOATS * WARP_ALL * sizeof(float));
	for (int i = 0; i < 4; i++) {
		for (int k = 0; k < 4; k++) {
			P.comp[i][k] = &P, P.comp_inner[i][k & 1] = &P, P.comp_core[i][k & 1] = &P;
		}
	}
	const struct direct_buf pic = {0, 1216, 1344};
	const struct direct_page page = {1920, 1080};
	lens_inverse_init();
	static const char *names[5] = {"the home with Steam's page", "a game, the menu closed", "a stream with Steam's page", "a game and two controllers", "a frame alone"};
	double *took = malloc((size_t)times * sizeof(double));
	for (int s = 0; s < 5; s++) {
		scene = names[s];
		struct q1d_stream *st = &D.latest_frame.stream;
		struct q1d_page pg = {.place = 1};
		struct direct_ctrls ctrls = {.q = {0, 0.004f, 0, 1}};
		memset(st, 0, sizeof(*st));
		D.latest_frame.q[3] = 1;
		st->buf = s == 4 ? -1 : 0, st->empty = s == 1 || s == 3, st->srgb = st->trivial = 1;
		for (int h = 0; h < 2; h++) {
			struct q1d_stream_half *sh = &st->half[h];
			memcpy(sh->h, (const float[9]){1, 0.002f, 0.01f, -0.002f, 1, 0.005f, 0.02f, -0.01f, 1}, sizeof(sh->h));
			sh->uv[2] = sh->uv[3] = 1, sh->inside[0] = sh->inside[1] = sh->inside[2] = sh->inside[3] = 0.5f, sh->own_buf = s == 0 ? 6 : 0;
			if (s == 2) {
				memcpy(sh->place, (const float[4]){0.3f, 0.3f, 0.7f, 0.7f}, sizeof(sh->place));
				memcpy(sh->tile, (const float[4]){0, 0.5f, 0.5f, 1}, sizeof(sh->tile));
			}
			for (int y = 12; y < 33; y++) { // drawn into: around the page, and its bar
				sh->cells[y] = y < 14 || y > 28 ? 0x3ffffff0ull : 0x30000030ull;
			}
			sh->ncover = 200;
			for (int y = 20; y < 27; y++) {
				ctrls.cells[h][y] = 0x3e000f80ull;
			}
			if (!page_of(h, &pg.half[h])) {
				printf("no such panel\n");
				return 1;
			}
		}
		for (int i = 0; i < times; i++) {
			float a[4], b[4];
			const float turn = 1 + 0.5f * sinf((float)i * 0.01f);
			quat(turn, 0.3f, a), quat(turn * 1.1f, 0.33f, b);
			const struct direct_buf *under = s == 4 ? NULL : &pic;
			const struct warp_job job = {.D = &D, .V = &V, .P = &P, .delta_top = a, .delta_bot = b, .pics = {under, under},
			                             .pg = s == 0 || s == 2 ? &pg : NULL, .page = &page, .ctrls = s == 3 ? &ctrls : NULL};
			const double from = now();
			warp_half(&job, 0);
			warp_half(&job, 1);
			took[i] = (now() - from) / 2;
			if (times == 1) {
				check(&job, 0);
				check(&job, 1);
			}
		}
		if (times > 1) {
			qsort(took, (size_t)times, sizeof(double), by_time);
			printf("%-28s one half: %6.1f us median, %6.1f best, %6.1f p90\n", scene, took[times / 2], took[0], took[times * 9 / 10]);
		}
	}
	free(took);
	if (!fails && times == 1) {
		printf("test_warp_half: all checks passed\n");
	}
	return fails != 0;
}
