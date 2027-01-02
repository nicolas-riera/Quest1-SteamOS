// q1bootmenu: tiny on-device dual-boot selector for the Quest 1 initramfs.
//
// Draws a low-brightness mark on both panels, reads the volume keys from gpio-keys/qpnp_pon and the power key
// from qpnp_pon, never grabs a device, and exits:
//   0  SteamOS chosen
//   1  Horizon OS chosen
//   2  no key in time (the caller uses the saved choice)
// Usage: q1bootmenu [steamos|horizon]
//
// OLED note: the mark is small and dim and the panels are blanked on the way out. No partition, boot slot or misc
// block is touched.
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef MENU_TIMEOUT_MS
#define MENU_TIMEOUT_MS 5000
#endif
// The whole menu ends on its own after this long, however often a volume key repeats (a held key
// repeats through the kernel's autorepeat and would otherwise reset the 5 s each time): a headset
// left on the menu in a pocket does not sit there draining the screen and the battery for ever.
#ifndef MENU_MAX_MS
#define MENU_MAX_MS 60000
#endif
#ifndef INPUT_DIR
#define INPUT_DIR "/dev/input"
#endif
#ifndef FB_PATH
#define FB_PATH "/dev/fb0"
#endif
#ifndef FB_TRIES
#define FB_TRIES 100
#endif
#define MAXFD 8
#define PANEL_W 1440
#define PANEL_H 1600
#define EYE_X 125

static long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void dbg(const char *fmt, ...)
{
	char b[256];
	va_list ap;
	int n = snprintf(b, sizeof b, "<6>q1bootmenu: ");
	if (n < 0)
		n = 0;
	if (n > (int)sizeof b - 1)
		n = sizeof b - 1;
	va_start(ap, fmt);
	int m = vsnprintf(b + n, sizeof b - n - 1, fmt, ap);
	va_end(ap);
	if (m > 0) {
		n += m;
		if (n > (int)sizeof b - 1)
			n = sizeof b - 1;
	}
	if (n < (int)sizeof b - 1)
		b[n++] = '\n';
	int fd = open("/dev/kmsg", O_WRONLY);
	if (fd >= 0) {
		(void)!write(fd, b, n);
		close(fd);
	}
}

static int fb = -1;
static uint8_t *fb_mem;
static struct fb_var_screeninfo fb_v;
static struct fb_fix_screeninfo fb_f;
static int lit;

static void put_rect(int panel, int cx, int cy, int w, int h, int r, int g, int b)
{
	if (fb_mem == MAP_FAILED || fb < 0 || fb_v.bits_per_pixel != 32)
		return;
	const int stride = fb_f.line_length / 4;
	uint32_t *row = (uint32_t *)fb_mem;
	const uint32_t px = ((uint32_t)(r & 0xff) << fb_v.red.offset) |
	                     ((uint32_t)(g & 0xff) << fb_v.green.offset) |
	                     ((uint32_t)(b & 0xff) << fb_v.blue.offset) |
	                     (fb_v.transp.length ? 0xffu << fb_v.transp.offset : 0);
	int x0 = panel * PANEL_W + cx - w / 2, x1 = x0 + w;
	int y0 = cy - h / 2, y1 = y0 + h;
	if (x0 < panel * PANEL_W) x0 = panel * PANEL_W;
	if (x1 > (panel + 1) * PANEL_W) x1 = (panel + 1) * PANEL_W;
	if (y0 < 0) y0 = 0;
	if (y1 > PANEL_H) y1 = PANEL_H;
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			row[(size_t)y * stride + x] = px;
}

// One bar: SteamOS (blue). Two bars: Horizon OS (warm red). Drawn near each lens axis.
static void draw_choice(int horizon)
{
	if (fb_mem == MAP_FAILED || fb < 0)
		return;
	memset(fb_mem, 0, fb_f.smem_len);
	for (int eye = 0; eye < 2; eye++) {
		// put_rect adds the panel offset itself; lens axes are relative to each panel.
		int cx = eye ? PANEL_W / 2 - EYE_X : PANEL_W / 2 + EYE_X;
		if (!horizon) {
			put_rect(eye, cx, PANEL_H / 2, 620, 160, 10, 62, 150);
		} else {
			put_rect(eye, cx, PANEL_H / 2 - 100, 620, 120, 165, 40, 10);
			put_rect(eye, cx, PANEL_H / 2 + 100, 620, 120, 165, 40, 10);
		}
	}
	if (!lit) {
		int fd = open("/sys/class/leds/lcd-backlight/brightness", O_WRONLY);
		if (fd >= 0) {
			(void)!write(fd, "32", 2);
			close(fd);
		}
		ioctl(fb, FBIOBLANK, FB_BLANK_UNBLANK);
		lit = 1;
	}
	if (ioctl(fb, FBIOPAN_DISPLAY, &fb_v) < 0 && errno != EINTR)
		dbg("FBIOPAN_DISPLAY failed: %d", errno);
}

static void open_fb(void)
{
	for (int i = 0; i < FB_TRIES && fb < 0; i++) {
		fb = open(FB_PATH, O_RDWR);
		if (fb < 0)
			usleep(100000);
	}
	if (fb < 0) {
		dbg("no framebuffer %s", FB_PATH);
		return;
	}
	if (ioctl(fb, FBIOGET_VSCREENINFO, &fb_v) || ioctl(fb, FBIOGET_FSCREENINFO, &fb_f)) {
		dbg("framebuffer ioctl failed");
		close(fb);
		fb = -1;
		return;
	}
	if (fb_v.xres != 2 * PANEL_W || fb_v.yres != PANEL_H || fb_v.bits_per_pixel != 32) {
		dbg("unexpected framebuffer %dx%d %dbpp", (int)fb_v.xres, (int)fb_v.yres, (int)fb_v.bits_per_pixel);
		close(fb);
		fb = -1;
		return;
	}
	void *m = mmap(NULL, fb_f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
	fb_mem = m == MAP_FAILED ? MAP_FAILED : (uint8_t *)m;
	dbg("framebuffer %dx%d %dbpp", (int)fb_v.xres, (int)fb_v.yres, (int)fb_v.bits_per_pixel);
}

static int key_supported(int fd, int code)
{
	unsigned long bits[KEY_MAX / (8 * sizeof(long)) + 1];
	memset(bits, 0, sizeof bits);
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) < 0)
		return 0;
	return (bits[code / (8 * sizeof(long))] >> (code % (8 * sizeof(long)))) & 1;
}

// Wait briefly for the key devices: they can be registered just before or just after init starts.
static int open_keys(int *fds)
{
	int wait_ms = MENU_TIMEOUT_MS < 1500 ? MENU_TIMEOUT_MS : 1500;
	int waited = 0;
	for (;;) {
		int n = 0, seen = 0;
		for (int i = 0; i < 32 && n < MAXFD; i++) {
			char p[64];
			snprintf(p, sizeof p, INPUT_DIR "/event%d", i);
			int fd = open(p, O_RDONLY | O_NONBLOCK);
			if (fd < 0)
				continue;
			if (key_supported(fd, KEY_POWER) || key_supported(fd, KEY_VOLUMEUP) || key_supported(fd, KEY_VOLUMEDOWN)) {
				if (key_supported(fd, KEY_POWER)) seen |= 1;
				if (key_supported(fd, KEY_VOLUMEUP)) seen |= 2;
				if (key_supported(fd, KEY_VOLUMEDOWN)) seen |= 4;
				fds[n++] = fd;
			} else
				close(fd);
		}
		// Wait for power and both volume keys on hardware, or until no devices exist (tests).
		if (seen == 7 || n == 0 || waited >= wait_ms)
			return n;
		for (int i = 0; i < n; i++)
			close(fds[i]);
		usleep(50000);
		waited += 50;
	}
}

static int stdin_is_escape(void)
{
#ifdef Q1_MENU_TEST
	struct stat st;
	if (fstat(STDIN_FILENO, &st) < 0)
		return 0;
	return S_ISFIFO(st.st_mode) || S_ISREG(st.st_mode) || S_ISSOCK(st.st_mode);
#else
	return 0;
#endif
}

int main(int argc, char **argv)
{
	int horizon = 0;
	if (argc > 1 && !strcmp(argv[1], "horizon"))
		horizon = 1;
	else if (argc > 1 && strcmp(argv[1], "steamos"))
		return 2;
	int initial = horizon, toggled = 0;

	int fds[MAXFD], nfd = open_keys(fds);
	// The user held power+volume-down to get here: those presses are still in the devices' queues (each
	// holds 64 events). Draining them before the menu starts keeps a held button from being counted as a
	// choice; a later press is a real one. Each device gets its own deadline, so one chatty device cannot
	// eat the whole drain and leave a later device's held press to be counted.
	for (int i = 0; i < nfd; i++) {
		long drain_end = now_ms() + 500;
		struct input_event ev;
		while (now_ms() < drain_end) {
			ssize_t r = read(fds[i], &ev, sizeof ev);
			if (r != sizeof ev)
				break;
		}
	}
	int use_stdin = stdin_is_escape();
	dbg("start saved=%s keys=%d stdin=%d", horizon ? "horizon" : "steamos", nfd, use_stdin);
	open_fb();
	if (fb_mem == MAP_FAILED) {
		if (fb >= 0)
			close(fb);
		fb = -1;
	}
	draw_choice(horizon);
	long began = now_ms();
	long end = now_ms() + MENU_TIMEOUT_MS;
	for (;;) {
		long left = end - now_ms();
		if (left <= 0)
			break;
		if (now_ms() - began > MENU_MAX_MS) {
			dbg("menu ran its %d s: the saved choice", MENU_MAX_MS / 1000);
			horizon = initial;
			toggled = 0;
			break;
		}
		struct pollfd pf[MAXFD + 1];
		int nf = 0;
		for (int i = 0; i < nfd; i++)
			pf[nf++] = (struct pollfd){fds[i], POLLIN, 0};
		int stdin_idx = -1;
		if (use_stdin)
			stdin_idx = nf, pf[nf++] = (struct pollfd){STDIN_FILENO, POLLIN, 0};
		int pr = poll(pf, nf, (int)(left > 200 ? 200 : left));
		if (pr < 0 && errno != EINTR)
			break;
		// a line on stdin is a development/test escape hatch ("steamos" or "horizon"): built only into the
		// test binary (make Q1_MENU_TEST=1), never into the shipped initramfs, where stdin is the kernel's
		// console and a pipe to this menu is nobody's to answer
#ifdef Q1_MENU_TEST
		if (stdin_idx >= 0 && (pf[stdin_idx].revents & (POLLIN | POLLHUP))) {
			char line[32] = {0};
			if (fgets(line, sizeof line, stdin)) {
				if (!strncmp(line, "horizon", 7))
					horizon = 1;
				else if (!strncmp(line, "steamos", 7))
					horizon = 0;
				else
					return 2;
				goto chosen;
			}
			use_stdin = 0;
		}
#endif
		for (int i = 0; i < nfd; i++) {
			if (!(pf[i].revents & POLLIN))
				continue;
			struct input_event ev;
			while (read(fds[i], &ev, sizeof ev) == sizeof ev) {
				if (ev.type != EV_KEY || ev.value != 1)
					continue;
				if (ev.code == KEY_VOLUMEUP || ev.code == KEY_VOLUMEDOWN) {
					horizon = !horizon;
					toggled = 1;
					dbg("volume key %d: %s", ev.code, horizon ? "horizon" : "steamos");
					draw_choice(horizon);
					end = now_ms() + MENU_TIMEOUT_MS;
				} else if (ev.code == KEY_POWER) {
					dbg("power key: %s", horizon ? "horizon" : "steamos");
					goto chosen;
				}
			}
		}
	}
	dbg("timeout: %s", horizon ? "horizon" : "steamos");
	if (nfd == 0 && fb < 0) {
		// no usable input or panels: let the caller keep the saved default
		return 2;
	}
	if (toggled) {
		// The user moved the marker but never confirmed: on a timeout the docs promise the saved choice
		// (initrd/init, docs/dual-boot.md), not the one the marker sat on when the time ran out.
		horizon = initial;
		dbg("timeout after a toggle: back to the saved choice %s", horizon ? "horizon" : "steamos");
	}
chosen:
	for (int i = 0; i < nfd; i++)
		close(fds[i]);
	if (fb >= 0) {
		memset(fb_mem, 0, fb_f.smem_len);
		ioctl(fb, FBIOPAN_DISPLAY, &fb_v);
		usleep(50000);
		ioctl(fb, FBIOBLANK, FB_BLANK_POWERDOWN);
		munmap(fb_mem, fb_f.smem_len);
		close(fb);
	}
	return horizon ? 1 : 0;
}
