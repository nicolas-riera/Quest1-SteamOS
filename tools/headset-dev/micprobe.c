// micprobe [SECONDS [QUANTUM]]: how long the microphone's filters hold a sound, with no sound: a PipeWire filter node ("micprobe") whose
// output carries a click every 0.5 s in place of the microphone, and whose inputs say when it comes back. Link its `out` to
// what takes the microphone, and `a`, `b`, `c` to the points to time (micprobe.sh). Digital all the way: no speaker, no microphone.
// Prints for each input the median delay in ms, from the click's sample to its loudest sample back, less the one cycle that a
// loop through a graph costs (the ref input, linked to `out` itself, tells it).
// Build on the headset: gcc -O2 micprobe.c -o micprobe $(pkg-config --cflags --libs libpipewire-0.3) -lm
#include <math.h>
#include <pipewire/filter.h>
#include <pipewire/pipewire.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

enum { IN = 4, EVERY = 24000 };
static struct {
	struct pw_main_loop *loop;
	struct pw_filter *filter;
	void *out, *in[IN];
	uint64_t t;      // samples so far
	uint64_t sent;   // the last click's
	float best[IN];  // the loudest since, and when
	uint64_t at[IN];
	int delay[IN][512], n[IN], quantum;
	uint64_t end;
} d;

static float pulse(int64_t k) { return k >= 0 && k < 96 ? 0.5f * sinf((float)k * 0.39f) * sinf((float)k * (float)M_PI / 96) : 0; }

static void on_process(void *u, struct spa_io_position *pos)
{
	(void)u;
	const uint32_t n = pos->clock.duration;
	d.quantum = (int)n;
	float *o = pw_filter_get_dsp_buffer(d.out, n);
	for (uint32_t i = 0; i < n; i++) {
		const uint64_t t = d.t + i;
		if (t % EVERY == 0) {
			for (int k = 0; k < IN; k++) {
				if (d.sent && d.best[k] > 0.05f && d.n[k] < 512)
					d.delay[k][d.n[k]++] = (int)(d.at[k] - d.sent);
				d.best[k] = 0;
			}
			d.sent = t;
		}
		if (o)
			o[i] = pulse((int64_t)(t % EVERY));
	}
	for (int k = 0; k < IN; k++) {
		const float *b = pw_filter_get_dsp_buffer(d.in[k], n);
		for (uint32_t i = 0; b && i < n; i++)
			if (fabsf(b[i]) > d.best[k])
				d.best[k] = fabsf(b[i]), d.at[k] = d.t + i;
	}
	d.t += n;
	if (d.t > d.end)
		pw_main_loop_quit(d.loop);
}
static void quit(void *u, int s) { (void)u, (void)s, pw_main_loop_quit(d.loop); }
static int cmp(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

int main(int argc, char **argv)
{
	static const struct pw_filter_events ev = {PW_VERSION_FILTER_EVENTS, .process = on_process};
	static const char *name[IN] = {"ref", "a", "b", "c"};
	pw_init(&argc, &argv);
	d.end = (uint64_t)(argc > 1 ? atof(argv[1]) : 10) * 48000;
	d.loop = pw_main_loop_new(NULL);
	pw_loop_add_signal(pw_main_loop_get_loop(d.loop), SIGINT, quit, NULL);
	pw_loop_add_signal(pw_main_loop_get_loop(d.loop), SIGTERM, quit, NULL);
	d.filter = pw_filter_new_simple(pw_main_loop_get_loop(d.loop), "micprobe",
	                                pw_properties_new(PW_KEY_NODE_NAME, "micprobe", PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY,
	                                                  "Filter", PW_KEY_NODE_LATENCY, "960/48000",
	                                                  PW_KEY_NODE_ALWAYS_PROCESS, "true", PW_KEY_NODE_FORCE_QUANTUM,
	                                                  argc > 2 ? argv[2] : "960", NULL),
	                                &ev, NULL);
	d.out = pw_filter_add_port(d.filter, PW_DIRECTION_OUTPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, sizeof(int),
	                           pw_properties_new(PW_KEY_FORMAT_DSP, "32 bit float mono audio", PW_KEY_PORT_NAME, "out", NULL), NULL, 0);
	for (int k = 0; k < IN; k++)
		d.in[k] = pw_filter_add_port(d.filter, PW_DIRECTION_INPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, sizeof(int),
		                             pw_properties_new(PW_KEY_FORMAT_DSP, "32 bit float mono audio", PW_KEY_PORT_NAME, name[k], NULL),
		                             NULL, 0);
	if (pw_filter_connect(d.filter, PW_FILTER_FLAG_RT_PROCESS, NULL, 0) < 0)
		return 1;
	pw_main_loop_run(d.loop);
	int ref = 0;
	for (int k = 0; k < IN; k++) {
		qsort(d.delay[k], (size_t)d.n[k], sizeof(int), cmp);
		if (!d.n[k]) {
			printf("%s: nothing back\n", name[k]);
			continue;
		}
		const int m = d.delay[k][d.n[k] / 2];
		if (!k)
			ref = m;
		printf("%-3s %3d clicks: %6.1f ms (%.1f to %.1f), %d samples; less the reference %.1f ms\n", name[k], d.n[k], m / 48.,
		       d.delay[k][0] / 48., d.delay[k][d.n[k] - 1] / 48., m, (m - ref) / 48.);
	}
	printf("quantum %d\n", d.quantum);
	pw_filter_destroy(d.filter);
	pw_main_loop_destroy(d.loop);
	pw_deinit();
	return 0;
}
