// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_edge_fill.c: what a head turn uncovers beyond the render takes the render's edge (quest1_warp_edge.h), as bright as it is, and the panel ends where it
// does with the head still (quest1_warp_split.h). The warp's committed shaders over flat gray pictures, the head turned by up to 5 degrees since the
// frame, both eyes: a frame of vrcompositor's, a game's picture and a stream's under it (quest1_warp_soa.h's own fill), one of a game whose picture is a small
// part of a larger texture between bright neighbours, one that is late, the home's surroundings, the room view, a panel's cells. Whatever the turn,
// all of the panel has to be what it is with the head still: gray up to the lens' edge, the same pixels black beyond it. Then a picture with something in it, the
// head still: as the grid gives it whole. Then a game's picture that is later and later: the black never comes or goes at once.
// Build: gcc -std=gnu11 -O2 test_edge_fill.c -o test_edge_fill -lm -ldl
#include <stdio.h>
#if !defined(__linux__) || !__has_include(<vulkan/vulkan.h>)
int
main(void)
{
	printf("no Vulkan headers here: skipped\n");
	return 0;
}
#else
#include "test_warp_gpu.h"

#include "quest1_compose_spv.h"
#include "quest1_page_spv.h"
#include "quest1_warp_soa.h"
#include "quest1_warp_spv.h"

#define GRAY 150
#define NEXT 250 // beside a picture, in the same buffer

//! Where a picture lies in its buffer: w x h pixels, of which each half's x, y, pw, ph; the pixels `rows` above and below repeat its edge
struct place
{
	uint32_t w, h;
	uint32_t at[2][4], rows;
};

static const struct scene
{
	const char *name;
	bool frame, pic, room, fill, empty;
	uint32_t consts; // quest1_compose_spv.h's constants 0 to 7
	struct place in;
	float late;      // degrees that the head turned to the same side between the picture and the frame
} scenes[] = {
    {"vrcompositor's frame", .frame = true},
    {"a panel's cells", .frame = true},
    {"a game's picture", .pic = true, .fill = true, .in = {1216, 2704, {{0, 4, 1216, 1344}, {0, 1356, 1216, 1344}}, 4}},
    {"a small game's, a part of its texture", .pic = true, .fill = true, .in = {960, 1072, {{240, 4, 480, 528}, {240, 540, 480, 528}}, 0}},
    {"a late game's", .pic = true, .fill = true, .in = {1216, 2704, {{0, 4, 1216, 1344}, {0, 1356, 1216, 1344}}, 4}, .late = 4},
    {"a stream's picture", .pic = true, .fill = true, .in = {1024, 4096, {{0, 1024, 1024, 1024}, {0, 0, 1024, 1024}}, 0}},
    {"a stream's under an empty frame", .pic = true, .fill = true, .empty = true, .consts = 4,
     .in = {1024, 4096, {{0, 1024, 1024, 1024}, {0, 0, 1024, 1024}}, 0}},
    {"the home's surroundings", .pic = true, .in = {1216, 1344, {{0, 0, 1216, 1344}, {0, 0, 1216, 1344}}, 0}},
    {"the room view", .room = true, .consts = 1 | 32 | 128, .in = {1216, 1344, {{0, 0, 1216, 1344}, {0, 0, 1216, 1344}}, 0}},
};
#define SCENES ((int)(sizeof(scenes) / sizeof(scenes[0])))

static VkImageView
flat(uint32_t w, uint32_t h, int gray, int alpha)
{
	VkImage img;
	VkImageView v = image(w, h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &img);
	for (uint32_t i = 0; i < w * h; i++) {
		memset(up + 4 * i, gray, 3);
		up[4 * i + 3] = (uint8_t)alpha;
	}
	fill(img, upload, w, h);
	return v;
}

//! The picture's buffer for half `half`: gray where it is, bright elsewhere
static VkImageView
buffer_of(const struct place *p, int half)
{
	VkImage img;
	VkImageView v = image(p->w, p->h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &img);
	memset(up, NEXT, p->w * p->h * 4);
	const uint32_t *a = p->at[half];
	for (uint32_t y = a[1] - p->rows; y < a[1] + a[3] + p->rows; y++) {
		memset(up + 4 * (y * p->w + a[0]), GRAY, 4 * a[2]);
	}
	for (uint32_t i = 0; i < p->w * p->h; i++) {
		up[4 * i + 3] = 255;
	}
	fill(img, upload, p->w, p->h);
	return v;
}

//! The picture's place for Monado (quest1_compose.c, qmc_half_params): drawn with the head turned by so many degrees from the frame's
static void
half_of(const struct place *p, int half, float yaw, float pitch, struct q1d_stream_half *sh)
{
	const float *a = (const float[4]){(float)p->at[half][0], (float)p->at[half][1], (float)p->at[half][2], (float)p->at[half][3]};
	const float w = (float)p->w, h = (float)p->h;
	memset(sh, 0, sizeof(*sh));
	sh->uv[0] = a[0] / w, sh->uv[1] = a[1] / h, sh->uv[2] = (a[0] + a[2]) / w, sh->uv[3] = (a[1] + a[3]) / h;
	for (int k = 0; k < 2; k++) {
		sh->inside[k] = 0.5f * (sh->uv[k] + sh->uv[k + 2]), sh->inside[k + 2] = 0.5f * (sh->uv[k + 2] - sh->uv[k]);
	}
	const float l = eye_l[half], r = eye_r[half], u = eye_u, d = eye_d;
	const float ray[3][3] = {{0.5f * (r - l), 0, 0}, {0, 0.5f * (u - d), 0}, {0.5f * (r + l), 0.5f * (u + d), -1}}; // of x, y and 1
	float m[9];
	rotation(yaw, pitch, 0, m);
	for (int k = 0; k < 3; k++) {
		float e[3];
		for (int c = 0; c < 3; c++) {
			e[c] = m[3 * c] * ray[k][0] + m[3 * c + 1] * ray[k][1] + m[3 * c + 2] * ray[k][2];
		}
		sh->h[3 * k] = (2 * e[0] + (r + l) * e[2]) / (r - l);
		sh->h[3 * k + 1] = (2 * e[1] + (u + d) * e[2]) / (u - d);
		sh->h[3 * k + 2] = -e[2];
	}
}

//! With something in every pixel and the head still, the cut grid against the whole one: a frame of vrcompositor's is the same, and a picture under a frame
//! is where the frame would be. (In the whole grid's cells across the lens' edge it was drawn out: their outer corners' places were clamped to
//! the picture, and all between them with it.) Returns how many are not
static int
still_as_whole(VkShaderModule cvs, VkShaderModule cfs, VkShaderModule wvs, VkShaderModule wfs, bool say)
{
	static const struct place in = {EW, EH, {{0, 0, EW, EH}, {0, 0, EW, EH}}, 0};
	VkImage img;
	const VkImageView v = image(EW, EH, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &img), clear = flat(EW, EH, 0, 0);
	for (int i = 0; i < EW * EH * 4; i++) { // waves of 20 to 90 pixels
		const float x = (float)(i / 4 % EW), y = (float)(i / 4 / EW), c = (float)(i % 4);
		up[i] = i % 4 == 3 ? 255 : (uint8_t)(128 + 60 * sinf(x / (3 + c) + y / 15) + 50 * cosf(y / (4 + c) - x / 9));
	}
	fill(img, upload, EW, EH);
	const VkPipeline pipes[2] = {pipeline(wvs, wfs, 1, 0), pipeline(cvs, cfs, 3, 0)};
	int fails = 0;
	for (int h = 0; h < 2; h++) {
		static float at[ALL * 8], under[ALL * 8];
		static uint8_t frame[W * H * 4];
		static struct q1_split none; // every cell of the grid whole, each vertex where the warp had it: those that show the render clamped to it
		static float whole[ALL * 8];
		static struct q1_soa a, o;
		const struct q1_split *split = mesh(h, 0, 0, 0, at);
		q1_split_none(&none, (const float(*)[6])grid_dirs[h]);
		for (int i = 0; i < none.n; i++) {
			const float l = eye_l[h], w = eye_r[h] - l, *d = grid_dirs[h][i < NV ? i : NV - 1];
			const bool seen = q1_warp_edge_seen(d[2], d[3], l, eye_r[h], eye_d, eye_u);
			whole[8 * i] = none.x[i], whole[8 * i + 1] = none.y[i];
			for (int k = 0; k < 3; k++) {
				whole[8 * i + 2 + 2 * k] = q1_warp_edge_fill((d[2 * k] - l) / w, seen, 0.5f / EW);
				whole[8 * i + 3 + 2 * k] = q1_warp_edge_fill((eye_u - d[2 * k + 1]) / (eye_u - eye_d), seen, 0.5f / EH);
			}
		}
		int off[4], most[4];
		for (int way = 0; way < 4; way++) { // the frame, whole and cut; the picture, whole and cut
			const struct q1_split *s = way & 1 ? split : &none;
			const float *places = way & 1 ? at : whole;
			const int nv = s->n;
			struct q1d_stream_half sh;
			half_of(&in, h, 0, 0, &sh);
			soa_of(places, nv, &a);
			q1_soa_picture(&sh, &a, &o, true, nv);
			q1_soa_store(s, &o, under, 0, nv);
			memcpy(verts, places, (size_t)nv * 8 * sizeof(float));
			memcpy(verts + 8 * ALL, under, (size_t)nv * 8 * sizeof(float));
			memcpy(idx, s->idx, sizeof(s->idx));
			bind(0, border, way < 2 ? v : clear), bind(1, edged, v), bind(2, edged, clear), bind(3, edged, clear);
			float pc[32] = {0.5f, 0.5f, 0.5f, 0.5f, [16] = 1, 1, 1, 2, 1, 1, 1, 0, EW, EH};
			if (way < 2) {
				memset(pc, 0, sizeof(pc));
			}
			const struct run r = {pipes[way >> 1], 0, s->count};
			draw(&r, 1, pc, 0);
			if (way == 0) {
				memcpy(frame, out, sizeof(frame));
			}
			off[way] = most[way] = 0;
			for (int i = 0; i < W * H * 4; i++) {
				const int d = abs(out[i] - frame[i]);
				off[way] += d > (way < 2 ? 1 : 8), most[way] = d > most[way] ? d : most[way];
			}
		}
		// (the picture's last pixel is a little inside of the frame's, and fades in another way)
		const bool bad = off[1] > 0 || off[3] > off[2] / 2;
		fails += bad;
		if (bad || say) {
			fprintf(stderr, "the head still, %s eye: a frame's values that the cut grid changes: %d (by %d at most); a picture's that are not where the frame's are: %d, %d with the whole grid\n",
			        h ? "left" : "right", off[1], most[1], off[3], off[2]);
		}
	}
	return fails;
}

//! A game's picture drawn for a head further and further from the frame's, half a degree at a time: how much of the panel goes black at once, at
//! most. Returns how many of the ways to turn have more than a thirtieth of it
static int
late_and_later(VkPipeline pipe, VkImageView nothing, bool say)
{
	static const struct place in = {EW, EH, {{0, 0, EW, EH}, {0, 0, EW, EH}}, 0};
	bind(0, border, nothing), bind(1, edged, buffer_of(&in, 0)), bind(2, edged, nothing), bind(3, edged, nothing);
	int fails = 0;
	for (int way = 0; way < 4; way++) {
		static float at[ALL * 8], under[ALL * 8];
		static struct q1_soa a, o;
		const struct q1_split *split = mesh(0, 0, 0, 0, at);
		const int nv = split->n;
		soa_of(at, nv, &a);
		memcpy(idx, split->idx, sizeof(split->idx));
		for (int m = 0; m < 3; m++) {
			memcpy(verts + m * 8 * ALL, at, sizeof(at));
		}
		int was = -1, still = 0, most = 0, last = 0;
		float from = -1, at_most = 0;
		for (float g = 0; g <= 40; g += g < 12 ? 6 : g < 22 ? 0.5f : 9) {
			struct q1d_stream_half sh;
			half_of(&in, 0, way == 0 ? g : way == 1 ? -g : 0, way == 2 ? g : way == 3 ? -g : 0, &sh);
			q1_soa_picture(&sh, &a, &o, true, nv);
			q1_soa_store(split, &o, under, 0, nv);
			memcpy(verts + 8 * ALL, under, sizeof(under));
			float pc[32] = {[16] = 1, 1, 1, 2, 1, 1, 1, 0, EW, EH};
			memcpy(pc, sh.inside, sizeof(sh.inside));
			const struct run r = {pipe, 0, split->count};
			draw(&r, 1, pc, 0);
			int black = 0;
			for (int i = 0; i < W * H; i++) {
				black += out[4 * i + 1] <= 2;
			}
			still = g == 0 ? black : still;
			from = from < 0 && black > still + 500 ? g : from;
			const int step = was < 0 ? 0 : abs(black - was);
			if (g > 12 && g <= 22 && step > most) {
				most = step, at_most = g;
			}
			was = black, last = black - still;
		}
		const bool bad = most > W * H / 30 || from < 12.5f || last < W * H / 20;
		fails += bad;
		if (bad || say) {
			fprintf(stderr, "a game's picture, late by a turn to side %d: black from %.2f degrees, %.1f %% of the panel within half a degree at most (at %.2f), %.0f %% at 40\n", way,
			        (double)from, 100.0 * most / (W * H), (double)at_most, 100.0 * last / (W * H));
		}
	}
	return fails;
}

int
main(int argc, char **argv)
{
	(void)argv;
	if (!gpu_open()) {
		return 0;
	}
	const VkImageView solid = flat(EW, EH, GRAY, 255), nothing = flat(EW, EH, 0, 0), room = flat(EW, EH / 2, GRAY, 255);
	const VkShaderModule cvs = module(q1_compose_vert_spv, sizeof(q1_compose_vert_spv)), cfs = module(q1_compose_frag_spv, sizeof(q1_compose_frag_spv));
	const VkShaderModule wvs = module(q1_warp_vert_spv, sizeof(q1_warp_vert_spv)), wfs = module(q1_warp_frag_spv, sizeof(q1_warp_frag_spv));
	const VkShaderModule pfs = module(q1_page_frag_spv, sizeof(q1_page_frag_spv));
	static const float turns[][3] = {{0, 0, 0}, {0.5f, 0, 0}, {-0.5f, 0, 0}, {2, 0, 0}, {-2, 0, 0}, {5, 0, 0}, {-5, 0, 0}, {0, 0.5f, 0}, {0, -0.5f, 0},
	                                 {0, 2, 0}, {0, -2, 0}, {0, 5, 0}, {0, -5, 0}, {3, 4, 0}, {-3.5f, 3.5f, 2}, {1, -1, 5}};
	int fails = 0, run = 0;
	for (int s = 0; s < SCENES; s++) {
		const struct scene *S = &scenes[s];
		const VkPipeline pipe = s == 0 ? pipeline(wvs, wfs, 1, 0) : s == 1 ? pipeline(cvs, pfs, 3, 2) : pipeline(cvs, cfs, 3, S->consts);
		for (int h = 0; h < 2; h++) {
			static float at[ALL * 8], under[ALL * 8];
			static uint8_t first[W * H * 4]; // the head still
			const VkImageView pic = S->pic ? buffer_of(&S->in, h) : nothing;
			bind(0, border, S->frame ? solid : nothing), bind(1, edged, pic), bind(2, edged, solid), bind(3, edged, room);
			for (unsigned t = 0; t < sizeof(turns) / sizeof(turns[0]); t++) {
				static struct q1_soa a, o;
				const float yaw = turns[t][0], pitch = turns[t][1], far = fabsf(yaw) + fabsf(pitch);
				struct q1d_stream_half sh = {.inside = {0.5f, 0.5f, 0.5f, 0.5f}};
				const struct q1_split *split = mesh(h, yaw, pitch, turns[t][2], at);
				const int nv = split->n;
				memcpy(under, at, sizeof(at));
				if (S->pic || S->room) {
					half_of(&S->in, h, far > 0 ? S->late * yaw / far : 0, far > 0 ? S->late * pitch / far : 0, &sh);
					soa_of(at, nv, &a);
					q1_soa_picture(&sh, &a, &o, S->fill, nv);
					q1_soa_store(split, &o, under, 0, nv);
				}
				memcpy(verts, at, sizeof(at));
				memcpy(verts + 8 * ALL, under, sizeof(at));
				memcpy(verts + 2 * 8 * ALL, at, sizeof(at));
				float pc[32] = {[15] = S->room ? (float)(2 + (8 << h)) : 0, 1, 1, 1, 2, 1, 1, 1, 0, EW, EH, 0, 0, 0.4f, 0.4f, 0.6f, 0.6f};
				memcpy(pc, sh.inside, sizeof(sh.inside));
				if (s < 2) { // (the frame's shader: no lift; a panel's: nothing under it)
					memset(pc, 0, 16 * sizeof(float));
				}
				memcpy(idx, split->idx, sizeof(split->idx));
				const struct run r = {pipe, 0, split->count};
				draw(&r, 1, pc, 0);

				// each colour of each pixel, against the head still; and there: gray, black, or the last pixel of a colour
				if (t == 0) {
					memcpy(first, out, sizeof(first));
				}
				int gray = 0, black = 0, end = 0, dim = 0, gone = 0, lit = 0;
				for (int i = 0; i < W * H * 4; i++) {
					if (i % 4 == 3) {
						continue;
					}
					const int was = first[i], now = out[i];
					gray += was >= GRAY - 3 && was <= GRAY + 3, black += was <= 2, end += was > 2 && was < GRAY - 3;
					dim += abs(now - was) > 3 && now > 2 && was > 2, gone += now <= 2 && was > 5, lit += was <= 2 && now > 5;
				}
				run++;
				const bool bad = dim || gone || lit || gray < 5000000 || black < 100000 || end > 30000;
				fails += bad;
				if (bad || argc > 1) {
					fprintf(stderr, "%s, %s eye, turned %.1f %.1f %.1f: of %d values gray with the head still, %d black and %d between, %d are another gray now, %d gone black, %d of the black lit\n",
					        S->name, h ? "left" : "right", (double)yaw, (double)pitch, (double)turns[t][2], gray, black, end, dim, gone, lit);
				}
			}
		}
	}
	fails += still_as_whole(cvs, cfs, wvs, wfs, argc > 1);
	fails += late_and_later(pipeline(cvs, cfs, 3, 0), nothing, argc > 1);
	if (fails) {
		fprintf(stderr, "edge fill: %d of %d pictures are wrong\n", fails, run);
		return 1;
	}
	printf("edge fill: %d pictures, each as bright up to the same edge\n", run);
	return 0;
}
#endif
