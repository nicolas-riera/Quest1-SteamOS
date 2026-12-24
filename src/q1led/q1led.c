// q1-led: the Quest 1's power LED (the PMI8998 RGB LED, /sys/class/leds/{red,green,blue}) and its effects.
//
// A daemon owns the LED (`q1-led daemon`, quest1-led.service, device/holo-battery.sh) and draws one effect, chosen in
// /etc/quest1/led.conf (key=value lines; `q1-led set key=value...` edits it, the daemon follows within 0.25 s). The
// default effect is the headset's battery state as on the stock Quest 1 (what q1-battery did until 2026-12-04):
// red under 10 % (charging too), orange charging, green full, white on battery, off in standby unless charging. The
// other effects are the usual ones of RGB tools (OpenRGB's effects, keyboard and case lighting) that make sense for a
// single LED: static, breathing, spectrum cycle, strobe, blink, heartbeat, gradient, jump, random, candle, fire,
// twinkle, police, lightning, sunrise, swap, battery gauge, CPU/GPU load, temperature, audio (the sound's level).
// Above the effect, unless turned off: the low-battery warning (red under 10 % on battery) and standby (`standby`).
//
// At boot, while the boot animation plays (q1splash says so in BOOT_ANIM, `q1-led bootanim` to try it), a short white and
// blue animation goes over all of this and hands back to it (boot_step, docs/power-led.md).
//
// Cost: the LED is written only when a channel changes, 50 times a second at most while an effect moves; a static
// effect sleeps (the config and the battery are checked every 0.25 s and 1 s).
//
// Build: gcc -std=gnu11 -O2 -Wall -Wextra -o q1-led q1led.c -lm
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../vklayer-steamvr/quest1_logcap.h" // q1_log_enabled: quest1-log's switch

#define CONF "/etc/quest1/led.conf"
#define LEDS "/sys/class/leds"
#define PSY "/sys/class/power_supply"
#define STANDBY "/run/quest1-standby"
#define BYE_PID "/run/q1-led-bye.pid"
//! While the boot animation plays: the CLOCK_MONOTONIC time of its first frame (src/q1splash/q1splash.c writes and removes it)
#define BOOT_ANIM "/run/quest1-boot-anim"
#define STOCK_BRIGHTNESS 0.2745f // Meta's light HAL scales each channel by 70/255
#define MAX_COLORS 8

// --- configuration --------------------------------------------------------------------------------------------------

struct rgb
{
	float r, g, b; // duty ratios 0..1 before the brightness
};

struct conf
{
	char effect[32];
	bool override;    // false: the battery colours, `effect` is kept. Not in the file: true for an effect other than them
	char shown[32];   // the effect drawn: effect, or battery while override is off
	struct rgb colors[MAX_COLORS];
	int ncolors;
	float speed;      // effect speed multiplier
	float brightness; // the LED's top, 0..1 of its 255 steps
	float floor_;     // lowest level of the fading effects (breathing...), 0..1
	bool alerts;      // the low-battery warning over the effect
	char standby[16]; // "battery" (stock: battery colours while charging, else off), "off", "effect"
	char source[16];  // load: "gpu" or "cpu"
};

static void conf_defaults(struct conf *c)
{
	memset(c, 0, sizeof(*c));
	strcpy(c->effect, "battery");
	c->colors[0] = (struct rgb){1, 1, 1};
	c->ncolors = 0; // none given: each effect's own
	c->speed = 1;
	c->brightness = STOCK_BRIGHTNESS;
	c->floor_ = 0;
	c->alerts = true;
	strcpy(c->standby, "battery");
	strcpy(c->source, "gpu");
}

static const struct
{
	const char *name;
	uint32_t rgb;
} named[] = {
    {"red", 0xff0000},    {"green", 0x00ff00},  {"blue", 0x0000ff},   {"white", 0xffffff}, {"orange", 0xff4600},
    {"yellow", 0xffc800}, {"cyan", 0x00ffff},   {"magenta", 0xff00ff}, {"purple", 0x8000ff}, {"pink", 0xff3070},
    {"warm", 0xff8030},   {"black", 0x000000},  {"off", 0x000000},
};

static bool parse_color(const char *s, struct rgb *out)
{
	while (*s == ' ' || *s == '#')
		s++;
	for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); i++)
		if (!strcasecmp(s, named[i].name)) {
			uint32_t v = named[i].rgb;
			*out = (struct rgb){(v >> 16 & 255) / 255.0f, (v >> 8 & 255) / 255.0f, (v & 255) / 255.0f};
			return true;
		}
	char *end;
	unsigned long v = strtoul(s, &end, 16);
	if (end - s != 6)
		return false;
	*out = (struct rgb){(v >> 16 & 255) / 255.0f, (v >> 8 & 255) / 255.0f, (v & 255) / 255.0f};
	return true;
}

static float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }

static bool override_given; // the file has the key (conf_load)

static void conf_line(struct conf *c, char *line)
{
	char *eq = strchr(line, '=');
	if (!eq || line[0] == '#')
		return;
	*eq = 0;
	char *k = line, *v = eq + 1;
	while (*k == ' ')
		k++;
	for (char *e = k + strlen(k); e > k && isspace((unsigned char)e[-1]);)
		*--e = 0;
	while (*v == ' ')
		v++;
	for (char *e = v + strlen(v); e > v && isspace((unsigned char)e[-1]);)
		*--e = 0;
	if (!strcmp(k, "effect"))
		snprintf(c->effect, sizeof(c->effect), "%s", v);
	else if (!strcmp(k, "override")) {
		c->override = strcmp(v, "0") && strcasecmp(v, "off") && strcasecmp(v, "false");
		override_given = true;
	}
	else if (!strcmp(k, "color") || !strcmp(k, "colors")) {
		c->ncolors = 0;
		for (char *t = strtok(v, ", "); t && c->ncolors < MAX_COLORS; t = strtok(NULL, ", "))
			if (parse_color(t, &c->colors[c->ncolors]))
				c->ncolors++;
	} else if (!strcmp(k, "speed"))
		c->speed = clampf(strtof(v, NULL), 0.05f, 20);
	else if (!strcmp(k, "brightness"))
		c->brightness = clampf(strtof(v, NULL), 0, 1);
	else if (!strcmp(k, "floor"))
		c->floor_ = clampf(strtof(v, NULL), 0, 1);
	else if (!strcmp(k, "alerts"))
		c->alerts = strcmp(v, "0") && strcasecmp(v, "off") && strcasecmp(v, "false");
	else if (!strcmp(k, "standby"))
		snprintf(c->standby, sizeof(c->standby), "%s", v);
	else if (!strcmp(k, "source"))
		snprintf(c->source, sizeof(c->source), "%s", v);
}

static void conf_load(struct conf *c, const char *path)
{
	conf_defaults(c);
	override_given = false;
	FILE *f = fopen(path, "r");
	if (f) {
		char line[512];
		while (fgets(line, sizeof(line), f))
			conf_line(c, line);
		fclose(f);
	}
	// off until someone turns it on: the quick menu showed it on after a fresh install (the user, 2026-12-23)
	if (!override_given)
		c->override = strcmp(c->effect, "battery") != 0;
	snprintf(c->shown, sizeof(c->shown), "%s", c->override ? c->effect : "battery");
}

// --- the headset's state --------------------------------------------------------------------------------------------

static int read_int(const char *path, int def)
{
	char b[64];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return def;
	ssize_t n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 0)
		return def;
	b[n] = 0;
	return atoi(b);
}

static bool read_str(const char *path, char *b, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	ssize_t n = read(fd, b, len - 1);
	close(fd);
	if (n <= 0)
		return false;
	b[n] = 0;
	b[strcspn(b, "\n")] = 0;
	return true;
}

struct sys
{
	int level;     // battery %
	bool charging; // charging or full, or plugged in
	bool full;
	bool standby;
	float load;  // 0..1 (source)
	float temp;  // °C, the hottest SoC sensor
	float audio; // 0..1 level
};

static void read_battery(struct sys *s)
{
	char st[32] = "";
	s->level = read_int(PSY "/battery/capacity", 50);
	read_str(PSY "/battery/status", st, sizeof(st));
	bool ac = read_int(PSY "/usb/online", 0) || read_int(PSY "/dc/online", 0);
	s->full = !strcmp(st, "Full");
	s->charging = s->full || !strcmp(st, "Charging") || ac;
	s->standby = access(STANDBY, F_OK) == 0;
}

static float read_cpu_load(void)
{
	static unsigned long long pidle, ptotal;
	FILE *f = fopen("/proc/stat", "r");
	if (!f)
		return 0;
	unsigned long long v[8] = {0};
	int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
	               &v[7]);
	fclose(f);
	if (n < 4)
		return 0;
	unsigned long long idle = v[3] + v[4], total = 0;
	for (int i = 0; i < 8; i++)
		total += v[i];
	float l = total > ptotal ? 1.0f - (float)(idle - pidle) / (float)(total - ptotal) : 0;
	pidle = idle, ptotal = total;
	return clampf(l, 0, 1);
}

//! The hottest of the SoC's tsens sensors (their temp is in tenths of a degree), °C
static float read_temp(void)
{
	static char paths[32][300];
	static int n = -1;
	if (n < 0) {
		n = 0;
		DIR *d = opendir("/sys/class/thermal");
		struct dirent *e;
		while (d && (e = readdir(d)) && n < 32) {
			char p[300], t[64];
			snprintf(p, sizeof(p), "/sys/class/thermal/%s/type", e->d_name);
			if (strncmp(e->d_name, "thermal_zone", 12) || !read_str(p, t, sizeof(t)) || strncmp(t, "tsens_tz_sensor", 15))
				continue;
			snprintf(paths[n++], sizeof(paths[0]), "/sys/class/thermal/%s/temp", e->d_name);
		}
		if (d)
			closedir(d);
	}
	float m = 0;
	for (int i = 0; i < n; i++) {
		float c = read_int(paths[i], 0) / 10.0f;
		if (c > m && c < 150)
			m = c;
	}
	return m;
}

// --- audio: the level of what the headset plays (PipeWire's monitor of its default sink) ---------------------------

static pid_t audio_pid;
static int audio_fd = -1;
static float audio_env;

//! The uid of the PipeWire session (owner of /run/user/<uid>/pipewire-0), 0 when none
static uid_t pipewire_uid(void)
{
	DIR *d = opendir("/run/user");
	struct dirent *e;
	uid_t uid = 0;
	while (d && (e = readdir(d))) {
		char p[300];
		struct stat st;
		snprintf(p, sizeof(p), "/run/user/%s/pipewire-0", e->d_name);
		if (e->d_name[0] != '.' && stat(p, &st) == 0 && st.st_uid != 0) {
			uid = st.st_uid;
			break;
		}
	}
	if (d)
		closedir(d);
	return uid;
}

static void audio_stop(void)
{
	if (audio_pid > 0) {
		kill(audio_pid, SIGTERM);
		waitpid(audio_pid, NULL, 0);
	}
	if (audio_fd >= 0)
		close(audio_fd);
	audio_pid = 0, audio_fd = -1, audio_env = 0;
}

static void audio_start(void)
{
	static time_t last_try;
	time_t now = time(NULL);
	if (audio_pid > 0 || now - last_try < 3)
		return;
	last_try = now;
	uid_t uid = pipewire_uid();
	int p[2];
	if (!uid || pipe2(p, O_CLOEXEC) < 0)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(p[1], 1);
		char rt[64];
		snprintf(rt, sizeof(rt), "XDG_RUNTIME_DIR=/run/user/%u", (unsigned)uid);
		char *env[] = {rt, "PATH=/usr/bin:/bin", NULL};
		// no root group left over (setuid alone keeps the supplementary groups)
		if (setgroups(0, NULL) || setgid(uid) || setuid(uid))
			_exit(1);
		// 8 kHz mono: enough for a level; only the level is kept, nothing is recorded
		execle("/usr/bin/pw-record", "pw-record", "--rate", "8000", "--channels", "1", "--format", "s16", "-P",
		       "{ stream.capture.sink=true node.name=q1-led-level media.role=Production }", "-", (char *)NULL, env);
		_exit(1);
	}
	close(p[1]);
	if (pid < 0) {
		close(p[0]);
		return;
	}
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	audio_pid = pid, audio_fd = p[0];
}

//! The level since the last call: RMS of what came in, an envelope that rises at once and falls in ~0.3 s
static float audio_level(float dt)
{
	if (audio_pid > 0 && waitpid(audio_pid, NULL, WNOHANG) == audio_pid) {
		close(audio_fd);
		audio_pid = 0, audio_fd = -1;
	}
	static int16_t buf[2048];
	static int carry; // an odd byte left over, so the samples stay aligned
	double sum = 0;
	long n = 0;
	ssize_t r;
	while (audio_fd >= 0 && (r = read(audio_fd, (char *)buf + carry, sizeof(buf) - 2)) > 0) {
		r += carry;
		for (ssize_t i = 0; i < r / 2; i++, n++)
			sum += (double)buf[i] * buf[i];
		carry = r & 1;
		if (carry)
			((char *)buf)[0] = ((char *)buf)[r - 1];
	}
	if (audio_fd < 0)
		carry = 0;
	if (n) {
		float rms = (float)sqrt(sum / n) / 32768.0f;
		// -45..-5 dBFS to 0..1
		float db = rms > 1e-6f ? 20.0f * log10f(rms) : -120;
		float l = clampf((db + 45) / 40, 0, 1);
		audio_env = l > audio_env ? l : audio_env;
	}
	audio_env *= expf(-dt / 0.3f);
	return audio_env;
}

// --- colour helpers -------------------------------------------------------------------------------------------------

static struct rgb hsv(float h, float s, float v)
{
	h = fmodf(h, 1.0f);
	if (h < 0)
		h += 1;
	float i = floorf(h * 6), f = h * 6 - i, p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
	switch ((int)i % 6) {
	case 0: return (struct rgb){v, t, p};
	case 1: return (struct rgb){q, v, p};
	case 2: return (struct rgb){p, v, t};
	case 3: return (struct rgb){p, q, v};
	case 4: return (struct rgb){t, p, v};
	default: return (struct rgb){v, p, q};
	}
}

static struct rgb mixc(struct rgb a, struct rgb b, float t)
{
	return (struct rgb){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

static struct rgb scalec(struct rgb a, float k) { return (struct rgb){a.r * k, a.g * k, a.b * k}; }

//! A level as the eye sees it: fades look even (gamma 2.2), and never under the floor
static float perc(float x, float floor_) { return floor_ + (1 - floor_) * powf(clampf(x, 0, 1), 2.2f); }

static float ease(float t) { return 0.5f - 0.5f * cosf((float)M_PI * clampf(t, 0, 1)); }

static uint32_t rng_state = 0x9e3779b9;
static float rnd(void)
{
	rng_state ^= rng_state << 13, rng_state ^= rng_state >> 17, rng_state ^= rng_state << 5;
	return (rng_state >> 8) / 16777216.0f;
}

static struct rgb color_or(const struct conf *c, int i, uint32_t def)
{
	if (c->ncolors > 0)
		return c->colors[i % c->ncolors];
	return (struct rgb){(def >> 16 & 255) / 255.0f, (def >> 8 & 255) / 255.0f, (def & 255) / 255.0f};
}

// --- effects --------------------------------------------------------------------------------------------------------

struct fx_state
{
	float a, b, target, next; // per effect: a smoothed value, its target, the time of the next change
	struct rgb from, to;
	float t0;
};

//! The battery state as on the stock Quest 1 (Meta's light HAL colours, scaled by the brightness). Charging, three
//! stages: red under 10 %, orange, green once full (user, 2026-12-16, also what shows while the headset sleeps)
static struct rgb battery_color(const struct sys *s)
{
	if (s->level < 10 && !(s->full || (s->charging && s->level >= 98)))
		return (struct rgb){1, 0, 0};
	if (s->full || (s->charging && s->level >= 98))
		return (struct rgb){0, 1, 0};
	if (s->charging)
		return (struct rgb){1, 0x46 / 255.0f, 0};
	return (struct rgb){1, 1, 1};
}

//! Whether the effect moves (drawn at 50 Hz) or not (drawn when something changes)
static bool animated(const char *e)
{
	return strcmp(e, "battery") && strcmp(e, "static") && strcmp(e, "off") && strcmp(e, "battery_gauge");
}

static struct rgb render(const struct conf *c, const struct sys *s, struct fx_state *st, float t, float dt)
{
	const char *e = c->shown;
	float sp = c->speed, fl = c->floor_;
	if (!strcmp(e, "off"))
		return (struct rgb){0, 0, 0};
	if (!strcmp(e, "battery"))
		return battery_color(s);
	if (!strcmp(e, "static"))
		return color_or(c, 0, 0xffffff);
	if (!strcmp(e, "breathing")) { // OpenRGB "Breathing": one colour, or each colour in turn, 4 s a breath
		float p = t * sp / 4;
		return scalec(color_or(c, (int)p, 0x00a0ff), perc(0.5f - 0.5f * cosf(2 * (float)M_PI * p), fl));
	}
	if (!strcmp(e, "breathing_spectrum")) // the hue moves on with each breath
		return scalec(hsv(t * sp / 24, 1, 1), perc(0.5f - 0.5f * cosf(2 * (float)M_PI * t * sp / 4), fl));
	if (!strcmp(e, "spectrum") || !strcmp(e, "rainbow")) // "Spectrum cycle": the hue around in 10 s
		return hsv(t * sp / 10, 1, 1);
	if (!strcmp(e, "strobe")) { // a 30 ms flash, 10 a second
		float p = fmodf(t * sp * 10, 1);
		return p * 0.1f / sp < 0.03f ? color_or(c, (int)(t * sp * 10), 0xffffff) : (struct rgb){0, 0, 0};
	}
	if (!strcmp(e, "blink")) // on and off, half a second each
		return fmodf(t * sp, 1) < 0.5f ? color_or(c, (int)(t * sp), 0xffffff) : scalec(color_or(c, 0, 0xffffff), fl);
	if (!strcmp(e, "heartbeat")) { // two beats, then rest (72 a minute)
		float p = fmodf(t * sp * 1.2f, 1) / (1.2f * sp);
		float v = expf(-p / 0.07f) + 0.7f * (p > 0.22f ? expf(-(p - 0.22f) / 0.09f) : 0);
		return scalec(color_or(c, 0, 0xff1030), perc(clampf(v, 0, 1), fl));
	}
	if (!strcmp(e, "gradient") || !strcmp(e, "jump") || !strcmp(e, "swap")) {
		// through the colours: crossfaded (gradient, 3 s each), at once (jump, 1 s each), or two colours that fade
		// out and in again in turn (swap, 2 s each)
		struct rgb d[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
		int n = c->ncolors > 0 ? c->ncolors : 3;
		float seg = !strcmp(e, "jump") ? 1 : !strcmp(e, "swap") ? 2 : 3, p = t * sp / seg;
		int i = (int)p;
		struct rgb a = c->ncolors ? c->colors[i % n] : d[i % n], b = c->ncolors ? c->colors[(i + 1) % n] : d[(i + 1) % n];
		float f = p - (float)i;
		if (!strcmp(e, "jump"))
			return a;
		if (!strcmp(e, "swap"))
			return scalec(a, perc(sinf((float)M_PI * f), fl));
		return mixc(a, b, ease(f));
	}
	if (!strcmp(e, "random")) { // a new random hue every 2 s, crossfaded
		if (t >= st->next) {
			st->from = mixc(st->from, st->to, 1), st->to = hsv(rnd(), 1, 1), st->t0 = t, st->next = t + 2 / sp;
			st->from = st->a > 0 ? st->from : st->to, st->a = 1;
		}
		return mixc(st->from, st->to, ease((t - st->t0) * sp / 0.8f));
	}
	if (!strcmp(e, "candle") || !strcmp(e, "fire")) {
		// a flame: the level wanders to new random targets 8-16 times a second; fire is redder and wilder
		bool fire = !strcmp(e, "fire");
		if (t >= st->next) {
			st->target = fire ? 0.25f + 0.75f * rnd() : 0.55f + 0.45f * rnd();
			st->next = t + (0.06f + 0.06f * rnd()) / sp;
		}
		st->a += (st->target - st->a) * clampf(dt * (fire ? 30 : 18) * sp, 0, 1);
		struct rgb hot = color_or(c, 0, fire ? 0xff3000 : 0xff7a1a), cool = fire ? (struct rgb){1, 0.05f, 0} : hot;
		return scalec(mixc(cool, hot, st->a), perc(st->a, fl));
	}
	if (!strcmp(e, "twinkle")) { // a dim colour with sparkles at random times (~1.5 a second)
		if (t >= st->next)
			st->a = 1, st->next = t + (0.2f + 1.0f * rnd()) / sp;
		st->a *= expf(-dt * sp / 0.08f);
		struct rgb base = color_or(c, 0, 0x2040ff), spark = c->ncolors > 1 ? c->colors[1] : (struct rgb){1, 1, 1};
		return mixc(scalec(base, fl > 0 ? fl : 0.15f), spark, st->a);
	}
	if (!strcmp(e, "police")) { // red twice, blue twice, each second
		float p = fmodf(t * sp, 1);
		int k = (int)(p * 8);
		struct rgb a = color_or(c, 0, 0xff0000), b = c->ncolors > 1 ? c->colors[1] : (struct rgb){0, 0, 1};
		return (k == 0 || k == 2) ? a : (k == 4 || k == 6) ? b : (struct rgb){0, 0, 0};
	}
	if (!strcmp(e, "lightning")) { // dark sky, a strike now and then: two or three flashes that fade
		if (t >= st->next) {
			st->a = 1, st->b = (float)(1 + (int)(rnd() * 3)), st->t0 = t;
			st->next = t + (1.5f + 4 * rnd()) / sp;
		}
		float since = t - st->t0, v = 0;
		for (int k = 0; k < (int)st->b; k++)
			if (since >= k * 0.09f)
				v = fmaxf(v, expf(-(since - k * 0.09f) / 0.05f));
		struct rgb flash = color_or(c, 0, 0xd0d8ff), sky = (struct rgb){0, 0, 0.05f};
		return mixc(sky, flash, v);
	}
	if (!strcmp(e, "sunrise")) { // night, dawn red, orange, warm white, then back down (2 minutes a cycle)
		float p = fmodf(t * sp / 120, 1), x = p < 0.5f ? p * 2 : 2 - p * 2;
		struct rgb k[4] = {{0.05f, 0, 0.1f}, {1, 0.05f, 0}, {1, 0.35f, 0.05f}, {1, 0.8f, 0.5f}};
		float f = x * 3;
		int i = (int)fminf(f, 2.999f);
		return scalec(mixc(k[i], k[i + 1], f - (float)i), perc(0.1f + 0.9f * x, fl));
	}
	if (!strcmp(e, "battery_gauge")) // red (empty) to green (full)
		return hsv(clampf(s->level / 100.0f, 0, 1) / 3, 1, 1);
	if (!strcmp(e, "load")) // green (idle) to red (busy), smoothed over ~0.5 s
		return hsv((1 - s->load) / 3, 1, 1);
	if (!strcmp(e, "temperature")) // blue at 35 °C and under, to red at 80 °C
		return hsv(0.66f * (1 - clampf((s->temp - 35) / 45, 0, 1)), 1, 1);
	if (!strcmp(e, "audio")) { // the sound's level: the colour's brightness, the hue moving with the beat
		float l = s->audio;
		struct rgb col = c->ncolors ? c->colors[0] : hsv(t * sp / 30 + 0.25f * l, 1, 1);
		return scalec(col, perc(l, fl));
	}
	return battery_color(s); // unknown effect
}

//! The time of an effect that began at *t0. It goes back to 0 after 7200 s at the speed 1, a whole number of turns of every effect:
//! as a float, after a day and a half of the same one, it went by steps of 16 ms.
static float effect_time(double *t0, double now, float speed, struct fx_state *st)
{
	const double turn = 7200.0 / speed;
	while (now - *t0 >= turn) {
		*t0 += turn;
		st->next -= (float)turn;
		st->t0 -= (float)turn;
	}
	return (float)(now - *t0);
}

// --- the boot animation ---------------------------------------------------------------------------------------------
// White and blue along the movie (src/q1splash/quest1-boot_450x450.webm, 4.97 s): a soft white breath on the logo, a
// crossfade to blue while it becomes the ball and the cube, one blue pulse on the sound's peak (2.8 s), then back into
// whatever the LED shows otherwise. Shaped as the eye sees it (gamma 2.2), and never dimmer than 0.6 of that: under it
// the 70 steps of the LED's stock top start to show.

#define BOOT_END 4.95 // the hand-over is complete; also the time limit should q1splash die with BOOT_ANIM left behind
#define BOOT_JOIN 0.35 // fading in from the state before, however late the daemon joins
#define BOOT_TAIL 3.6  // from here, back into the normal state
#define BOOT_STOP 0.4  // the movie stopped early: back in this long

struct key
{
	float t, v;
};

//! Eased between the keys, flat outside them
static float keyed(const struct key *k, int n, float t)
{
	if (t <= k[0].t)
		return k[0].v;
	for (int i = 1; i < n; i++)
		if (t < k[i].t)
			return k[i - 1].v + (k[i].v - k[i - 1].v) * ease((t - k[i - 1].t) / (k[i].t - k[i - 1].t));
	return k[n - 1].v;
}

//! The animation's colour t seconds into the movie, as the eye sees it (0..1 each)
static struct rgb boot_color(float t)
{
	static const struct key level[] = {{0, 0.65f},    {0.55f, 0.95f}, {0.95f, 0.8f}, {2.3f, 0.65f},
	                                   {2.8f, 1.0f}, {3.6f, 0.75f}};
	static const struct key blue[] = {{0.8f, 0}, {2.2f, 1}};
	// the blue: (0, 0.45, 1) seen is a duty of (0, 0.17, 1); equal green and blue read as cyan on this LED
	struct rgb c = mixc((struct rgb){1, 1, 1}, (struct rgb){0, 0.45f, 1}, keyed(blue, 2, t));
	return scalec(c, keyed(level, sizeof(level) / sizeof(level[0]), t));
}

//! The LED's duty (0..255 each) from the normal one @p n towards the animation's at @p t, by @p gain, mixed as the eye
//! sees it. @p top: the animation's highest duty. gain 0 is exactly n.
static struct rgb boot_mix(struct rgb n, float t, float gain, float top)
{
	struct rgb a = boot_color(t);
	float nv[3] = {n.r, n.g, n.b}, av[3] = {a.r, a.g, a.b}, out[3];
	for (int i = 0; i < 3; i++) {
		float seen = powf(nv[i] / 255, 1 / 2.2f), to = av[i] * powf(top / 255, 1 / 2.2f);
		out[i] = gain <= 0 ? nv[i] : 255 * powf(seen + (to - seen) * gain, 2.2f);
	}
	return (struct rgb){out[0], out[1], out[2]};
}

struct boot_anim
{
	bool on;
	double start, seen, stopped, done; // the movie's start; when we joined; when it went away (0: not); the last one played
};

//! How much of the animation shows at @p now (0: none), and where in it (@p t). @p start: what BOOT_ANIM says (0: no
//! file). @p allowed: nothing that must stay as it is (boot_allowed).
static float boot_step(struct boot_anim *b, double now, double start, bool allowed, float *t)
{
	if (!b->on) {
		if (!allowed || start <= 0 || start == b->done || now < start || now - start >= BOOT_END)
			return 0;
		*b = (struct boot_anim){.on = true, .start = start, .seen = now, .done = b->done};
	}
	if (b->stopped <= 0 && (start != b->start || !allowed))
		b->stopped = now;
	const double at = b->stopped > 0 ? b->stopped : now;
	const float left = b->stopped > 0 ? 1 - ease((float)((now - b->stopped) / BOOT_STOP)) : 1;
	*t = (float)(at - b->start);
	if (*t >= BOOT_END || left <= 0) {
		b->on = false, b->done = b->start;
		return 0;
	}
	return left * ease((float)((at - b->seen) / BOOT_JOIN)) * (1 - ease((float)((*t - BOOT_TAIL) / (BOOT_END - BOOT_TAIL))));
}

//! No animation: standby, the low battery, and a LED the user turned off or made black
static bool boot_allowed(const struct conf *c, const struct sys *s)
{
	if (s->standby || (s->level < 10 && !s->full))
		return false;
	if (!c->override)
		return true;
	bool black = c->ncolors > 0;
	for (int i = 0; i < c->ncolors; i++)
		black = black && c->colors[i].r + c->colors[i].g + c->colors[i].b <= 0;
	return strcmp(c->shown, "off") && c->brightness * 255 >= 1 && !black;
}

static double boot_start(void)
{
	char b[64];
	return read_str(BOOT_ANIM, b, sizeof(b)) ? atof(b) : 0;
}

// --- the LED --------------------------------------------------------------------------------------------------------

static int led_fd[3] = {-1, -1, -1};
static int led_cur[3] = {-1, -1, -1};

static void led_open(void)
{
	const char *ch[3] = {"red", "green", "blue"};
	for (int i = 0; i < 3; i++) {
		char p[128];
		snprintf(p, sizeof(p), LEDS "/%s/trigger", ch[i]);
		int fd = open(p, O_WRONLY | O_CLOEXEC);
		if (fd >= 0) { // nothing else drives it (the kernel's charging triggers would fight)
			(void)!write(fd, "none", 4);
			close(fd);
		}
		snprintf(p, sizeof(p), LEDS "/%s/brightness", ch[i]);
		led_fd[i] = open(p, O_WRONLY | O_CLOEXEC);
	}
}

static void led_set(int r, int g, int b)
{
	int v[3] = {r, g, b};
	for (int i = 0; i < 3; i++) {
		if (v[i] == led_cur[i] || led_fd[i] < 0)
			continue;
		char s[8];
		int n = snprintf(s, sizeof(s), "%d", v[i]);
		if (pwrite(led_fd[i], s, n, 0) == n)
			led_cur[i] = v[i];
	}
}

static int to255(float x, float bright) { return (int)lrintf(clampf(x, 0, 1) * bright * 255); }

// --- daemon ---------------------------------------------------------------------------------------------------------

//! The light t seconds after a shutdown began: up and down in 1.6 s, dark at the ends
static float bye_level(float t) { return perc(ease(1 - fabsf(fmodf(t, 1.6f) / 0.8f - 1)), 0); }

static volatile sig_atomic_t quit;
static void on_signal(int s) { quit = s; }

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

//! The GPU's busy share since the last call (0..1).
// gpu_busy_percentage, read until 2026-12-15, is only refreshed by devfreq's polling: under the performance governor
// Monado sets while the panels are on it read 0 %, and with the panels off a random 0 or ~50 % (measured over 90 s at
// the panels' 56 %). The sum of gpu_clock_stats' levels reads the GPU's busy counters (busy microseconds since boot),
// as src/ksysgpu does.
static float read_gpu_load(void)
{
	static double pbusy = -1, pt;
	char b[256];
	int fd = open("/sys/class/kgsl/kgsl-3d0/gpu_clock_stats", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	ssize_t n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 0)
		return 0;
	b[n] = 0;
	double busy = 0;
	for (char *p = b, *e;; p = e) {
		double v = strtod(p, &e);
		if (e == p)
			break;
		busy += v;
	}
	double t = now_s();
	float l = pbusy >= 0 && t > pt && busy >= pbusy ? (float)((busy - pbusy) / ((t - pt) * 1e6)) : 0;
	pbusy = busy, pt = t;
	return clampf(l, 0, 1);
}

static int daemon_main(void)
{
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	signal(SIGPIPE, SIG_IGN);
	rng_state ^= (uint32_t)time(NULL) * 2654435761u;
	led_open();
	struct conf c;
	conf_load(&c, CONF);
	struct timespec mt = {0};
	struct stat st;
	if (stat(CONF, &st) == 0)
		mt = st.st_mtim;
	struct sys s = {0};
	read_battery(&s);
	struct fx_state fx = {0};
	struct boot_anim boot = {0};
	double t0 = now_s(), last = t0, last_conf = t0, last_bat = t0, last_sys = 0;
	char effect_was[32] = "";
	fprintf(stderr, "q1-led: effect %s\n", c.shown);
	while (!quit) {
		double now = now_s();
		float dt = (float)(now - last);
		last = now;
		if (now - last_conf >= 0.25) { // the config, when it changed
			last_conf = now;
			struct timespec m = {0};
			if (stat(CONF, &st) == 0)
				m = st.st_mtim;
			if (m.tv_sec != mt.tv_sec || m.tv_nsec != mt.tv_nsec) {
				mt = m;
				conf_load(&c, CONF);
				fprintf(stderr, "q1-led: effect %s\n", c.shown);
			}
		}
		if (strcmp(effect_was, c.shown)) { // an effect starts from its beginning
			snprintf(effect_was, sizeof(effect_was), "%s", c.shown);
			memset(&fx, 0, sizeof(fx));
			t0 = now;
			if (strcmp(c.shown, "audio"))
				audio_stop();
		}
		if (now - last_bat >= 1) {
			last_bat = now;
			read_battery(&s);
		}
		bool want_load = !strcmp(c.shown, "load"), want_temp = !strcmp(c.shown, "temperature");
		if ((want_load || want_temp) && now - last_sys >= 0.25) {
			float l = 0;
			if (want_load)
				l = !strcmp(c.source, "cpu") ? read_cpu_load()
				                             : read_gpu_load();
			s.load += (l - s.load) * 0.4f;
			if (want_temp)
				s.temp = read_temp();
			last_sys = now;
		}
		if (!strcmp(c.shown, "audio")) {
			audio_start();
			s.audio = audio_level(dt);
		}

		// what shows: standby, the low-battery warning, else the effect
		struct rgb out;
		bool moving = animated(c.shown);
		if (s.standby && strcmp(c.standby, "effect")) {
			out = !strcmp(c.standby, "battery") && s.charging ? battery_color(&s) : (struct rgb){0, 0, 0};
			moving = false;
		} else if (c.alerts && s.level < 10 && !s.charging) {
			out = (struct rgb){1, 0, 0};
			moving = false;
		} else
			out = render(&c, &s, &fx, effect_time(&t0, now, c.speed, &fx), dt);
		float br = c.override ? c.brightness : STOCK_BRIGHTNESS; // the stock look when the override is off
		struct rgb duty = {(float)to255(out.r, br), (float)to255(out.g, br), (float)to255(out.b, br)};
		float at = 0, gain = boot_step(&boot, now, boot_start(), boot_allowed(&c, &s), &at);
		if (gain > 0) // no brighter than stock, nor than the user's own setting
			duty = boot_mix(duty, at, gain, fminf(br, STOCK_BRIGHTNESS) * 255);
		led_set((int)lrintf(duty.r), (int)lrintf(duty.g), (int)lrintf(duty.b));

		// in the boot's first minutes, look for the animation often enough to start with it
		long wait = boot.on ? 25000000 : now < 180 ? 50000000 : 250000000;
		struct timespec sl = {0, moving && wait > 20000000 ? 20000000 : wait};
		nanosleep(&sl, NULL);
	}
	audio_stop();
	led_set(0, 0, 0);
	return 0;
}

//! White, fading in and out, from the moment a shutdown or a restart is asked for until the power goes (the user, 2026-12-23).
//! systemd's last step ends every process but those of root whose name begins with '@' (quest1-led-bye.service gives it): this
//! one is still there when the kernel powers off. Its memory is locked and it holds no file of the disk, whose file systems are
//! being unmounted. The charger's exitrd holds it by BYE_PID (device/q1-charge-poweroff.sh). A line a second in the kernel
//! log says it is still there (pstore keeps it over a restart), unless quest1-log is off.
static _Noreturn void bye_main(void)
{
	signal(SIGTERM, SIG_IGN), signal(SIGHUP, SIG_IGN), signal(SIGINT, SIG_IGN);
	mlockall(MCL_CURRENT | MCL_FUTURE);
	led_open();
	const int pid = open(BYE_PID, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (pid >= 0) {
		dprintf(pid, "%d\n", (int)getpid());
		close(pid);
	}
	const int kmsg = q1_log_enabled(Q1_LOG_CONF) ? open("/dev/kmsg", O_WRONLY | O_CLOEXEC) : -1;
	int said = -1;
	const double t0 = now_s();
	for (;;) {
		const float t = (float)(now_s() - t0);
		const int v = to255(bye_level(t), STOCK_BRIGHTNESS);
		led_set(v, v, v);
		if (kmsg >= 0 && (int)t > said)
			dprintf(kmsg, "q1-led: bye %d s\n", said = (int)t);
		struct timespec sl = {0, 20000000};
		nanosleep(&sl, NULL);
	}
}

//! `q1-led bootanim`: the boot animation's LED part alone, on a running headset (the daemon plays it)
static int bootanim_main(void)
{
	FILE *f = fopen(BOOT_ANIM, "w");
	if (!f || fprintf(f, "%.3f\n", now_s()) < 0 || fclose(f)) {
		perror("q1-led: " BOOT_ANIM);
		return 1;
	}
	return 0;
}

// --- command line ---------------------------------------------------------------------------------------------------

static const char *effects[] = {
    "battery            the battery state, as on the stock Quest 1 (default)",
    "off                off",
    "static             one colour (color)",
    "breathing          fades in and out, 4 s a breath (color; several colours: each in turn)",
    "breathing_spectrum breathing while the hue goes round",
    "spectrum           the hue goes round, 10 s a turn (alias: rainbow)",
    "strobe             short flashes, 10 a second (color)",
    "blink              on and off, half a second each (color)",
    "heartbeat          two beats and a rest, 72 a minute (color)",
    "gradient           crossfades through the colours, 3 s each (colors)",
    "jump               switches through the colours, 1 s each (colors)",
    "swap               each colour fades in and out in turn (colors)",
    "random             a random colour every 2 s, crossfaded",
    "candle             a candle's flicker (color)",
    "fire               a fire's flicker, redder and wilder (color)",
    "twinkle            a dim colour with sparkles (colors: base, sparkle)",
    "police             red twice, blue twice (colors)",
    "lightning          a dark sky with strikes now and then (color)",
    "sunrise            night, dawn, day and back, 2 minutes a cycle",
    "battery_gauge      the charge: red (empty) to green (full)",
    "load               the GPU's (source=gpu) or the CPUs' (source=cpu) load: green to red",
    "temperature        the SoC's temperature: blue (35 C) to red (80 C)",
    "audio              the level of the headset's sound",
};

static int usage(void)
{
	fprintf(stderr,
	        "usage: q1-led daemon              run the LED (quest1-led.service)\n"
	        "       q1-led set key=value...    change " CONF " (the daemon follows)\n"
	        "       q1-led get                 print it\n"
	        "       q1-led list                the effects\n"
	        "       q1-led bootanim            try the boot animation's white and blue (the daemon plays it)\n"
	        "       q1-led bye                 white, fading in and out, until the power goes (quest1-led-bye.service)\n"
	        "keys: override (0: battery colours, the effect below is kept), effect, color(s) (RRGGBB or a name, comma-separated), speed (1), brightness (0..1, %.4f as stock),\n"
	        "      floor (0..1), alerts (1: red under 10 %% on battery), standby (battery | off | effect), source (gpu | cpu)\n",
	        STOCK_BRIGHTNESS);
	return 2;
}

static int set_main(int argc, char **argv)
{
	// the file's lines, the given keys replaced or added
	char lines[64][256];
	int n = 0;
	FILE *f = fopen(CONF, "r");
	while (f && n < 64 && fgets(lines[n], sizeof(lines[0]), f)) {
		lines[n][strcspn(lines[n], "\n")] = 0;
		n++;
	}
	if (f)
		fclose(f);
	for (int a = 0; a < argc; a++) {
		const char *eq = strchr(argv[a], '=');
		if (!eq || eq == argv[a]) {
			fprintf(stderr, "q1-led: not key=value: %s\n", argv[a]);
			return 2;
		}
		size_t kl = (size_t)(eq - argv[a]);
		// steamos may run `set` as root (the quick menu's tab: /etc/sudoers.d/q1qam, device/holo-qam.sh): only the
		// known keys, one line each
		static const char *const keys[] = {"override", "effect", "speed",  "brightness", "floor", "alerts",
		                                   "standby",  "source", "color", "colors"};
		bool known = false;
		for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]) && !known; k++)
			known = strlen(keys[k]) == kl && !strncmp(argv[a], keys[k], kl);
		if (!known || strpbrk(argv[a], "\r\n")) {
			fprintf(stderr, "q1-led: unknown key or a line break: %s\n", argv[a]);
			return 2;
		}
		int i;
		// "color" and "colors" are one key
		bool col = !strncmp(argv[a], "color", 5) && (argv[a][5] == '=' || (argv[a][5] == 's' && argv[a][6] == '='));
		for (i = 0; i < n; i++) {
			if (!strncmp(lines[i], argv[a], kl) && lines[i][kl] == '=')
				break;
			if (col && !strncmp(lines[i], "color", 5) && (lines[i][5] == '=' || (lines[i][5] == 's' && lines[i][6] == '=')))
				break;
		}
		if (i == n) {
			if (n == 64)
				return 1;
			n++;
		}
		snprintf(lines[i], sizeof(lines[0]), "%s", argv[a]);
	}
	mkdir("/etc/quest1", 0755);
	char tmp[] = CONF ".XXXXXX";
	int fd = mkstemp(tmp);
	if (fd < 0) {
		perror("q1-led: " CONF);
		return 1;
	}
	FILE *o = fdopen(fd, "w");
	if (!o) {
		perror("q1-led: " CONF);
		close(fd);
		unlink(tmp);
		return 1;
	}
	for (int i = 0; i < n; i++)
		fprintf(o, "%s\n", lines[i]);
	fchmod(fd, 0644);
	if (fclose(o) || rename(tmp, CONF)) {
		perror("q1-led: " CONF);
		unlink(tmp);
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "daemon"))
		return daemon_main();
	if (argc >= 2 && !strcmp(argv[1], "bye"))
		bye_main();
	if (argc == 2 && !strcmp(argv[1], "bootanim"))
		return bootanim_main();
	if (argc >= 3 && !strcmp(argv[1], "set"))
		return set_main(argc - 2, argv + 2);
	if (argc == 2 && !strcmp(argv[1], "get")) {
		struct conf c;
		conf_load(&c, CONF);
		printf("override=%d\neffect=%s\nspeed=%g\nbrightness=%g\nfloor=%g\nalerts=%d\nstandby=%s\nsource=%s\ncolors=", c.override, c.effect,
		       c.speed, c.brightness, c.floor_, c.alerts, c.standby, c.source);
		for (int i = 0; i < c.ncolors; i++)
			printf("%s%02x%02x%02x", i ? "," : "", (int)lrintf(c.colors[i].r * 255), (int)lrintf(c.colors[i].g * 255),
			       (int)lrintf(c.colors[i].b * 255));
		printf("\n");
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "list")) {
		for (size_t i = 0; i < sizeof(effects) / sizeof(effects[0]); i++)
			printf("%s\n", effects[i]);
		return 0;
	}
	return usage();
}
