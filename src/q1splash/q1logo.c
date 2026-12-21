// q1logo: the boot animation's first frame on the panels from the start of the boot, until q1splash plays the rest.
//
// 2026-12-05, user: at boot the bootloader's Meta logo stayed on the panels, then black (holo-panel-off.service
// blanked them at sysinit so that its frame could not burn in), then the animation; wanted: the Steam Frame logo,
// "exactly where and at the distance the boot animation starts", and no black in between. The animation's first frame
// is that logo (steamframe_startup_450x450.webm, in the user's Steam install; q1splash keeps a copy of its first frame
// in /var/cache/q1splash/first.rgba, raw RGBA: nothing of Valve's is in this repository). This draws it exactly as
// q1splash draws its frames (centred on each lens axis, turned by 180 degrees) on the same display pipes, from right
// after the switch to the root file system (systemd's sysinit), with no gralloc yet: the buffer is an ION one. q1splash
// then starts with that same frame: logo to logo. This stays up until q1splash has committed its first frame
// (/run/quest1-splash-lit: the pipes are q1splash's then; leaving earlier would release them, black), and gives up
// after 90 s: panels blanked, as holo-panel-off.service did, unless Monado has them by then (/run/monado/...).
// No frame cached yet (the first boot, before Steam is installed): panels blanked at once, as before.
// Build: gcc -O2 -Wall -o q1logo q1logo.c -I<dir with linux/msm_mdp_ext.h>  (tools/build-native.sh)
// Run:   q1logo /var/cache/q1splash/first.rgba 450 450   (device/holo-bootsplash.sh, quest1-bootlogo.service)
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef __user
#define __user // kernel uapi annotation
#endif
#include <linux/msm_mdp_ext.h>

#define PANEL_W 1440
#define PANEL_H 1600
// as q1splash.c: where the bootloader draws its logo across, the lens axis in height
#define EYE_X 123
static const int lens_x[2] = {PANEL_W / 2 + EYE_X, PANEL_W / 2 - EYE_X}, lens_y = PANEL_H / 2 + 66;

#define LIT_FILE "/run/quest1-splash-lit"
#define MONADO_DIR "/run/monado"
#define GIVE_UP_S 90

struct ion_allocation_data {
	size_t len, align;
	unsigned int heap_id_mask, flags;
	int handle;
};
struct ion_fd_data {
	int handle, fd;
};
#define ION_IOC_ALLOC _IOWR('I', 0, struct ion_allocation_data)
#define ION_IOC_FREE _IOWR('I', 1, int)
#define ION_IOC_SHARE _IOWR('I', 4, struct ion_fd_data)
#define ION_SYSTEM_HEAP_ID 25

static int blank(int fb, const char *why)
{
	if (ioctl(fb, FBIOBLANK, FB_BLANK_UNBLANK) == 0)
		ioctl(fb, FBIOBLANK, FB_BLANK_POWERDOWN);
	printf("q1logo: panels blanked (%s)\n", why);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc != 4) {
		fprintf(stderr, "usage: q1logo <frame.rgba> <width> <height>\n");
		return 2;
	}
	const int w = atoi(argv[2]), h = atoi(argv[3]);
	int fb = -1;
	for (int i = 0; i < 50 && fb < 0; i++) { // the device may come a moment after the switch to the root
		fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
		if (fb < 0)
			usleep(100000);
	}
	if (fb < 0) {
		perror("q1logo: /dev/fb0");
		return 1;
	}
	// the frame
	const size_t fsize = (size_t)w * h * 4;
	uint8_t *frame = w > 0 && h > 0 && w <= 2 * (PANEL_W / 2 - EYE_X) && h <= PANEL_H - 2 * 66 ? malloc(fsize) : NULL;
	int ff = open(argv[1], O_RDONLY | O_CLOEXEC);
	struct stat st;
	if (!frame || ff < 0 || fstat(ff, &st) || (size_t)st.st_size != fsize || read(ff, frame, fsize) != (ssize_t)fsize)
		return blank(fb, "no frame cached");
	close(ff);
	// the buffer: both panels side by side, RGBA, as q1splash's
	const uint32_t stride = 2 * PANEL_W;
	const size_t bsize = (size_t)stride * PANEL_H * 4;
	int ion = open("/dev/ion", O_RDONLY | O_CLOEXEC);
	struct ion_allocation_data a = {.len = bsize, .align = 4096, .heap_id_mask = 1u << ION_SYSTEM_HEAP_ID};
	struct ion_fd_data f = {.fd = -1};
	if (ion < 0 || ioctl(ion, ION_IOC_ALLOC, &a) < 0)
		return blank(fb, "no ION buffer");
	f.handle = a.handle;
	int sr = ioctl(ion, ION_IOC_SHARE, &f);
	ioctl(ion, ION_IOC_FREE, &a.handle); // the fd keeps the buffer
	uint32_t *px = sr < 0 ? MAP_FAILED : mmap(NULL, bsize, PROT_READ | PROT_WRITE, MAP_SHARED, f.fd, 0);
	if (px == MAP_FAILED)
		return blank(fb, "no mapping");
	for (size_t i = 0; i < (size_t)stride * PANEL_H; i++)
		px[i] = 0xff000000;
	// the frame turned by 180 degrees around each lens axis (q1splash.c draw())
	const uint32_t *src = (const uint32_t *)frame;
	const int y0 = lens_y - h / 2;
	for (int half = 0; half < 2; half++)
		for (int y = 0; y < h; y++) {
			uint32_t *dst = px + (size_t)(y0 + h - 1 - y) * stride + half * PANEL_W + lens_x[half] - w / 2 + w - 1;
			const uint32_t *s = src + (size_t)y * w;
			for (int x = 0; x < w; x++)
				dst[-x] = s[x] | 0xff000000;
		}
	munmap(px, bsize);
	// on the panels: the display taken over from the bootloader's frame, the two DMA pipes as q1splash and Monado
	if (ioctl(fb, FBIOBLANK, FB_BLANK_UNBLANK) < 0)
		perror("q1logo: FBIOBLANK unblank");
	struct mdp_input_layer layers[2];
	memset(layers, 0, sizeof(layers));
	const uint32_t pipes[2] = {64, 128};
	for (int i = 0; i < 2; i++) {
		struct mdp_input_layer *l = &layers[i];
		l->pipe_ndx = pipes[i];
		l->alpha = 0xff;
		l->blend_op = BLEND_OP_OPAQUE;
		l->color_space = MDP_CSC_ITU_R_709;
		l->src_rect = (struct mdp_rect){i * PANEL_W, 0, PANEL_W, PANEL_H};
		l->dst_rect = (struct mdp_rect){i * PANEL_W, 0, PANEL_W, PANEL_H};
		l->buffer.width = stride;
		l->buffer.height = PANEL_H;
		l->buffer.format = MDP_RGBA_8888;
		l->buffer.planes[0].fd = f.fd;
		l->buffer.planes[0].stride = stride * 4;
		l->buffer.plane_count = 1;
		l->buffer.fence = -1;
	}
	struct mdp_layer_commit c;
	memset(&c, 0, sizeof(c));
	c.version = MDP_COMMIT_VERSION_1_0;
	c.commit_v1.input_layers = layers;
	c.commit_v1.input_layer_cnt = 2;
	c.commit_v1.release_fence = -1;
	c.commit_v1.retire_fence = -1;
	if (ioctl(fb, MSMFB_ATOMIC_COMMIT, &c) < 0) {
		fprintf(stderr, "q1logo: MSMFB_ATOMIC_COMMIT: %s (layer errors %d %d)\n", strerror(errno), layers[0].error_code,
		        layers[1].error_code);
		return blank(fb, "commit failed");
	}
	if (c.commit_v1.retire_fence >= 0)
		close(c.commit_v1.retire_fence);
	if (c.commit_v1.release_fence >= 0)
		close(c.commit_v1.release_fence);
	printf("q1logo: logo on the panels\n");
	fflush(stdout);
	// until q1splash has the pipes (or Monado, or never)
	for (int i = 0; i < GIVE_UP_S * 10; i++) {
		if (access(LIT_FILE, F_OK) == 0) {
			printf("q1logo: handed over to q1splash\n");
			return 0;
		}
		if (access(MONADO_DIR, F_OK) == 0) {
			printf("q1logo: Monado is up: left to it\n");
			return 0;
		}
		usleep(100000);
	}
	return blank(fb, "no boot animation in time");
}
