// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_edge_fill.c: what a head turn uncovers beyond the render takes the render's edge (quest1_warp_edge.h), as bright as it is. The warp's
// committed shaders over flat gray pictures, the head turned to each of the four sides by up to 5 degrees since the frame, both eyes: a frame of
// vrcompositor's, a game's picture and a stream's under it (quest1_warp_soa.h's own fill), one of a game whose picture is a small part of a
// larger texture between bright neighbours, one that is late, the home's surroundings, the room view, a panel's cells. Every place that the
// panel shows of the render with the head still has to stay that gray; where it does not, what lies beyond the render stays black.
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
	static const float turns[][2] = {{0, 0}, {0.5f, 0}, {-0.5f, 0}, {2, 0}, {-2, 0}, {5, 0}, {-5, 0}, {0, 0.5f}, {0, -0.5f}, {0, 2}, {0, -2}, {0, 5}, {0, -5}};
	int fails = 0, run = 0;
	all_cells(idx);
	for (int s = 0; s < SCENES; s++) {
		const struct scene *S = &scenes[s];
		const VkPipeline pipe = s == 0 ? pipeline(wvs, wfs, 1, 0) : s == 1 ? pipeline(cvs, pfs, 3, 2) : pipeline(cvs, cfs, 3, S->consts);
		for (int h = 0; h < 2; h++) {
			static float still[NV * 8], at[NV * 8], under[NV * 8];
			const VkImageView pic = S->pic ? buffer_of(&S->in, h) : nothing;
			bind(0, border, S->frame ? solid : nothing), bind(1, edged, pic), bind(2, edged, solid), bind(3, edged, room);
			mesh(h, 0, 0, 0, still);
			for (unsigned t = 0; t < sizeof(turns) / sizeof(turns[0]); t++) {
				static struct q1_soa a, o;
				const float yaw = turns[t][0], pitch = turns[t][1], far = fabsf(yaw) + fabsf(pitch);
				struct q1d_stream_half sh = {.inside = {0.5f, 0.5f, 0.5f, 0.5f}};
				mesh(h, yaw, pitch, 0, at);
				memcpy(under, at, sizeof(at));
				if (S->pic || S->room) {
					half_of(&S->in, h, far > 0 ? S->late * yaw / far : 0, far > 0 ? S->late * pitch / far : 0, &sh);
					q1_soa_from(&a, at, NV);
					q1_soa_picture(&sh, &a, &o, S->fill, NV);
					q1_soa_to(&o, at, under, 0, NV);
				}
				memcpy(verts, at, sizeof(at));
				memcpy(verts + 8 * NV, under, sizeof(at));
				memcpy(verts + 2 * 8 * NV, at, sizeof(at));
				float pc[32] = {[15] = S->room ? (float)(2 + (8 << h)) : 0, 1, 1, 1, 2, 1, 1, 1, 0, EW, EH, 0, 0, 0.4f, 0.4f, 0.6f, 0.6f};
				memcpy(pc, sh.inside, sizeof(sh.inside));
				if (s < 2) { // (the frame's shader: no lift; a panel's: nothing under it)
					memset(pc, 0, 16 * sizeof(float));
				}
				const struct run r = {pipe, 0, GRID * GRID * 6};
				draw(&r, 1, pc, 0);

				// Each pixel of the panel: by where it looked in the render with the head still, and whether all of its cell's corners did
				int shown = 0, dim = 0, black = 0, worst = 255, mixed = 0, mixed_dim = 0, mixed_black = 0, lit = 0, never = 0;
				for (int y = 0; y < H; y++) {
					for (int x = 0; x < W; x++) {
						const float *c = still + 8 * (y / (H / GRID) * (GRID + 1) + x / (W / GRID));
						const float *corner[4] = {c, c + 8, c + 8 * (GRID + 1), c + 8 * (GRID + 2)};
						int in = 0;
						for (int k = 0; k < 4; k++) { // (green's place: q1_warp_edge_seen's)
							in += corner[k][4] >= 0 && corner[k][4] <= 1 && corner[k][5] >= 0 && corner[k][5] <= 1;
						}
						float uv[6];
						at_pixel(still, x, y, uv);
						bool inside = true;
						for (int k = 0; k < 6; k++) {
							inside &= uv[k] > (k & 1 ? 1.0f / EH : 1.0f / EW) && uv[k] < 1 - (k & 1 ? 1.0f / EH : 1.0f / EW);
						}
						const uint8_t *g = out + 4 * (y * W + x);
						const int least = g[0] < g[1] ? g[0] < g[2] ? g[0] : g[2] : g[1] < g[2] ? g[1] : g[2];
						const int most = g[0] > g[1] ? g[0] > g[2] ? g[0] : g[2] : g[1] > g[2] ? g[1] : g[2];
						const bool off = least < GRAY - 3 || most > GRAY + 3;
						if (in == 4) {
							shown++, dim += off && least > 2, black += least <= 2;
							worst = off && abs(least - GRAY) > abs(worst - GRAY) ? least : worst == 255 ? GRAY : worst;
						} else if (in == 0) {
							at_pixel(at, x, y, uv);
							bool beyond = true; // (each colour)
							for (int k = 0; k < 6; k += 2) {
								beyond &= uv[k] < -1.0f / EW || uv[k] > 1 + 1.0f / EW || uv[k + 1] < -1.0f / EH || uv[k + 1] > 1 + 1.0f / EH;
							}
							never += beyond, lit += beyond && most > 2;
						} else if (inside) {
							mixed++, mixed_dim += off && least > 2, mixed_black += least <= 2;
						}
					}
				}
				run++;
				const bool bad = dim || black || lit;
				fails += bad;
				if (bad || argc > 1) {
					fprintf(stderr, "%s, %s eye, turned %.1f %.1f: %d of %d wrong (%d black), %d the furthest for %d; at the lens' edge %d dim, %d black of %d; %d of %d lit beyond it\n",
					        S->name, h ? "left" : "right", (double)yaw, (double)pitch, dim + black, shown, black, worst, GRAY, mixed_dim, mixed_black, mixed, lit, never);
				}
			}
		}
	}
	if (fails) {
		fprintf(stderr, "edge fill: %d of %d pictures are wrong\n", fails, run);
		return 1;
	}
	printf("edge fill: %d pictures, their edge as bright as the rest\n", run);
	return 0;
}
#endif
