/* SPDX-License-Identifier: MIT */
/*
 * quest1_denoise: the fan's noise taken out of the microphone (LADSPA plugin, loaded by PipeWire's filter-chain as
 * the microphone's last stage, after the echo canceller: its output is the "quest1-mic-clean" source,
 * device/holo-audio.sh; docs/audio.md, 2026-12-12).
 *
 * The Quest 1's fan reaches the built-in microphone at ~-45 dBFS, broadband (most of it under 800 Hz, no tones) and
 * steady (+-1 dB over 25 s). Games and voice chats with voice activity detection took it for speech and kept the
 * microphone open. WebRTC's noise suppressor was tried before and turned off (2026-12-08): it cut 9-21 % of the
 * voice's 20 ms frames by over 6 dB. This is a plain short-time spectral filter made for a steady noise:
 *
 *   - 512-sample frames (10.7 ms at 48 kHz), one every 128, seen through a window that rises slowly and falls over the
 *     last 128 samples; only the last 256 samples of each frame are given out, through a window of their own (the two
 *     windows' product adds up to one), so a gain of 1 gives back the input exactly, 256 samples (5.3 ms) late. Until
 *     2026-12-23 the frames were half overlapping and given out whole, 512 samples late: the same frequencies told
 *     apart, for 5.3 ms more of a voice's latency (issue #15);
 *   - the noise's power per frequency learnt all the time with the speech presence probability estimator of
 *     Gerkmann and Hendriks (2012): a frame where speech is likely changes the estimate little, so it follows the
 *     fan when it speeds up or slows down, and starts from the first frames heard;
 *   - the gain per frequency is Wiener's on the decision-directed a priori SNR (Ephraim and Malah), never under a
 *     floor: the "reduction" port (18 dB by default) between words, 3 dB while someone talks and for 150 ms after
 *     (a frame 8 dB over the noise, 150 Hz-4 kHz). Without that second floor the filter took the voice's own weak
 *     frequencies with the fan's: 6 % of a voice's 20 ms frames lost over 6 dB (speech at -18 dBFS over the fan
 *     recorded on the headset); with it 0.2 % (0.7 % for a voice at -28 dBFS), and the pauses still drop from -45 to
 *     -62 dBFS.
 *
 * Ports: input, output (mono audio), reduction (dB, 0-40). Real time safe: no allocation or lock after
 * instantiate.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define N 512        /* frame */
#define H (N / 4)    /* hop */
#define S (2 * H)    /* the end of a frame that is given out */
#define K (N / 2 + 1) /* bins */
#define FIRST (4 * N / H) /* frames, 43 ms: the noise's first estimate */
#ifndef DN_SPEECH_SNR
#define DN_SPEECH_SNR 6.3f     /* a frame 8 dB over the noise (150 Hz-4 kHz) is speech */
#endif
#ifndef DN_SPEECH_FLOOR
#define DN_SPEECH_FLOOR 0.7f   /* the gain floor while someone talks (-3 dB) */
#endif

struct dn {
	float rate;
	float win[N];          /* the frame's window */
	float wout[S];         /* its end's, on the way out */
	float wr[N / 2], wi[N / 2]; /* the transform's roots of one */
	float in[N];           /* the last N input samples */
	float ola[S];          /* overlap-add of the frames' outputs */
	float outq[H];         /* samples ready to give out */
	unsigned fill, outpos; /* new samples in in[] since the last frame; read position in outq */
	float re[N], im[N];
	float lambda[K];       /* noise power per bin */
	float pbar[K];         /* smoothed speech presence probability */
	float prev[K];         /* |G*Y|^2 of the last frame (decision-directed) */
	unsigned frames;
	float speech;          /* smoothed frame-level speech presence, 0-1 */
	float floor_now;       /* the floor applied to this frame, linear */
	float gmin;            /* gain floor between words, linear */
	float reduction_db;
	/* LADSPA ports */
	const float *p_in;
	float *p_out;
	const float *p_red;
};

static void fft(const struct dn *d, float *re, float *im, int inv)
{
	for (unsigned i = 1, j = 0; i < N; i++) {
		unsigned bit = N >> 1;
		for (; j & bit; bit >>= 1)
			j ^= bit;
		j ^= bit;
		if (i < j) {
			float t = re[i]; re[i] = re[j]; re[j] = t;
			t = im[i]; im[i] = im[j]; im[j] = t;
		}
	}
	for (unsigned len = 2; len <= N; len <<= 1) {
		for (unsigned i = 0; i < N; i += len) {
			for (unsigned k = 0; k < len / 2; k++) {
				unsigned p = i + k, q = p + len / 2;
				float cr = d->wr[k * (N / len)], ci = inv ? -d->wi[k * (N / len)] : d->wi[k * (N / len)];
				float tr = re[q] * cr - im[q] * ci, ti = re[q] * ci + im[q] * cr;
				re[q] = re[p] - tr; im[q] = im[p] - ti;
				re[p] += tr; im[p] += ti;
			}
		}
	}
}

static void dn_reset(struct dn *d)
{
	memset(d->in, 0, sizeof d->in);
	memset(d->ola, 0, sizeof d->ola);
	memset(d->outq, 0, sizeof d->outq);
	memset(d->pbar, 0, sizeof d->pbar);
	memset(d->prev, 0, sizeof d->prev);
	d->speech = 0;
	d->floor_now = 1;
	d->fill = 0;
	d->outpos = 0;
	d->frames = 0;
}

static void dn_init(struct dn *d, float rate)
{
	memset(d, 0, sizeof *d);
	d->rate = rate;
	for (unsigned i = 0; i < N; i++)
		d->win[i] = i < N - H ? sqrtf(0.5f - 0.5f * cosf((float)M_PI * i / (N - H)))
		                      : sqrtf(0.5f + 0.5f * cosf((float)M_PI * (i - (N - H)) / H));
	for (unsigned i = 0; i < S; i++)
		d->wout[i] = i < H ? (0.5f - 0.5f * cosf((float)M_PI * i / H)) / d->win[N - S + i] : d->win[N - S + i];
	for (unsigned i = 0; i < N / 2; i++) {
		d->wr[i] = (float)cos(2 * M_PI * i / N);
		d->wi[i] = (float)-sin(2 * M_PI * i / N);
	}
	d->reduction_db = 18;
	d->gmin = powf(10, -18 / 20.f);
	dn_reset(d);
}

static void dn_frame(struct dn *d)
{
	/* time constants given for a 16 ms hop in the papers, scaled to this one */
	const float hop_ms = 1000.f * H / d->rate;
	const float a_noise = powf(0.8f, hop_ms / 16.f);  /* noise update */
	const float a_dd = powf(0.98f, hop_ms / 16.f);    /* decision-directed */
	const float xi_h1 = 31.62f;                       /* 15 dB: the SNR assumed when speech is present */
	const float g_h1 = xi_h1 / (1 + xi_h1);
	const float a_pbar = powf(0.9f, hop_ms / 5.333f); /* speech presence, smoothed */
	const float xi_min = 0.00316f;                    /* -25 dB */

	for (unsigned i = 0; i < N; i++) {
		d->re[i] = d->in[i] * d->win[i];
		d->im[i] = 0;
	}
	fft(d, d->re, d->im, 0);

	unsigned f = d->frames++;
	/* Is someone talking in this frame? The power over the noise's, 150 Hz-4 kHz: 8 dB over counts (6 dB also
	 * took the fan's own swells, +3-5 dB over 20 ms, for speech, 4 % of its frames: 0.3 % at 8 dB). A voice
	 * holds the floor high (little taken anywhere in the frame) for 150 ms after it, so the words, their starts
	 * and ends keep their spectrum whole; between words the floor goes down to the reduction asked. */
	if (f >= FIRST) {
		unsigned k0 = (unsigned)(150.f * N / d->rate), k1 = (unsigned)(4000.f * N / d->rate);
		float sp = 0, sn = 0;
		for (unsigned k = k0; k <= k1 && k < K; k++) {
			sp += d->re[k] * d->re[k] + d->im[k] * d->im[k];
			sn += d->lambda[k];
		}
		float hold = powf(0.5f, hop_ms / 50.f);
		if (sp > DN_SPEECH_SNR * sn)
			d->speech = 1;
		else
			d->speech *= hold;
		float want = d->speech > 0.125f ? DN_SPEECH_FLOOR : d->gmin; /* 3 half-lives: 150 ms */
		/* glide to it: up in one frame (a word's start), down over ~50 ms */
		if (want > d->floor_now)
			d->floor_now = want;
		else
			d->floor_now += (want - d->floor_now) * (1 - powf(0.5f, hop_ms / 15.f));
	}
	float gfloor = d->floor_now > d->gmin ? d->floor_now : d->gmin;
	for (unsigned k = 0; k < K; k++) {
		float P = d->re[k] * d->re[k] + d->im[k] * d->im[k];
		float g;
		if (f < FIRST) {
			/* the first 43 ms: take what is heard as the noise, pass it through */
			d->lambda[k] = f ? d->lambda[k] + (P - d->lambda[k]) / (f + 1) : P;
			d->prev[k] = P;
			g = 1;
		} else {
			float lam = d->lambda[k] > 1e-20f ? d->lambda[k] : 1e-20f;
			float gamma = P / lam;
			/* speech presence probability, then the noise estimate (Gerkmann & Hendriks) */
			float pr = 1.f / (1.f + (1 + xi_h1) * expf(-gamma * g_h1));
			d->pbar[k] = a_pbar * d->pbar[k] + (1 - a_pbar) * pr;
			if (d->pbar[k] > 0.99f && pr > 0.99f)
				pr = 0.99f;
			d->lambda[k] = a_noise * lam + (1 - a_noise) * ((1 - pr) * P + pr * lam);
			/* decision-directed a priori SNR and Wiener's gain */
			float ml = gamma - 1 > 0 ? gamma - 1 : 0;
			float xi = a_dd * d->prev[k] / lam + (1 - a_dd) * ml;
			if (xi < xi_min)
				xi = xi_min;
			g = xi / (1 + xi);
			if (g < gfloor)
				g = gfloor;
			d->prev[k] = g * g * P;
		}
		d->re[k] *= g;
		d->im[k] *= g;
		if (k && k < N / 2) { /* the mirror half, for a real output */
			d->re[N - k] = d->re[k];
			d->im[N - k] = -d->im[k];
		}
	}
	fft(d, d->re, d->im, 1);

	for (unsigned i = 0; i < S; i++)
		d->ola[i] += d->re[N - S + i] / N * d->wout[i];
	memcpy(d->outq, d->ola, sizeof d->outq);
	memmove(d->ola, d->ola + H, (S - H) * sizeof *d->ola);
	memset(d->ola + S - H, 0, H * sizeof *d->ola);
	d->outpos = 0;
}

static void dn_set_reduction(struct dn *d, float db)
{
	if (!(db >= 0)) /* NaN too */
		db = 0;
	if (db > 40)
		db = 40;
	if (db != d->reduction_db) {
		d->reduction_db = db;
		d->gmin = powf(10, -db / 20.f);
	}
}

static void dn_process(struct dn *d, const float *in, float *out, unsigned long n)
{
	for (unsigned long i = 0; i < n; i++) {
		float x = in[i];
		if (!isfinite(x))
			x = 0;
		d->in[N - H + d->fill] = x;
		out[i] = d->outq[d->outpos++];
		if (++d->fill == H) {
			dn_frame(d);
			memmove(d->in, d->in + H, (N - H) * sizeof *d->in);
			d->fill = 0;
		}
	}
}

#ifndef DN_TEST
/* LADSPA's ABI (the public ladspa.h, version 1.1), declared here: Holo has no ladspa.h */
typedef float LADSPA_Data;
typedef void *LADSPA_Handle;
typedef int LADSPA_Properties;
typedef int LADSPA_PortDescriptor;
typedef int LADSPA_PortRangeHintDescriptor;
typedef struct {
	LADSPA_PortRangeHintDescriptor HintDescriptor;
	LADSPA_Data LowerBound, UpperBound;
} LADSPA_PortRangeHint;
typedef struct _LADSPA_Descriptor {
	unsigned long UniqueID;
	const char *Label;
	LADSPA_Properties Properties;
	const char *Name, *Maker, *Copyright;
	unsigned long PortCount;
	const LADSPA_PortDescriptor *PortDescriptors;
	const char *const *PortNames;
	const LADSPA_PortRangeHint *PortRangeHints;
	void *ImplementationData;
	LADSPA_Handle (*instantiate)(const struct _LADSPA_Descriptor *, unsigned long);
	void (*connect_port)(LADSPA_Handle, unsigned long, LADSPA_Data *);
	void (*activate)(LADSPA_Handle);
	void (*run)(LADSPA_Handle, unsigned long);
	void (*run_adding)(LADSPA_Handle, unsigned long);
	void (*set_run_adding_gain)(LADSPA_Handle, LADSPA_Data);
	void (*deactivate)(LADSPA_Handle);
	void (*cleanup)(LADSPA_Handle);
} LADSPA_Descriptor;
#define LADSPA_PROPERTY_HARD_RT_CAPABLE 0x4
#define LADSPA_PORT_INPUT 0x1
#define LADSPA_PORT_OUTPUT 0x2
#define LADSPA_PORT_CONTROL 0x4
#define LADSPA_PORT_AUDIO 0x8
#define LADSPA_HINT_BOUNDED_BELOW 0x1
#define LADSPA_HINT_BOUNDED_ABOVE 0x2
#define LADSPA_HINT_DEFAULT_MIDDLE 0x100

enum { P_IN, P_OUT, P_RED, P_COUNT };

static LADSPA_Handle instantiate(const LADSPA_Descriptor *desc, unsigned long rate)
{
	(void)desc;
	struct dn *d = malloc(sizeof *d);
	if (d)
		dn_init(d, (float)rate);
	return d;
}

static void connect_port(LADSPA_Handle h, unsigned long port, LADSPA_Data *data)
{
	struct dn *d = h;
	if (port == P_IN)
		d->p_in = data;
	else if (port == P_OUT)
		d->p_out = data;
	else if (port == P_RED)
		d->p_red = data;
}

static void activate(LADSPA_Handle h)
{
	dn_reset(h);
}

static void run(LADSPA_Handle h, unsigned long n)
{
	struct dn *d = h;
	if (!d->p_out)
		return;
	if (!d->p_in) {
		memset(d->p_out, 0, n * sizeof *d->p_out);
		return;
	}
	if (d->p_red)
		dn_set_reduction(d, *d->p_red);
	dn_process(d, d->p_in, d->p_out, n);
}

static void cleanup(LADSPA_Handle h)
{
	free(h);
}

static const LADSPA_PortDescriptor port_desc[P_COUNT] = {
	LADSPA_PORT_INPUT | LADSPA_PORT_AUDIO,
	LADSPA_PORT_OUTPUT | LADSPA_PORT_AUDIO,
	LADSPA_PORT_INPUT | LADSPA_PORT_CONTROL,
};
static const char *const port_names[P_COUNT] = { "In", "Out", "reduction" };
static const LADSPA_PortRangeHint port_hints[P_COUNT] = {
	{ 0, 0, 0 },
	{ 0, 0, 0 },
	{ LADSPA_HINT_BOUNDED_BELOW | LADSPA_HINT_BOUNDED_ABOVE | LADSPA_HINT_DEFAULT_MIDDLE, 0, 40 },
};

static const LADSPA_Descriptor descriptor = {
	.UniqueID = 0x51d0e5,
	.Label = "quest1_denoise",
	.Properties = LADSPA_PROPERTY_HARD_RT_CAPABLE,
	.Name = "Quest 1 microphone fan noise reduction",
	.Maker = "Quest1-SteamOS",
	.Copyright = "MIT",
	.PortCount = P_COUNT,
	.PortDescriptors = port_desc,
	.PortNames = port_names,
	.PortRangeHints = port_hints,
	.instantiate = instantiate,
	.connect_port = connect_port,
	.activate = activate,
	.run = run,
	.cleanup = cleanup,
};

__attribute__((visibility("default"))) const LADSPA_Descriptor *ladspa_descriptor(unsigned long index)
{
	return index == 0 ? &descriptor : NULL;
}
#endif
