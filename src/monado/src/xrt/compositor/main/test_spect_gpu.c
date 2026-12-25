// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_spect_gpu.c: quest1_spect_gpu.h draws the spectator's picture, every variant, and each pixel is compared with the same composition
// worked out here step by step. Runs on any Vulkan device (Mesa's software one will do); without one it says so and passes.
// Build: gcc -std=gnu11 -O2 test_spect_gpu.c -o test_spect_gpu -lm -ldl
#include <stdio.h>
#if !defined(__linux__) || !__has_include(<vulkan/vulkan.h>)
int
main(void)
{
	printf("no Vulkan headers here: skipped\n");
	return 0;
}
#else
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <time.h>

#define SPECT_SOURCE_LAYOUT VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
#include "quest1_spect_gpu.h"

#define FW 300
#define FH 332
#define PW 320
#define PH 180

static struct spect_gpu G;
static PFN_vkCmdCopyBufferToImage copy_to_image;
static const float eye_tan[4] = {-1.28f, 0.90f, 1.07f, -1.33f};

struct tex
{
	int w, h;
	float (*p)[4];
	struct spect_image img;
};

//! Smooth pictures, premultiplied: what counts is where they are read, not the driver's filter
static struct tex
texture(int w, int h, int kind)
{
	struct tex t = {w, h, malloc((size_t)w * (size_t)h * sizeof(float[4])), {0}};
	VkImageCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
	                         .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {(uint32_t)w, (uint32_t)h, 1}, .mipLevels = 1, .arrayLayers = 1,
	                         .samples = VK_SAMPLE_COUNT_1_BIT, .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
	VkMemoryRequirements mr;
	G.vk.CreateImage(G.dev, &ici, NULL, &t.img.image);
	G.vk.GetImageMemoryRequirements(G.dev, t.img.image, &mr);
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
	                            .memoryTypeIndex = spect_memory_type(&G, mr.memoryTypeBits, 0, 0)};
	G.vk.AllocateMemory(G.dev, &mai, NULL, &t.img.mem);
	G.vk.BindImageMemory(G.dev, t.img.image, t.img.mem, 0);
	spect_image_view(&G, &t.img, VK_FORMAT_R8G8B8A8_UNORM, false, 0, 0);
	VkBuffer b;
	VkDeviceMemory m;
	uint8_t *map;
	spect_buffer_make(&G, (VkDeviceSize)(w * h * 4), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false, &b, &m, &map, NULL);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const float u = (float)x / (float)w, v = (float)y / (float)h, f = 6.2831853f;
			float c[4] = {0.5f + 0.4f * sinf(f * (u + (float)kind * 0.3f)), 0.5f + 0.4f * cosf(f * (v - (float)kind * 0.2f)),
			              0.5f + 0.4f * sinf(f * (u + v)), 1};
			if (kind == 1) { // overlays on nothing: opaque in the middle, thinner around it
				c[3] = fminf(fmaxf(1.6f - 4 * hypotf(u - 0.4f, v - 0.5f), 0), 1);
			} else if (kind == 3) { // the head-locked ones
				c[3] = 0.6f;
			} else if (kind == 4) { // a panel that lets a little through at its right
				c[3] = u < 0.7f ? 1 : 0.8f;
			} else if (kind == 5) { // the PC's green around something
				const float k = fminf(fmaxf(3 - 10 * hypotf(u - 0.5f, v - 0.5f), 0), 1);
				c[0] *= k, c[2] *= k, c[1] = c[1] * k + (1 - k);
			} else if (kind == 7) { // ... taken out already
				c[3] = fminf(fmaxf(3 - 10 * hypotf(u - 0.5f, v - 0.5f), 0), 1);
			}
			for (int i = 0; i < 4; i++) {
				const int q = (int)lroundf(255 * c[i] * (i < 3 ? c[3] : 1));
				map[4 * (y * w + x) + i] = (uint8_t)q;
				t.p[y * w + x][i] = (float)q / 255;
			}
		}
	}
	const VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	G.vk.ResetCommandPool(G.dev, G.cpool, 0);
	G.vk.BeginCommandBuffer(G.cmd, &bi);
	VkImageMemoryBarrier ib = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
	                           .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .image = t.img.image,
	                           .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	G.vk.CmdPipelineBarrier(G.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
	const VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = ici.extent};
	copy_to_image(G.cmd, b, t.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
	ib.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, ib.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	ib.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ib.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	G.vk.CmdPipelineBarrier(G.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
	G.vk.EndCommandBuffer(G.cmd);
	const VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &G.cmd};
	G.vk.QueueSubmit(G.queue, 1, &si, VK_NULL_HANDLE);
	G.vk.DeviceWaitIdle(G.dev);
	G.vk.DestroyBuffer(G.dev, b, NULL);
	G.vk.FreeMemory(G.dev, m, NULL);
	return t;
}

static void
at(const struct tex *t, float u, float v, float out[4])
{
	const float x = u * (float)t->w - 0.5f, y = v * (float)t->h - 0.5f;
	const int x0 = (int)floorf(x), y0 = (int)floorf(y);
	memset(out, 0, 4 * sizeof(float));
	for (int k = 0; k < 4; k++) {
		int i = x0 + (k & 1), j = y0 + (k >> 1);
		const float w = (k & 1 ? x - (float)x0 : 1 - x + (float)x0) * (k >> 1 ? y - (float)y0 : 1 - y + (float)y0);
		i = i < 0 ? 0 : i >= t->w ? t->w - 1 : i, j = j < 0 ? 0 : j >= t->h ? t->h - 1 : j;
		for (int c = 0; c < 4; c++) {
			out[c] += w * t->p[j * t->w + i][c];
		}
	}
}

static float dec(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static float enc(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - 0.055f; }

struct scene
{
	const char *what;
	const struct tex *frame, *pic, *hud, *page, *room;
	bool keyed, empty, trivial, baked;
	float hud_rect[4];
	struct q1d_page_half panel;
	const struct tex *ctrls; //!< both eyes', half 0 above half 1
	struct spect_draw d;
	struct spect_map fm, sm, cm;
};

//! The colour of the luma place (x, y): everything in linear light, from the bottom up
static void
colour(const struct scene *s, float x, float y, float rgb[3])
{
	float q[3], o[4] = {0}, under[3] = {0}, g[4] = {0}, uv[2];
	const struct spect_params *p = &s->d.params;
	for (int k = 0; k < 3; k++) {
		q[k] = s->fm.m[0][k] + x * s->fm.m[1][k] + y * s->fm.m[2][k];
		rgb[k] = 0;
	}
	const float u = q[0] / q[2], v = q[1] / q[2];
	if (q[2] > 0.05f && u >= 0 && u <= 1 && v >= 0 && v <= 1) {
		if (!s->empty) {
			at(s->frame, u, v, o);
		}
		float room[4] = {0};
		if (s->room) { // the right eye's half of it, behind the picture
			at(s->room, fmaxf(0.5f + 0.5f * u, 0.5f + 0.5f / (float)s->room->w), v, room);
		}
		const struct q1d_page_half *pg = &s->panel;
		const bool in_page = s->page && u >= pg->rect[0] && u <= pg->rect[2] && v >= pg->rect[1] && v <= pg->rect[3] &&
		                     q1_page_uv(pg, u, v, uv, NULL);
		if (in_page) {
			at(s->page, uv[0], uv[1], g);
		}
		float a = 1; // the picture's own: less where the key shows the room
		if (s->pic) {
			float w[3], c[4] = {0};
			for (int k = 0; k < 3; k++) {
				w[k] = s->sm.m[0][k] + x * s->sm.m[1][k] + y * s->sm.m[2][k];
			}
			const float su = w[0] / w[2], sv = w[1] / w[2];
			if (w[2] > 0 && fabsf(su - p->inside[0]) <= p->inside[2] && fabsf(sv - p->inside[1]) <= p->inside[3]) {
				at(s->pic, su, sv, c);
				if (su > p->place[0] && su < p->place[2] && sv > p->place[1] && sv < p->place[3]) {
					const float gx = (su - p->place[0]) / (p->place[2] - p->place[0]), gy = (sv - p->place[1]) / (p->place[3] - p->place[1]);
					const float e = fmaxf(fabsf(2 * gx - 1), fabsf(2 * gy - 1)), wi = 1 - fminf(fmaxf((e - 0.8f) / 0.19f, 0), 1);
					float in[4];
					at(s->pic, p->tile[0] + gx * (p->tile[2] - p->tile[0]), p->tile[1] + gy * (p->tile[3] - p->tile[1]), in);
					for (int k = 0; k < 4; k++) {
						c[k] += wi * (in[k] - c[k]);
					}
				}
			}
			if (s->baked) {
				a = c[3];
			} else if (s->keyed) { // green
				const float kk = fminf(fmaxf(dec(c[1]) - dec(fmaxf(c[0], c[2])), 0), 1);
				a = 1 - fminf(fmaxf((kk - p->key[0]) / (p->key[1] - p->key[0]), 0), 1);
				a += p->key[2] * (1 - a);
			}
			for (int k = 0; k < 3; k++) {
				under[k] = dec(c[k]);
			}
			if (s->keyed && !s->baked) {
				under[1] -= 1 - a;
				for (int k = 0; k < 3; k++) {
					under[k] = fminf(fmaxf(under[k], 0), a);
				}
			}
		}
		if (!s->pic && !in_page) {
			memcpy(rgb, o, 3 * sizeof(float));
		} else {
			const float cover = 1 - o[3];
			for (int k = 0; k < 3; k++) {
				const float all = s->room ? under[k] + dec(room[k]) * (1 - a) : under[k];
				const float below = in_page ? dec(g[k]) + all * (1 - g[3]) : all;
				rgb[k] = s->room ? below * cover + dec(o[k]) : below * cover + dec(o[k]) * (s->keyed ? 1 - cover * a : 1);
				rgb[k] = s->pic ? fmaxf(enc(rgb[k] * p->scale[k]) * p->post[k], p->post[3]) : enc(rgb[k]);
				if (s->keyed && !s->room && s->trivial && a <= 0) {
					rgb[k] = o[k];
				}
			}
			if (s->keyed && s->trivial && o[3] >= 1) {
				memcpy(rgb, o, 3 * sizeof(float));
			}
		}
	}
	if (s->hud && x >= (float)s->d.hud[0] && x < (float)s->d.hud[2] && y >= (float)s->d.hud[1] && y < (float)s->d.hud[3]) {
		at(s->hud, p->crop[0] + (x + 0.5f) * p->crop[2], p->crop[1] + (y + 0.5f) * p->crop[3], o);
		for (int k = 0; k < 3; k++) {
			rgb[k] = o[k] + rgb[k] * (1 - o[3]);
		}
	}
	if (s->ctrls) { // over all of it, blended as the warp does, between sRGB values
		for (int k = 0; k < 3; k++) {
			q[k] = s->cm.m[0][k] + x * s->cm.m[1][k] + y * s->cm.m[2][k];
		}
		const float cu = q[0] / q[2], cv = q[1] / q[2];
		if (q[2] > 0 && cu >= 0 && cu <= 1 && cv >= s->d.ctrls_rows[0] && cv <= s->d.ctrls_rows[1]) {
			at(s->ctrls, cu, cv, o);
			const float soft = o[3] > 0.99f ? 1 : powf(o[3], 0.25f);
			for (int k = 0; k < 3; k++) {
				rgb[k] = o[k] * soft + rgb[k] * (1 - o[3]);
			}
		}
	}
}

//! Steam's page as vrcompositor draws it, bent and in front of the eye
static bool
panel(struct q1d_page_half *p)
{
	const float model[16] = {1, 0, 0, 0.05f, 0, 1, 0, -0.1f, 0, 0, 1, -1.4f, 0, 0, 0, 1};
	const float view[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	const float l = eye_tan[0], r = eye_tan[1], u = eye_tan[2], d = eye_tan[3];
	const float proj[16] = {2 / (r - l), 0, (r + l) / (r - l), 0, 0, 2 / (u - d), (u + d) / (u - d), 0, 0, 0, -1, -0.1f, 0, 0, -1, 0};
	const struct q1_page_draw q = {
	    .model = model, .view = view, .proj = proj, .sy = 0.9f, .ty = 0, .sx = 1, .tx = 0, .curved = true, .radius = 2,
	    .span = 0.7f, .start = 0.35f, .ax = 0.5f, .bx = 1, .ay = 0.5f, .by = -1, .uv0 = {0, 0}, .uv1 = {1, 1},
	};
	return q1_page_make(&q, 1500, 1664, p);
}

int
main(void)
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
	PFN_vkGetInstanceProcAddr gipa = lib ? (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr") : NULL;
	PFN_vkCreateInstance create_instance = gipa ? (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance") : NULL;
	const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
	const VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
	VkInstance inst;
	VkPhysicalDevice phys;
	uint32_t n = 1;
	if (!create_instance || create_instance(&ici, NULL, &inst) != VK_SUCCESS ||
	    ((PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices"))(inst, &n, &phys) < 0 || n == 0) {
		printf("no Vulkan device: skipped\n");
		return 0;
	}
	int fails = 0;
	void *compiled = NULL;
	size_t size = 0;
	for (int k = 0; k < 3; k++) { // (closed and opened again: nothing of the first is left behind)
		if (k == 1) { // (what is no pipeline cache is as none)
			memset(compiled, 0x5a, size);
		}
		const bool ok = spect_gpu_open(&G, gipa, inst, phys, compiled, size);
		free(compiled);
		if (!ok) {
			fprintf(stderr, "spect_gpu_open failed\n");
			return 1;
		}
		compiled = spect_gpu_compiled(&G, &size);
		if (compiled == NULL) {
			fprintf(stderr, "the compiled pipelines cannot be had\n");
			return 1;
		}
		if (k < 2) {
			spect_gpu_close(&G);
		}
	}
	copy_to_image = (PFN_vkCmdCopyBufferToImage)G.vk.GetDeviceProcAddr(G.dev, "vkCmdCopyBufferToImage");
	struct tex opaque = texture(FW, FH, 0), over = texture(FW, FH, 1), pic = texture(PW, PH, 2), hud = texture(FW, FH, 3),
	           page = texture(640, 360, 4), green = texture(PW, PH, 5), cut = texture(PW, PH, 7), cams = texture(FW, FH / 2, 6), both = texture(FW, 2 * FH, 1);
	// the encoder's shape (rows it pads between luma and chroma), and the file's
	struct spect_image to[2];
	const uint32_t uv_row[2] = {736, 720};
	VkBuffer rb;
	VkDeviceMemory rm;
	uint8_t *map;
	if (!spect_target_make(&G, SPECT_TW, 1160, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &to[0]) ||
	    !spect_target_make(&G, SPECT_TW, 1080, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &to[1]) ||
	    !spect_buffer_make(&G, 1280 * 1160, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, &rb, &rm, &map, NULL)) {
		fprintf(stderr, "no target\n");
		return 1;
	}
	struct q1d_page_half bent;
	if (!panel(&bent)) {
		fprintf(stderr, "no panel\n");
		return 1;
	}
	struct scene sc[] = {
	    {"the frame", &opaque},
	    {"a picture under overlays", &over, &pic, .trivial = true},
	    {"a picture under overlays, dimmed", &over, &pic},
	    {"a picture alone", &over, &pic, .empty = true, .trivial = true},
	    {"a keyed picture", &over, &green, .keyed = true, .trivial = true},
	    {"a keyed picture alone", &over, &green, .keyed = true, .empty = true, .trivial = true},
	    {"a keyed picture, the room apart", &over, &green, .room = &cams, .keyed = true, .trivial = true},
	    {"a keyed picture alone, the room apart", &over, &green, .room = &cams, .keyed = true, .empty = true, .trivial = true},
	    {"a keyed picture, the room apart, dimmed", &over, &green, .room = &cams, .keyed = true},
	    {"a picture its key taken out", &over, &cut, .keyed = true, .baked = true, .trivial = true},
	    {"its key taken out, the room apart", &over, &cut, .room = &cams, .keyed = true, .baked = true, .trivial = true},
	    {"its key taken out, no frame, the room apart", &over, &cut, .room = &cams, .keyed = true, .baked = true, .empty = true, .trivial = true},
	    {"its key taken out, the room apart, dimmed", &over, &cut, .room = &cams, .keyed = true, .baked = true},
	    {"the frame, head-locked overlays", &opaque, NULL, &hud, .hud_rect = {0.61f, 0.62f, 0.72f, 0.68f}},
	    {"a picture, head-locked overlays", &over, &pic, &hud, .trivial = true, .hud_rect = {0.61f, 0.62f, 0.72f, 0.68f}},
	    {"a panel in the frame", &over, NULL, NULL, &page},
	    {"a panel over a picture", &over, &pic, NULL, &page, .trivial = true},
	    {"a panel over a keyed picture, the room apart", &over, &green, .page = &page, .room = &cams, .keyed = true, .trivial = true},
	    {"a panel, its key taken out, the room apart", &over, &cut, .page = &page, .room = &cams, .keyed = true, .baked = true, .trivial = true},
	    {"a panel, its key taken out, the room apart, dimmed", &over, &cut, .page = &page, .room = &cams, .keyed = true, .baked = true},
	    {"a panel over a picture, dimmed", &over, &pic, NULL, &page},
	    {"a panel over a picture, an icon beside it", &over, &pic, &hud, &page, .trivial = true, .hud_rect = {0.8f, 0.7f, 0.9f, 0.76f}},
	    {"the controllers over a picture", &over, &pic, .trivial = true, .ctrls = &both},
	    {"the controllers over a panel, an icon beside it", &over, &pic, &hud, &page, .trivial = true, .hud_rect = {0.8f, 0.7f, 0.9f, 0.76f}, .ctrls = &both},
	};
	for (unsigned i = 0; i < 2 * sizeof(sc) / sizeof(sc[0]); i++) {
		struct scene *s = &sc[i / 2];
		const int shape = i & 1;
		const float turn = shape ? 0.0f : 0.06f, c = cosf(turn), si = sinf(turn);
		const float rot[3][3] = {{c, 0, si}, {0, 1, 0}, {-si, 0, c}};
		struct spect_params *p = &s->d.params;
		*p = (struct spect_params){.crop = {0.02f, 0.18f, 0.96f / SPECT_W, 0.96f * 1500 / 1664 * 9 / 16 / SPECT_H},
		                           .inside = {0.5f, 0.5f, 0.48f, 0.47f}, .place = {0.4f, 0.4f, 0.62f, 0.65f},
		                           .tile = {0.1f, 0.1f, 0.5f, 0.5f}, .key = {0.1f, 0.3f, 0, (float)((s->keyed ? 2 : 0) + (s->room ? 8 : 0))},
		                           .scale = {1, 1, 1, 2}, .post = {1, 1, 1, 0}};
		if (!s->trivial) {
			memcpy(p->scale, (float[4]){0.8f, 0.7f, 0.9f, 1}, sizeof(p->scale));
			memcpy(p->post, (float[4]){0.95f, 1, 0.9f, 0.02f}, sizeof(p->post));
		}
		spect_map_frame(p->crop, p->crop + 2, eye_tan, rot, &s->fm);
		const float h[9] = {1.02f, 0.03f, 0.04f, -0.02f, 0.97f, -0.05f, 0.1f, -0.07f, 1.01f}, uv[4] = {0, 0, 1, 1};
		spect_map_stream(&s->fm, h, uv, &s->sm);
		for (int k = 0; k < 3; k++) {
			memcpy(p->frame[k], s->fm.m[k], sizeof(s->fm.m[k]));
			memcpy(p->stream[k], s->sm.m[k], sizeof(s->sm.m[k]));
		}
		s->d.src[SPECT_FRAME] = &s->frame->img;
		s->d.src[SPECT_PIC] = s->pic ? &s->pic->img : NULL;
		s->d.src[SPECT_ROOM] = s->room ? &s->room->img : NULL;
		s->d.src[SPECT_HUD] = s->hud ? &s->hud->img : NULL;
		s->d.src[SPECT_PAGE] = s->page ? &s->page->img : NULL;
		s->d.ctrls = s->ctrls ? &s->ctrls->img : NULL;
		if (s->ctrls) { // (drawn for a head turned a little otherwise; the left eye's are below)
			const float ch[9] = {1.01f, -0.02f, 0.01f, 0.03f, 0.99f, 0.02f, -0.03f, 0.02f, 1}, below[4] = {0, 0.5f, 1, 1};
			spect_map_stream(&s->fm, ch, below, &s->cm);
			for (int k = 0; k < 3; k++) {
				memcpy(s->d.ctrls_map[k], s->cm.m[k], sizeof(s->cm.m[k]));
			}
			s->d.ctrls_rows[0] = 0.5f + 0.25f / FH, s->d.ctrls_rows[1] = 1 - 0.25f / FH;
			memcpy(s->d.ctrls_rect, (int[4]){0, 0, SPECT_W, SPECT_H}, sizeof(s->d.ctrls_rect));
		}
		s->d.keyed = s->keyed, s->d.baked = s->baked, s->d.empty = s->empty;
		s->panel = bent;
		s->d.page = s->page ? &s->panel : NULL;
		spect_hud_rect(s->hud_rect, p->crop, s->d.hud);
		memset(map, 0x77, 1280 * 1160);
		double ms;
		if (spect_gpu_draw(&G, &s->d, &to[shape], uv_row[shape], rb) != VK_SUCCESS || spect_gpu_wait(&G, 20000000000ull, &ms) != VK_SUCCESS) {
			fprintf(stderr, "%s: not drawn\n", s->what);
			return 1;
		}
		int bad = 0, worst = 0, wx = 0, wy = 0, seen = 0;
		// (every seventh place across and down, luma and chroma: this is a software driver's machine)
		for (int y = 0; y < SPECT_H; y += 7) {
			for (int x = 0; x < SPECT_W; x += 7) {
				float a[3], b[3];
				colour(s, (float)x, (float)y, a);
				const int cx = x / 2, cy = y / 2;
				memset(b, 0, sizeof(b)); // (the mean of its four pixels)
				for (int k = 0; k < 4; k++) {
					float q[3];
					colour(s, (float)(2 * cx + (k & 1)), (float)(2 * cy + (k >> 1)), q);
					for (int i = 0; i < 3; i++) {
						b[i] += q[i] / 4;
					}
				}
				const float l = 0.2126f * a[0] + 0.7152f * a[1] + 0.0722f * a[2], lb = 0.2126f * b[0] + 0.7152f * b[1] + 0.0722f * b[2];
				const float want[3] = {l, (b[2] - lb) / 1.8556f + 0.5f, (b[0] - lb) / 1.5748f + 0.5f};
				const uint8_t *cp = map + (uv_row[shape] + (uint32_t)cy) * 1280 + 2 * cx;
				const int got[3] = {map[y * 1280 + x], cp[0], cp[1]};
				for (int k = 0; k < 3; k++) {
					const int w = (int)lroundf(255 * fminf(fmaxf(want[k], 0), 1)), off = abs(got[k] - w);
					if (off > worst) {
						worst = off, wx = x, wy = y;
					}
					bad += off > 3;
					seen++;
				}
			}
		}
		// (the panel's edge and the inset's fall between two places here and there, and the key's ramp makes one level five)
		if (bad > seen / (s->keyed ? 200 : 500)) {
			fprintf(stderr, "%s%s: %d of %d values wrong, by %d at most (%d, %d)\n", s->what, shape ? "" : ", turned", bad, seen, worst, wx, wy);
			fails++;
		}
	}
	const struct tex *all[] = {&opaque, &over, &pic, &hud, &page, &green, &cut, &cams, &both};
	for (int k = 0; k < 9; k++) {
		struct spect_image m = all[k]->img;
		spect_image_free(&G, &m);
	}
	spect_image_free(&G, &to[0]);
	spect_image_free(&G, &to[1]);
	G.vk.DestroyBuffer(G.dev, rb, NULL);
	G.vk.FreeMemory(G.dev, rm, NULL);
	spect_gpu_close(&G);
	printf("the spectator's picture: %u drawn: %s\n", (unsigned)(2 * sizeof(sc) / sizeof(sc[0])), fails ? "FAILED" : "ok");
	return fails != 0;
}
#endif
