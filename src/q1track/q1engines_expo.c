/*
 * The hands' camera exposure (included by q1engines.c; docs/hand-tracking.md, "The hands' camera exposure").
 *
 * trackingservice sets the cameras' exposure from the engine's "ExposureControl" capability (version 2): an algorithm
 * per camera purpose, whose settings, {exposure duration in seconds, gain} per camera, it reads at each frame set. Read
 * in trackingservice's memory on 2026-12-21 (Quest 1 engine as installed, 3694aeac...):
 *   purpose 0: the headset's tracking (vtable +0x186c070);
 *   purpose 1: the hands, the Quest 1 hand tracker's HandTrackingExposureControlWrapper (vtable +0x188b7d8), a vector
 *     of 4 settings (one per camera) at +8 (begin) +16 (end), all 5 ms at gain 3 for good: the Quest 1 hand tracker
 *     that would move them never runs with the v72 hands. Two other objects hold this wrapper directly, so replacing
 *     it in the capability's table changes nothing; its settings are written in place;
 *   purpose 6: the controllers' LEDs, a perception::FixedExposureControl (vtable +0x186bf88) at 38 us, gain 3.
 * The v72 engine's own auto exposure runs but never adjusts: "NIMBLE:ExposureControl: Unable to compute adjustment
 * without histogram data" (its histograms come from DSP kernels q1hexagon.c cannot translate). Worn that day the hands
 * were lost most of the time: "the hands work roughly only in front of my screen; everywhere else, with the sunlight,
 * they don't".
 *
 * So the hands get an auto exposure of ours: the frame sets that go to the v72 engine (c_consume) are measured here
 * (a histogram of every 8th pixel of each camera), and the setting moves so that the bright end of the pictures (the
 * 98th percentile) sits at EXPO_TARGET without clipping: the gain first, down to 1, then the duration (a long exposure
 * blurs a moving hand), and the other way in the dark. /run/q1track/hands-exposure ("<ms> <gain>") sets it by hand.
 */
#define Q1_VT_EXPOCAP 0x18871a8UL
#define Q1_VT_HANDEXPO 0x188b7d8UL
#define EXPO_HANDS 1
#define EXPO_FILE "/run/q1track/hands-exposure"

#include "q1engines_expo.h"

struct expo_state {
	struct expo_pair **vec; /* the wrapper's vector: [0] begin, [1] end */
	double exposure_s, gain; /* what the cameras get */
	int manual;
	int pix_off;             /* where the pixels' address is in ImageData v3, -1 none found, -2 not looked yet */
	unsigned long sets, measured;
	int p98, p50;            /* the last measurement */
	int64_t logged_ns, file_ns;
};

static struct expo_state expo = {.exposure_s = 0.005, .gain = 3.0, .pix_off = -2};

static int64_t expo_now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* the setting by hand, looked at once a second */
static void expo_file(struct expo_state *a, int64_t now)
{
	if (now - a->file_ns < 1000000000LL)
		return;
	a->file_ns = now;
	FILE *f = fopen(EXPO_FILE, "r");
	char buf[64] = {0};
	if (f) {
		size_t got = fread(buf, 1, sizeof(buf) - 1, f); /* (no scanf: glibc's headers name a symbol bionic lacks) */
		(void)got;
		fclose(f);
	}
	char *end = buf;
	const double ms = f ? strtod(buf, &end) : 0, g = f ? strtod(end, NULL) : 0;
	const int ok = f && ms > 0.01 && ms <= 20 && g >= 1 && g <= 16;
	if (ok) {
		if (!a->manual || ms * 1e-3 != a->exposure_s || g != a->gain)
			fprintf(stderr, "q1engines: hands exposure: set by hand, %.2f ms gain %.2f\n", ms, g);
		a->exposure_s = ms * 1e-3, a->gain = g;
	} else if (a->manual) {
		fprintf(stderr, "q1engines: hands exposure: automatic again\n");
	}
	a->manual = ok;
}

/* ImageData v3 (112 bytes): 640 x 480 x 8 bits (the streams' configuration); the pixels' address is found once among
 * its 8-byte fields: the one whose whole picture can be read (+104 on 2026-12-21). */
static int expo_readable(const unsigned char *p, size_t len)
{
	uintptr_t v;
	return p && safe_read((const void *)(((uintptr_t)p) & ~7UL), &v) &&
	       safe_read((const void *)(((uintptr_t)(p + len - 8)) & ~7UL), &v);
}

static const unsigned char *expo_pixels(struct expo_state *a, const unsigned char *img)
{
	const size_t len = 640 * 480;
	if (a->pix_off == -2) {
		a->pix_off = -1;
		for (int off = 0; off <= 104; off += 8) {
			const unsigned char *p = *(const unsigned char *const *)(img + off);
			if ((uintptr_t)p > 0x10000 && !((uintptr_t)p & 7) && expo_readable(p, len)) {
				a->pix_off = off;
				break;
			}
		}
		fprintf(stderr, "q1engines: hands exposure: the pixels' address %s +%d\n", a->pix_off >= 0 ? "at" : "not found,",
		        a->pix_off);
	}
	if (a->pix_off < 0)
		return NULL;
	const unsigned char *p = *(const unsigned char *const *)(img + a->pix_off);
	return expo_readable(p, len) ? p : NULL;
}

/* One frame set of the hands (n ImageData v3), from c_consume: measured every third one, the setting moved and written
 * into the wrapper's settings (8-byte stores: a camera reads at worst one pair half old for one frame). */
static void expo_frames(const unsigned char *items, size_t n)
{
	struct expo_state *a = &expo;
	if (!a->vec || !n)
		return;
	if (a->sets++ % 3)
		return;
	const int64_t now = expo_now();
	expo_file(a, now);
	unsigned hist[256] = {0}, total = 0;
	for (size_t i = 0; i < n && i < 4; i++) {
		const unsigned char *px = expo_pixels(a, items + 112 * i);
		if (!px)
			continue;
		for (int y = 4; y < 480; y += 8)
			for (int x = 4; x < 640; x += 8)
				hist[px[y * 640 + x]]++, total++;
	}
	if (total) {
		int p50 = 0, p98 = 0;
		unsigned c = 0;
		for (int v = 0; v < 256; v++) {
			c += hist[v];
			if (!p50 && c >= total / 2)
				p50 = v;
			if (c >= total - total / 50) {
				p98 = v;
				break;
			}
		}
		a->measured++, a->p50 = p50, a->p98 = p98;
		if (!a->manual) {
			const struct expo_pair cur = {a->exposure_s, a->gain}, nx = expo_next(cur, p50, p98);
			a->exposure_s = nx.exposure_s, a->gain = nx.gain;
		}
	}
	struct expo_pair *b = a->vec[0], *e = a->vec[1];
	double seen_s = 0, seen_g = 0;
	if (b && e > b && e - b <= 8) {
		seen_s = b->exposure_s, seen_g = b->gain;
		if (total || a->manual)
			for (struct expo_pair *s = b; s < e; s++)
				s->exposure_s = a->exposure_s, s->gain = a->gain;
	}
	if (now - a->logged_ns > 10000000000LL) { /* every 10 s */
		a->logged_ns = now;
		fprintf(stderr, "q1engines: hands exposure: %.3f ms gain %.2f (%s; pictures p50 %d p98 %d; %lu of %lu frame sets "
		        "measured; the cameras had %.3f ms gain %.2f)\n", a->exposure_s * 1e3, a->gain,
		        a->manual ? "set by hand" : "automatic", a->p50, a->p98, a->measured, a->sets, seen_s * 1e3, seen_g);
	}
}

/* trackingservice's ExposureControl from the Quest 1 engine: the hands' settings found (once) */
static void expo_hook(struct registry *r, void *cap)
{
	static int done;
	if (done || !cap || !v72_hands(r)) /* the v72 hands are not the ones in use */
		return;
	done = 1;
	Dl_info di;
	void *sym = dlsym(q1e.lib, "capabilityRegistryCreate");
	if (!sym || !dladdr(sym, &di))
		return;
	const uintptr_t base = (uintptr_t)di.dli_fbase;
	if (!vt_is(cap, base, Q1_VT_EXPOCAP)) {
		fprintf(stderr, "q1engines: hands exposure: the Quest 1 ExposureControl is not the one read (vtable +0x%lx)\n",
		        (unsigned long)(*(uintptr_t *)cap - base));
		return;
	}
	void **rec = *(void ***)((char *)cap + 0x50);
	void *w = rec ? rec[2 * EXPO_HANDS] : NULL;
	if (!w || !vt_is(w, base, Q1_VT_HANDEXPO)) {
		fprintf(stderr, "q1engines: hands exposure: the hands' algorithm is not the one read (%p, vtable +0x%lx)\n", w,
		        w ? (unsigned long)(*(uintptr_t *)w - base) : 0UL);
		return;
	}
	struct expo_pair **vec = (struct expo_pair **)((char *)w + 8);
	fprintf(stderr, "q1engines: hands exposure: ours, from the hands' pictures (%ld cameras now at %.3f ms gain %.2f)\n",
	        vec[0] && vec[1] > vec[0] ? (long)(vec[1] - vec[0]) : 0L, vec[0] && vec[1] > vec[0] ? vec[0]->exposure_s * 1e3 : 0,
	        vec[0] && vec[1] > vec[0] ? vec[0]->gain : 0);
	expo.vec = vec;
}
