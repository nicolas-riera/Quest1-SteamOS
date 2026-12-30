// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_page_join.c: a panel left out of the frame (quest1_page.h) shows no line where its edge, drawn into the frame, ends and its inside, read
// from its own texture, begins; with the head where the frame was drawn for, and turned away from there by up to 3 degrees. The whole way that a
// warp goes: the panel by its draw, the frame's buffer with the hole that the layer leaves, the bent and turned grid, its cells' lists
// (quest1_warp_soa.h, q1_page_split) and the committed shader, on any Vulkan device (Mesa's software one will do; without one it says so and
// passes). A flat gray panel has to come out as one gray, an opaque one and one that lets a little through (0.97; SteamVR's settings do).
// Build: gcc -std=gnu11 -O2 test_page_join.c -o test_page_join -lm -ldl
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

#define GRAY 150

//! Steam's page as SteamVR draws it, 1.6 m away, seen by an eye that looks so many degrees aside (`curved`: bent to a cylinder)
static bool
panel(float yaw, float pitch, float roll, bool curved, struct q1d_page_half *p)
{
	float r[9];
	rotation(yaw, pitch, roll, r);
	const float view[16] = {r[0], r[1], r[2], 0, r[3], r[4], r[5], 0, r[6], r[7], r[8], 0, 0, 0, 0, 1};
	const float TL = eye_l[0], TR = eye_r[0], TU = eye_u, TD = eye_d;
	const float model[16] = {2, 0, 0, 0.1f, 0, 2, 0, -0.1f, 0, 0, 2, -1.6f, 0, 0, 0, 1};
	const float proj[16] = {2 / (TR - TL), 0, (TR + TL) / (TR - TL), 0, 0, 2 / (TU - TD), (TU + TD) / (TU - TD), 0, 0, 0, -1, -0.1f, 0, 0, -1, 0};
	const struct q1_page_draw d = {.model = model, .view = view, .proj = proj, .sy = 0.5625f, .sx = 1, .curved = curved, .radius = 1.2f,
	                               .span = 1 / 1.2f, .start = 0.5f / 1.2f, .ax = 0.5f, .bx = 1, .ay = 0.5f, .by = 1, .uv0 = {0, 1}, .uv1 = {1, 0}};
	return q1_page_make(&d, EW, EH, p);
}

//! The frame's buffer: the panel, but for the hole that quest1_pagecut.c leaves (qpg_hole). Nothing around it
static void
draw_frame(const struct q1d_page_half *p, uint8_t alpha, uint8_t *out)
{
	const int x0 = (int)ceilf(p->rect[0] * EW) + 2, y0 = (int)ceilf(p->rect[1] * EH) + 2;
	const int x1 = (int)floorf(p->rect[2] * EW) - 2, y1 = (int)floorf(p->rect[3] * EH) - 2;
	memset(out, 0, EW * EH * 4);
	for (int y = 0; y < EH; y++) {
		for (int x = 0; x < EW; x++) {
			float uv[2];
			if (!(x >= x0 && x < x1 && y >= y0 && y < y1) && q1_page_uv(p, ((float)x + 0.5f) / EW, ((float)y + 0.5f) / EH, uv, NULL) &&
			    uv[0] > 0 && uv[0] < 1 && uv[1] > 0 && uv[1] < 1) {
				memset(out + 4 * (y * EW + x), GRAY, 3);
				out[4 * (y * EW + x) + 3] = alpha;
			}
		}
	}
}

//! The six texture coordinates that a mesh gives a place (fx, fy: 0..1) in a whole cell (q: its indices), as its two triangles interpolate them
static void
in_cell(const float *m, const uint16_t *q, float fx, float fy, float uv[6])
{
	const float *a = m + 8 * q[0], *b = m + 8 * q[1], *c = m + 8 * q[2], *d = m + 8 * q[4];
	for (int k = 2; k < 8; k++) {
		uv[k - 2] = fx + fy < 1 ? a[k] + fx * (b[k] - a[k]) + fy * (c[k] - a[k]) : d[k] + (1 - fx) * (c[k] - d[k]) + (1 - fy) * (b[k] - d[k]);
	}
}

int
main(int argc, char **argv)
{
	const char *ppm = argc > 1 ? argv[1] : NULL; // (to look at: the first picture with a line)
	if (!gpu_open()) {
		return 0;
	}
	VkImage frame_img, page_img[2];
	const VkImageUsageFlags read = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VkImageView frame_view = image(EW, EH, read, &frame_img), page_view[2];
	static const uint8_t alphas[2] = {255, 247};
	for (int k = 0; k < 2; k++) {
		page_view[k] = image(16, 16, read, &page_img[k]);
		for (int i = 0; i < 16 * 16; i++) {
			memset(up + 4 * i, GRAY, 3);
			up[4 * i + 3] = alphas[k];
		}
		fill(page_img[k], upload, 16, 16);
	}
	for (uint32_t i = 0; i < 4; i++) {
		bind(i, i ? edged : border, i == 2 ? page_view[0] : frame_view);
	}
	// the shader for the cells across the panel's rectangle (constant 1), and for those in it
	const VkShaderModule vs = module(q1_compose_vert_spv, sizeof(q1_compose_vert_spv)), fs = module(q1_page_frag_spv, sizeof(q1_page_frag_spv));
	const VkPipeline pipes[2] = {pipeline(vs, fs, 3, 2), pipeline(vs, fs, 3, 0)};

	// where the eye looks beside the panel (the frame's), then the head's turn since the frame, in degrees
	static const float looks[][3] = {{0, 0, 0}, {6, -4, 0}, {-9, 5, 2}, {14, 2, -5}};
	static const float turns[][3] = {{0, 0, 0}, {0.3f, 0, 0}, {1, 0.4f, 0}, {-2, 0.5f, 0.3f}, {3, -1.5f, 0.5f}, {0.5f, 3, 0}, {0, -1, 3}};
	int fails = 0, run = 0, worst = 255;
	for (unsigned l = 0; l < 4 * sizeof(looks) / sizeof(looks[0]); l++) {
		const float *look = looks[l / 4];
		const int through = l >> 1 & 1;
		struct q1d_page_half p;
		if (!panel(look[0], look[1], look[2], l & 1, &p)) {
			fprintf(stderr, "no such panel: %u\n", l);
			return 1;
		}
		bind(2, edged, page_view[through]);
		draw_frame(&p, alphas[through], up);
		fill(frame_img, upload, EW, EH);
		for (unsigned t = 0; t < sizeof(turns) / sizeof(turns[0]); t++) {
			static float at[ALL * 8], on[ALL * 8];
			static struct q1_soa a, o;
			static uint8_t mask[ALL];
			static uint16_t list[Q1_SPLIT_CELLS * 6];
			const struct q1_split *split = mesh(0, turns[t][0], turns[t][1], turns[t][2], at);
			const int nv = split->n;
			// as warp_half
			soa_of(at, nv, &a);
			q1_soa_page_mask(&a, p.rect, EW, EH, mask, nv);
			q1_soa_page(&p, &a, &o, 0, nv);
			q1_soa_store(split, &o, on, 0, nv);
			memcpy(list, split->idx, sizeof(list));
			uint32_t edge, in;
			const uint32_t none = q1_page_split(mask, list, split->count, &edge, &in);
			memcpy(idx, list, sizeof(list));
			memcpy(verts, at, sizeof(at));
			memcpy(verts + 8 * ALL, at, sizeof(at));
			memcpy(verts + 2 * 8 * ALL, on, sizeof(on));

			// warp_draw_page, nothing under the panel
			float pc[32] = {[19] = 2, [16] = 1, [17] = 1, [18] = 1, [20] = 1, [21] = 1, [22] = 1};
			memcpy(pc + 28, p.rect, sizeof(p.rect));
			const struct run r[2] = {{pipes[0], none, edge}, {pipes[1], none + edge, in}};
			draw(r, 2, pc, 1);

			// each pixel of those cells whose three places are on the panel, a little inside of its own edges
			int darkest = 255, brightest = 0, bad = 0, in_bad = 0, looked = 0;
			for (uint32_t k = none; k < split->count; k += 6) {
				const float *c0 = at + 8 * list[k], *c1 = at + 8 * list[k + 4];
				const int cx = (int)lroundf((c0[0] + 1) * W / 2), cy = (int)lroundf((c0[1] + 1) * H / 2);
				if ((int)lroundf((c1[0] + 1) * W / 2) != cx + W / GRID || (int)lroundf((c1[1] + 1) * H / 2) != cy + H / GRID ||
				    cx % (W / GRID) != 0 || cy % (H / GRID) != 0) {
					continue; // (a piece at the lens' edge)
				}
				for (int y = cy; y < cy + H / GRID; y++) {
					for (int x = cx; x < cx + W / GRID; x++) {
						float e[6], o_uv[6]; // the places in the eye's buffer (black beyond it), and on the panel
						const float fx = ((float)(x - cx) + 0.5f) / (W / GRID), fy = ((float)(y - cy) + 0.5f) / (H / GRID);
						in_cell(at, list + k, fx, fy, e), in_cell(on, list + k, fx, fy, o_uv);
						bool on_it = true;
						for (int c = 0; c < 6; c++) {
							on_it &= o_uv[c] > 0.004f && o_uv[c] < 0.996f && e[c] > 0.002f && e[c] < 0.998f;
						}
						if (!on_it) {
							continue;
						}
						looked++;
						for (int ch = 0; ch < 3; ch++) {
							const int g = out[4 * (y * W + x) + ch];
							darkest = g < darkest ? g : darkest, brightest = g > brightest ? g : brightest;
							if (abs(g - GRAY) > 2) {
								bad++, in_bad += k >= none + edge;
							}
						}
					}
				}
			}
			run++;
			worst = darkest < worst ? darkest : worst;
			if (bad || looked < 100000 || argc > 2) {
				fails += bad || looked < 100000;
				fprintf(stderr, "%s %s panel seen %.0f %.0f %.0f degrees aside, the head turned by %.1f %.1f %.1f: %d to %d for %d, %d values (%d in cells inside of the rectangle; %u across, %u inside)\n",
				        l & 1 ? "bent" : "flat", through ? "translucent" : "opaque", (double)look[0], (double)look[1], (double)look[2],
				        (double)turns[t][0], (double)turns[t][1], (double)turns[t][2], darkest, brightest, GRAY, bad, in_bad, edge / 6, in / 6);
				if (ppm && bad) {
					FILE *f = fopen(ppm, "wb");
					fprintf(f, "P6\n%d %d\n255\n", W, H);
					for (int i = 0; i < W * H; i++) {
						fwrite(out + 4 * i, 1, 3, f);
					}
					fclose(f);
					ppm = NULL;
				}
			}
		}
	}
	if (fails) {
		fprintf(stderr, "page join: a line in %d of %d pictures, the darkest %d for %d\n", fails, run, worst, GRAY);
		return 1;
	}
	printf("page join: %d pictures, one gray\n", run);
	return 0;
}
#endif
