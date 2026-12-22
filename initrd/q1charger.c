// q1charger: the headset's own charger mode, from initrd/init or the poweroff handoff.
// The bootloader starts the boot image with androidboot.mode=charger when the headset is off and a charger is
// plugged in. The PMIC charges on its own (kernel drivers, no userspace involved), so all that is left is what
// Meta's charger screen does: panels off (they would stay lit with the bootloader's last frame), the power LED
// shows the charge state, a long press on the power key boots normally, unplugging shuts down after 10 s.
// Everything is logged to the kernel log (pstore keeps it).
#include <dirent.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/reboot.h>
#include <poll.h>
#include <stdarg.h>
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
static int panels_off(int handoff)
{
	int fd = open("/dev/fb0", O_RDWR);
	// It appears a few seconds into the boot (fbblank.c). Without it the bootloader's picture stayed on the panels for the
	// whole charge.
	for (int i = 0; i < 100 && fd < 0 && !handoff; i++) {
		usleep(100000);
		fd = open("/dev/fb0", O_RDWR);
	}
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
	}
	int rc = ioctl(fd, FBIOBLANK, FB_BLANK_POWERDOWN);
	say("panels %s", rc ? "blank failed" : "off");
	// the fd stays open: closing the last user could let the driver unblank
	return rc;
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

static void show_state(void)
{
	static char last[96];
	char st[32] = "", cap[16] = "", cur[32] = "", now[96];
	read_str(PS "/battery/status", st, sizeof st);
	read_str(PS "/battery/capacity", cap, sizeof cap);
	read_str(PS "/battery/current_now", cur, sizeof cur);
	int level = cap[0] ? atoi(cap) : -1;
	int full = !strcmp(st, "Full");
	int charging = !strcmp(st, "Charging");
	snprintf(now, sizeof now, "state %s %s%% cur=%s plug=%d", st, cap, cur, plugged());
	if (strcmp(now, last)) {
		say("%s", now);
		snprintf(last, sizeof last, "%s", now);
	}
	if (level >= 0 && level < 10)
		led(70, 0, 0);
	else if (full || (charging && level >= 98))
		led(0, 70, 0);
	else if (charging)
		led(70, 19, 0);
	else
		led(70, 0, 0);  // plugged or not, neither charging nor full (battery fault, hot, charge pause): red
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

	long down = 0, unplug = 0, last = 0;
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
		if (t - last >= 1000) {
			last = t;
			show_state();
			if (!plugged()) {
				if (!unplug) {
					unplug = t;
					say("device unplugged: shutting down in %d s", UNPLUG_MS / 1000);
				} else if (t - unplug >= UNPLUG_MS) {
					say("powering off");
					sys_reboot(LINUX_REBOOT_CMD_POWER_OFF);
					unplug = t;  // retry in 10 s if the call failed
				}
			} else if (unplug) {
				unplug = 0;
				say("shutdown cancelled");
			}
		}
	}
}
