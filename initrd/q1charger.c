// q1charger: the headset's own charger mode, from initrd/init or the poweroff handoff.
// The bootloader starts the boot image with androidboot.mode=charger when the headset is off and a charger is
// plugged in. The PMIC charges on its own (kernel drivers, no userspace involved), so all that is left is what
// Meta's charger does: a battery and its level on the panels for 10 s, then panels off (OLED burns in), again at each
// press of the power key; the power LED shows the charge state; a long press on the power key boots normally;
// unplugging turns the LED and the picture off, and the headset 10 s later.
// Everything is logged to the kernel log (pstore keeps it).
// Until 2026-12-23 the panels stayed off all along and an unplugged headset's LED went red for these 10 s: the user
// took both for a fault.
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/reboot.h>
#include <math.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define PS "/sys/class/power_supply"
#define LED "/sys/class/leds"
#define KEY_HOLD_MS 2000        // power key held this long: reboot (AOSP POWER_ON_KEY_TIME)
#define UNPLUG_MS 10000         // AOSP UNPLUGGED_SHUTDOWN_TIME
#define SHOW_MS 10000           // the level stays on the panels this long
#define MAXFD 8

static int kmsg = -1;

static void say(const char *fmt, ...)
{
	char b[256];
	int n = snprintf(b, sizeof b, "<6>q1charger: ");
	va_list ap;
	va_start(ap, fmt);
	n += vsnprintf(b + n, sizeof b - n - 1, fmt, ap);
	va_end(ap);
	b[n++] = '\n';
	if (kmsg >= 0)
		write(kmsg, b, n);
}

static long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static int read_str(const char *path, char *buf, int len)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -1;
	int n = read(fd, buf, len - 1);
	close(fd);
	if (n < 0)
		return -1;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
		n--;
	buf[n] = 0;
	return n;
}

static void write_int(const char *path, int v)
{
	char b[16];
	int fd = open(path, O_WRONLY);
	if (fd < 0)
		return;
	write(fd, b, snprintf(b, sizeof b, "%d", v));
	close(fd);
}

// Panels off. Same sequence as fbblank.c: the MDSS driver only takes the panels over when a client opens the
// framebuffer, unblanks it and commits a frame; then a black frame, then power down.
static int fb = -1;

static int panels_off(int handoff)
{
	int fd = open("/dev/fb0", O_RDWR);
	// It appears a few seconds into the boot (fbblank.c). Without it the bootloader's picture stayed on the panels for the
	// whole charge.
	for (int i = 0; i < 100 && fd < 0 && !handoff; i++) {
		usleep(100000);
		fd = open("/dev/fb0", O_RDWR);
	}
	fb = fd;
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	// On shutdown Linux already owns the panels. Unblanking here could flash the last VR frame.
	if (handoff && fd >= 0) {
		int rc = ioctl(fd, FBIOBLANK, FB_BLANK_POWERDOWN);
		say("panels %s", rc ? "blank failed" : "off");
		return rc;
	}
	if (fd < 0 || ioctl(fd, FBIOGET_VSCREENINFO, &v) || ioctl(fd, FBIOGET_FSCREENINFO, &f)) {
		say("no framebuffer, panels left as they are");
		return -1;
	}
	ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
	void *mem = mmap(NULL, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (mem != MAP_FAILED) {
		memset(mem, 0, f.smem_len);
		v.yoffset = 0;
		v.activate = FB_ACTIVATE_VBL;
		ioctl(fd, FBIOPAN_DISPLAY, &v);
		usleep(100000);
		munmap(mem, f.smem_len);
	}
	int rc = ioctl(fd, FBIOBLANK, FB_BLANK_POWERDOWN);
	say("panels %s", rc ? "blank failed" : "off");
	// the fd stays open: closing the last user could let the driver unblank
	return rc;
}

// --- the picture: the level and a battery, as in SteamOS's status bar ----------------------------------------------
// The user's choice of 2026-12-23. Everything is drawn from shapes and one font file: the initramfs holds no image.
// SteamOS's measures, in its CSS pixels: text of 16 px, 5 px of space, a battery of 42 x 24 units, 36 units being 22 px.

#define CSS 4                       // our pixels per CSS pixel: 300 in all for "100%" (8 was too big worn)
#define EM (16.f * CSS)             // the text's size
#define UNIT (22.f * CSS / 36)      // a unit of the battery's drawing
#define PIC_W (80 * CSS)
#define PIC_H (19 * CSS)
#define PANEL_W 1440
#define PANEL_H 1600
// the lens axes, as q1logo.c: the picture is centred on them, and the panels are mounted upside down
#define EYE_X 125
static const int lens_x[2] = {PANEL_W / 2 + EYE_X, PANEL_W / 2 - EYE_X}, lens_y = PANEL_H / 2 + 66;

static uint8_t pic[PIC_H][PIC_W][3];

static float minf(float a, float b) { return a < b ? a : b; }
static float maxf(float a, float b) { return a > b ? a : b; }

static float d_line(float x, float y, float ax, float ay, float bx, float by)
{
	float px = x - ax, py = y - ay, dx = bx - ax, dy = by - ay;
	float t = maxf(0, minf(1, (px * dx + py * dy) / (dx * dx + dy * dy)));
	return hypotf(px - t * dx, py - t * dy);
}

// from angle a, len degrees further (0 to the right, 90 down: y goes down)
static float d_arc(float x, float y, float cx, float cy, float r, float a, float len)
{
	float px = x - cx, py = y - cy, at = fmodf(atan2f(py, px) * 57.29578f - a + 720, 360);
	if (at <= len)
		return fabsf(hypotf(px, py) - r);
	float e = (a + len) / 57.29578f, s = a / 57.29578f;
	return minf(hypotf(px - r * cosf(s), py - r * sinf(s)), hypotf(px - r * cosf(e), py - r * sinf(e)));
}

// negative inside
static float d_box(float x, float y, float cx, float cy, float w, float h, float r)
{
	float qx = fabsf(x - cx) - w / 2 + r, qy = fabsf(y - cy) - h / 2 + r;
	return hypotf(maxf(qx, 0), maxf(qy, 0)) + minf(maxf(qx, qy), 0) - r;
}

// Our own digits, for a headset without the font (below): strokes, 1 high and GLYPH_W wide ('%': PERCENT_W)
#define GLYPH_W 0.6f
#define PERCENT_W 0.9f
static float d_glyph(char c, float x, float y)
{
	switch (c) {
	case '0':
		return minf(minf(d_arc(x, y, .3f, .3f, .3f, 180, 180), d_arc(x, y, .3f, .7f, .3f, 0, 180)),
		            minf(d_line(x, y, 0, .3f, 0, .7f), d_line(x, y, .6f, .3f, .6f, .7f)));
	case '1':
		return minf(d_line(x, y, .1f, .22f, .36f, 0), d_line(x, y, .36f, 0, .36f, 1));
	case '2':
		return minf(d_arc(x, y, .3f, .3f, .3f, 185, 220),
		            minf(d_line(x, y, .512f, .512f, .02f, 1), d_line(x, y, .02f, 1, .6f, 1)));
	case '3':
		return minf(d_arc(x, y, .3f, .24f, .24f, 200, 250), d_arc(x, y, .3f, .74f, .26f, 270, 250));
	case '4':
		return minf(d_line(x, y, .4f, 0, 0, .7f),
		            minf(d_line(x, y, 0, .7f, .6f, .7f), d_line(x, y, .4f, 0, .4f, 1)));
	case '5':
		return minf(d_arc(x, y, .28f, .68f, .32f, 215, 290),
		            minf(d_line(x, y, .52f, 0, .07f, 0), d_line(x, y, .07f, 0, .018f, .496f)));
	case '6':
		return minf(d_arc(x, y, .3f, .7f, .3f, 0, 360), d_line(x, y, .054f, .528f, .424f, 0));
	case '7':
		return minf(d_line(x, y, 0, 0, .6f, 0), d_line(x, y, .6f, 0, .2f, 1));
	case '8':
		return minf(d_arc(x, y, .3f, .235f, .235f, 0, 360), d_arc(x, y, .3f, .735f, .265f, 0, 360));
	case '9':
		return minf(d_arc(x, y, .3f, .3f, .3f, 0, 360), d_line(x, y, .546f, .472f, .176f, 1));
	case '%':
		return minf(d_line(x, y, .68f, 0, .22f, 1),
		            minf(d_arc(x, y, .16f, .2f, .16f, 0, 360), d_arc(x, y, .74f, .8f, .16f, 0, 360)));
	}
	return 1e3f;
}

// a pixel covered by a shape at distance d of its edge (negative: inside)
static void cover(uint8_t *px, float d, const uint8_t *rgb)
{
	float a = maxf(0, minf(1, .5f - d));
	for (int i = 0; i < 3; i++)
		px[i] = (uint8_t)(px[i] + (rgb[i] - px[i]) * a + .5f);
}

// negative inside; n corners, x then y
static float d_poly(float x, float y, const float (*p)[2], int n)
{
	float d = 1e9f, sign = 1;
	for (int i = 0, j = n - 1; i < n; j = i++) {
		d = minf(d, d_line(x, y, p[i][0], p[i][1], p[j][0], p[j][1]));
		if ((p[i][1] > y) != (p[j][1] > y) &&
		    x < (p[j][0] - p[i][0]) * (y - p[i][1]) / (p[j][1] - p[i][1]) + p[i][0])
			sign = -sign;
	}
	return sign * d;
}

// SteamOS's font, Motiva Sans Medium: a commercial one, so not in this repository. The installer downloads it from Steam's
// public server (installer/sources.json "charger_font"); init and q1-charge-poweroff.sh put a copy next to us in RAM.
// Read here as far as eleven glyphs need: a file cut short or of another kind reads as zeros and gives no outline.
#ifndef FONT
#define FONT "/q1charger.ttf"
#endif
#define TNUM_0 586      // its digits of equal widths (its feature "tnum"), 0 to 9 in a row: the file's hash is pinned
#define PERCENT 747
#define MAXSEG 2048

static uint8_t *ttf;
static long ttf_len;
static float seg[MAXSEG][4]; // the text's outline, in picture pixels
static int nseg;

static int rd8(long o) { return o >= 0 && o < ttf_len ? ttf[o] : 0; }
static int rd16(long o) { return rd8(o) << 8 | rd8(o + 1); }
static int rs16(long o) { return (int16_t)rd16(o); }
static long rd32(long o) { return (long)rd16(o) << 16 | rd16(o + 2); }

static long table(const char *tag)
{
	for (int i = 0, n = rd16(4); i < n && i < 64; i++)
		if (12 + 16 * i + 16 <= ttf_len && !memcmp(ttf + 12 + 16 * i, tag, 4))
			return rd32(12 + 16 * i + 8);
	return -1;
}

static void add_seg(float ax, float ay, float bx, float by)
{
	if (nseg < MAXSEG && ay != by)
		memcpy(seg[nseg++], (float[4]){ax, ay, bx, by}, sizeof seg[0]);
}

// glyph id's outline, its origin at x, y and k pixels per font unit
static void outline(int id, float x, float y, float k, int depth)
{
	static int flag[512];
	static float px[512], py[512];
	long loca = table("loca"), glyf = table("glyf"), head = table("head");
	int wide = rd16(head + 50);
	if (loca < 0 || glyf < 0 || head < 0 || id >= rd16(table("maxp") + 4))
		return;
	long o = wide ? rd32(loca + 4L * id) : 2L * rd16(loca + 2L * id);
	long e = wide ? rd32(loca + 4L * id + 4) : 2L * rd16(loca + 2L * id + 2);
	if (e <= o)
		return;
	o += glyf;
	int nc = rs16(o);
	o += 10;
	if (nc < 0) { // made of other glyphs, moved (a scale is not needed here)
		for (int more = 1; more && depth < 3;) {
			int fl = rd16(o), part = rd16(o + 2);
			float dx = fl & 1 ? rs16(o + 4) : (int8_t)rd8(o + 4), dy = fl & 1 ? rs16(o + 6) : (int8_t)rd8(o + 5);
			o += fl & 1 ? 8 : 6;
			if (!(fl & 2) || fl & (8 | 0x40 | 0x80))
				return;
			outline(part, x + dx * k, y - dy * k, k, depth + 1);
			more = fl & 0x20;
		}
		return;
	}
	long ends = o;
	int np = nc ? rd16(ends + 2 * nc - 2) + 1 : 0;
	if (np <= 0 || np > 512)
		return;
	o += 2 * nc;
	o += 2 + rd16(o);
	for (int i = 0; i < np;) {
		int f = rd8(o++), n = f & 8 ? rd8(o++) + 1 : 1;
		while (n-- && i < np)
			flag[i++] = f;
	}
	for (int axis = 0; axis < 2; axis++) {
		int v = 0, small = axis ? 4 : 2, same = axis ? 0x20 : 0x10;
		for (int i = 0; i < np; i++) {
			if (flag[i] & small) {
				v += flag[i] & same ? rd8(o) : -rd8(o);
				o++;
			} else if (!(flag[i] & same)) {
				v += rs16(o);
				o += 2;
			}
			*(axis ? &py[i] : &px[i]) = axis ? y - v * k : x + v * k;
		}
	}
	for (int c = 0, first = 0; c < nc; c++) {
		int last = rd16(ends + 2 * c), n = last - first + 1;
		if (n < 2 || last >= np)
			return;
		// from the middle of the last and first points when neither is on the curve
		int s = 0;
		while (s < n && !(flag[first + s] & 1))
			s++;
		int on = s < n;
		int base = on ? s : 0;
		float ax = on ? px[first + s] : (px[first] + px[last]) / 2, ay = on ? py[first + s] : (py[first] + py[last]) / 2;
		float sx = ax, sy = ay, cx = 0, cy = 0;
		int ctl = 0;
		for (int i = on; i <= n; i++) {
			int q = first + (base + i) % n, end = i == n;
			float bx = end ? sx : px[q], by = end ? sy : py[q];
			int curve = !end && !(flag[q] & 1);
			if (ctl) {
				float ex = curve ? (cx + bx) / 2 : bx, ey = curve ? (cy + by) / 2 : by, lx = ax, ly = ay;
				for (int j = 1; j <= 8; j++) {
					float t = j / 8.f, u = 1 - t;
					float nx = u * u * ax + 2 * u * t * cx + t * t * ex, ny = u * u * ay + 2 * u * t * cy + t * t * ey;
					add_seg(lx, ly, nx, ny);
					lx = nx, ly = ny;
				}
				ax = ex, ay = ey;
			} else if (!curve) {
				add_seg(ax, ay, bx, by);
				ax = bx, ay = by;
			}
			ctl = curve;
			if (curve)
				cx = bx, cy = by;
		}
		first = last + 1;
	}
}

static void load_font(void)
{
	int fd = open(FONT, O_RDONLY);
	long n = fd < 0 ? 0 : lseek(fd, 0, SEEK_END);
	if (n > 0 && n < 4 << 20 && (ttf = malloc(n)) && lseek(fd, 0, SEEK_SET) == 0 && read(fd, ttf, n) == n)
		ttf_len = n;
	if (fd >= 0)
		close(fd);
	outline(TNUM_0, 0, 0, 1, 0);
	if (!nseg)
		ttf_len = 0;
	say(ttf_len ? "SteamOS's font" : "no font: our own digits");
}

// the outline filled (non-zero winding), over what the picture holds
static void fill_outline(const uint8_t *rgb)
{
	enum { SUB = 5 };
	for (int j = 0; j < PIC_H; j++) {
		float cov[PIC_W] = {0};
		for (int s = 0; s < SUB; s++) {
			float y = j + (s + .5f) / SUB, x[64];
			int dir[64], n = 0;
			for (int i = 0; i < nseg && n < 64; i++) {
				const float *g = seg[i];
				if ((g[1] <= y) == (g[3] <= y))
					continue;
				float at = g[0] + (g[2] - g[0]) * (y - g[1]) / (g[3] - g[1]);
				int k = n++;
				for (; k > 0 && x[k - 1] > at; k--)
					x[k] = x[k - 1], dir[k] = dir[k - 1];
				x[k] = at, dir[k] = g[1] < g[3] ? 1 : -1;
			}
			for (int i = 0, w = 0; i + 1 < n; i++) {
				w += dir[i];
				float a = maxf(x[i], 0), b = minf(x[i + 1], PIC_W);
				for (int p = (int)a; w && p < b; p++)
					cov[p] += (minf(b, p + 1) - maxf(a, p)) / SUB;
			}
		}
		for (int i = 0; i < PIC_W; i++)
			if (cov[i] > 0)
				cover(pic[j][i], .5f - minf(cov[i], 1), rgb);
	}
}

static float advance(char c) { return (c == '%' ? .808f : .65f) * EM; } // the font's

// the text from x on, base being the line it stands on
static void draw_text(const char *t, float x, float base, const uint8_t *rgb)
{
	nseg = 0;
	for (; *t; x += advance(*t++)) {
		if (ttf_len) {
			outline(*t == '%' ? PERCENT : TNUM_0 + *t - '0', x, base, EM / 1000, 0);
			continue;
		}
		const float bold = .095f * EM, h = .7f * EM - bold, gx = x + (advance(*t) - (*t == '%' ? PERCENT_W : GLYPH_W) * h) / 2;
		for (int j = 0; j < PIC_H; j++)
			for (int i = (int)x; i < x + advance(*t) && i < PIC_W; i++)
				cover(pic[j][i], h * d_glyph(*t, (i + .5f - gx) / h, (j + .5f - base + .7f * EM - bold / 2) / h) - bold / 2, rgb);
	}
	fill_outline(rgb);
}

// Green, pink from 20 % down; a bolt while it charges, a tick once full. The shapes are drawn from the icon's proportions.
enum { IDLE, CHARGING, FULL };
static void draw_level(int level, int state)
{
	static const uint8_t white[3] = {255, 255, 255}, green[3] = {0x59, 0xbf, 0x40}, pink[3] = {0xe0, 0x1d, 0x79};
	static const float bolt[][2] = {{16, 14}, {21, 5}, {21, 10}, {26, 10}, {21, 19}, {21, 14}};
	static const float tick[][2] = {{23.6f, 7.3f}, {18.4f, 12.8f}, {16, 10.4f}, {14.2f, 12.3f}, {18.4f, 16.7f}, {25.4f, 9.3f}};
	const float u = UNIT, mid = PIC_H / 2.f; // the middle of the bar
	char t[8];
	level = level < 0 ? 0 : level > 100 ? 100 : level;
	snprintf(t, sizeof t, "%d%%", level);
	float text = 5 * CSS;
	for (const char *c = t; *c; c++)
		text += advance(*c);
	const float left = (PIC_W - text - 42 * u) / 2, x0 = left + text, y0 = mid + .5f * CSS - 12 * u;
	const float in_w = state == FULL ? 27 : 27 * level / 100.f;
	memset(pic, 0, sizeof pic);
	for (int j = 0; j < PIC_H; j++)
		for (int i = (int)x0 - 1; i < PIC_W; i++) {
			uint8_t *px = pic[j][i];
			float x = (i + .5f - x0) / u, y = (j + .5f - y0) / u;
			float body = maxf(d_box(x, y, 19.5f, 12, 39, 24, 0), -d_box(x, y, 19.5f, 12, 33, 18, 0));
			cover(px, u * minf(body, d_box(x, y, 40, 12, 4, 8, 0)), white);
			cover(px, u * d_box(x, y, 6 + in_w / 2, 12, in_w, 12, 0), level <= 20 && state != FULL ? pink : green);
			if (state != IDLE)
				cover(px, u * (state == FULL ? d_poly(x, y, tick, 6) : d_poly(x, y, bolt, 6)), white);
		}
	draw_text(t, left, mid + .375f * EM, white); // (.99 - .24) / 2: the font's ascent and descent around the middle
}

static uint8_t *fb_mem;
static struct fb_var_screeninfo fb_v;
static struct fb_fix_screeninfo fb_f;
static int lit;

// Each time it shows, the picture is a few pixels away from its last place, the same way for both eyes (another way would
// change its depth): the same pixels of an OLED panel lit at every charge would wear first.
#define SHIFT 8 // at most, each way
static int shift_x, shift_y;

static void shift_picture(void)
{
	struct timespec t;
	int x = shift_x, y = shift_y;
	do {
		clock_gettime(CLOCK_MONOTONIC, &t);
		uint32_t r = (uint32_t)(t.tv_nsec / 100) * 2654435761u;
		shift_x = (int)((r >> 8) % (2 * SHIFT + 1)) - SHIFT;
		shift_y = (int)((r >> 20) % (2 * SHIFT + 1)) - SHIFT;
	} while (shift_x == x && shift_y == y);
}

// the picture at a brightness of num/den, in the buffer that is not shown, then on the panels
static int commit(int num, int den)
{
	static int buf;
	buf = fb_v.yres_virtual >= 2 * fb_v.yres ? !buf : 0;
	uint8_t *base = fb_mem + (size_t)buf * fb_v.yres * fb_f.line_length;
	for (int eye = 0; eye < 2; eye++)
		for (int y = 0; y < PIC_H; y++) {
			uint32_t *row = (uint32_t *)(base + (size_t)(lens_y + shift_y + PIC_H / 2 - 1 - y) * fb_f.line_length) +
			                eye * PANEL_W + lens_x[eye] + shift_x + PIC_W / 2 - 1;
			for (int x = 0; x < PIC_W; x++) {
				const uint8_t *p = pic[y][x];
				row[-x] = (uint32_t)(p[0] * num / den) << fb_v.red.offset |
				          (uint32_t)(p[1] * num / den) << fb_v.green.offset |
				          (uint32_t)(p[2] * num / den) << fb_v.blue.offset |
				          (fb_v.transp.length ? 0xffu << fb_v.transp.offset : 0);
			}
		}
	fb_v.yoffset = buf * fb_v.yres;
	fb_v.activate = FB_ACTIVATE_VBL;
	return ioctl(fb, FBIOPAN_DISPLAY, &fb_v);
}

#define FADE 24 // frames

static void screen_off(void)
{
	if (!lit)
		return;
	for (int i = FADE - 1; i >= 0; i--) {
		commit(i, FADE);
		usleep(14000);
	}
	usleep(30000);
	say("panels %s", ioctl(fb, FBIOBLANK, FB_BLANK_POWERDOWN) ? "blank failed" : "off");
	lit = 0;
}

// draw_level's picture on the panels, which come up black (no old frame shows) and fade in
static void screen_on(void)
{
	if (fb < 0)
		return;
	if (lit) {
		commit(1, 1);
		return;
	}
	if (!fb_mem) {
		if (ioctl(fb, FBIOGET_VSCREENINFO, &fb_v) || ioctl(fb, FBIOGET_FSCREENINFO, &fb_f) ||
		    fb_v.xres != 2 * PANEL_W || fb_v.yres != PANEL_H || fb_v.bits_per_pixel != 32) {
			say("no level on the panels: not their framebuffer");
			return;
		}
		void *m = mmap(NULL, fb_f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
		if (m == MAP_FAILED) {
			say("no level on the panels: no framebuffer memory");
			return;
		}
		fb_mem = m;
	}
	memset(fb_mem, 0, fb_f.smem_len);
	shift_picture();
	write_int(LED "/lcd-backlight/brightness", 127); // the bootloader's: SteamOS leaves its own
	if (ioctl(fb, FBIOBLANK, FB_BLANK_UNBLANK)) {
		say("no level on the panels: unblank failed");
		return;
	}
	lit = 1;
	int rc = 0;
	for (int i = 0; i <= FADE; i++) {
		rc |= commit(i, FADE);
		usleep(14000);
	}
	say("level on the panels, %+d %+d%s", shift_x, shift_y, rc ? ", with errors" : "");
}

// power LED, colours and scale of device/holo-battery.sh (Meta's: max brightness 70)
static void led(int r, int g, int b)
{
	static int cur[3] = {-1, -1, -1};
	int n[3] = {r, g, b};
	static const char *p[3] = {LED "/red/brightness", LED "/green/brightness", LED "/blue/brightness"};
	for (int i = 0; i < 3; i++)
		if (cur[i] != n[i]) {
			write_int(p[i], n[i]);
			cur[i] = n[i];
		}
}

static int plugged(void);

static void show_state(int on)
{
	static char last[96];
	static int drawn = -1;
	char st[32] = "", cap[16] = "", now[96];
	read_str(PS "/battery/status", st, sizeof st);
	read_str(PS "/battery/capacity", cap, sizeof cap);
	int level = cap[0] ? atoi(cap) : -1;
	int charging = !strcmp(st, "Charging");
	int full = !strcmp(st, "Full") || (charging && level >= 98);
	snprintf(now, sizeof now, "state %s %s%% plug=%d", st, cap, on);
	if (strcmp(now, last)) {
		say("%s", now);
		snprintf(last, sizeof last, "%s", now);
	}
	if (!on)
		led(0, 0, 0);   // about to turn off: no colour of a charge, no red of a fault either
	else if (level >= 0 && level < 10)
		led(70, 0, 0);
	else if (full)
		led(0, 70, 0);
	else if (charging)
		led(70, 19, 0);
	else
		led(70, 0, 0);  // plugged, neither charging nor full (battery fault, hot, charge pause): red
	int state = !strcmp(st, "Full") || level >= 100 ? FULL : charging ? CHARGING : IDLE, key = level * 4 + state;
	if (key != drawn) {
		drawn = key;
		draw_level(level, state);
		if (lit)
			screen_on();
	}
}

// any supply other than the battery that is online (usb, dc, usb_pd, ...)
static int plugged(void)
{
	DIR *d = opendir(PS);
	struct dirent *e;
	int on = 0;
	while (d && (e = readdir(d))) {
		char p[300], v[8];
		if (e->d_name[0] == '.' || !strcmp(e->d_name, "battery"))
			continue;
		snprintf(p, sizeof p, PS "/%s/online", e->d_name);
		if (read_str(p, v, sizeof v) > 0 && v[0] == '1')
			on = 1;
	}
	if (d)
		closedir(d);
	return on;
}

// every input device that can send KEY_POWER (qpnp_pon on this headset)
static int open_keys(int *fds)
{
	int n = 0;
	for (int i = 0; i < 32 && n < MAXFD; i++) {
		char p[32];
		unsigned long bits[KEY_MAX / (8 * sizeof(long)) + 1];
		snprintf(p, sizeof p, "/dev/input/event%d", i);
		int fd = open(p, O_RDONLY);
		if (fd < 0)
			continue;
		memset(bits, 0, sizeof bits);
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) >= 0 &&
		    (bits[KEY_POWER / (8 * sizeof(long))] >> (KEY_POWER % (8 * sizeof(long)))) & 1) {
			fds[n++] = fd;
			say("power key on %s", p);
		} else
			close(fd);
	}
	return n;
}

static void sys_reboot(int cmd)
{
	sync();
	syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, cmd, NULL);
}

int main(int argc, char **argv)
{
	int handoff = argc == 2 && !strcmp(argv[1], "--handoff");
	if (argc == 2 && !strcmp(argv[1], "--check")) {
		// Only external power decides (2026-12-18): a missing power key must not send a plugged-in
		// shutdown back to hardware poweroff, where firmware boots Meta's (stuck) charger screen.
		return !plugged();
	}
	if (argc > 1 && !handoff)
		return 2;
	kmsg = open("/dev/kmsg", O_WRONLY);
	say("started%s", handoff ? " from poweroff" : "");
	if (panels_off(handoff) && handoff)
		return 1;
	int fds[MAXFD], nfd = open_keys(fds);
	// Power may have disappeared while systemd was detaching filesystems.
	if (handoff && !plugged())
		return 1;
	if (!nfd)
		say("no power key device: only the unplug shutdown works");

	long down = 0, unplug = 0, last = 0, off_at = now_ms() + SHOW_MS;
	load_font();
	show_state(1);
	screen_on();
	for (;;) {
		struct pollfd pf[MAXFD];
		for (int i = 0; i < nfd; i++)
			pf[i] = (struct pollfd){fds[i], POLLIN, 0};
		poll(pf, nfd, 200);
		for (int i = 0; i < nfd; i++) {
			struct input_event ev;
			while (pf[i].revents & POLLIN && read(fds[i], &ev, sizeof ev) == sizeof ev) {
				if (ev.type == EV_KEY && ev.code == KEY_POWER && ev.value != 2) {
					down = ev.value ? now_ms() : 0;
					say("power key %s", ev.value ? "down" : "up");
					if (ev.value && !unplug) {
						screen_on();
						off_at = now_ms() + SHOW_MS;
					}
				}
				struct pollfd one = {fds[i], POLLIN, 0};
				if (poll(&one, 1, 0) <= 0)
					break;
			}
		}
		long t = now_ms();
		if (down && t - down >= KEY_HOLD_MS) {
			say("power key held, rebooting");
			sys_reboot(LINUX_REBOOT_CMD_RESTART);
			down = 0;
		}
		if (t >= off_at)
			screen_off();
		if (t - last >= 1000 || (unplug && t - last >= 200)) {
			last = t;
			int on = plugged();
			show_state(on);
			if (!on) {
				if (!unplug) {
					unplug = t;
					screen_off();
					say("device unplugged: shutting down in %d s", UNPLUG_MS / 1000);
				} else if (t - unplug >= UNPLUG_MS) {
					say("powering off");
					sys_reboot(LINUX_REBOOT_CMD_POWER_OFF);
					unplug = t;  // retry in 10 s if the call failed
				}
			} else if (unplug) {
				unplug = 0;
				say("shutdown cancelled");
				screen_on();
				off_at = now_ms() + SHOW_MS;
			}
		}
	}
}
