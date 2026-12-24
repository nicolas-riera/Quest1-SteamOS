// quest1_head_rate.h: how fast the head goes, as the PC of a Steam Link VR stream should hear it (quest1_vrlink.c, raw_pose).
// Plain C with no SteamVR type, so that test_head_rate.c builds it anywhere.
//
// The PC draws each picture for where the head will be as it is seen, 50 to 80 ms later, and works that out with constant
// rates: the head turned on at the angular velocity it is given, moved on at the linear one. Both are made here from the
// driver's poses (250 a second).
//
// The turn. As the head stopped, the picture went past it and came back ("it bounces", user, 2026-11-21). While the head
// brakes, the rate given turns it as far as a constant deceleration takes it before it stops: never more than measured, never
// reversed. The deceleration is the rate's least-squares slope over its last 20 ms along the turn, taken twice over
// (Q1_BRAKE_GAIN: the head stops harder than a constant deceleration says, and the slope comes late); and the rate is given
// at 0.9 of the measure. Measured in the stream (2026-11-21, tools/headset-dev: the user's recorded sharp turns and stops
// given to the PC in place of the head, each frame's pose against the head when it is shown, 30 ms after its submit), against
// the rate as measured, in the same session: past the head p99 13.5-15.1 -> 2.9 deg (another session 10.8 -> 1.8-1.9), error
// rms about the same or less (5.6-5.9 -> 5.5; 8.1 -> 6.3-6.7). Tried there too: braking over 30 ms x1, p99 5.3 past; the
// pose's time 10-15 ms earlier (the PC predicting further) cut the error a little more but brought the bounce back whenever
// the PC's horizon was long (p99 6.5-9.6 past); the rate x0.7, 0 past but much later (10.4 deg rms). Offline, a
// constant-acceleration rate (also extending it) halved the error but shook 2-3 times more.
//
// The eyes' place (2026-12-24). What is left of the turn's error is turned back on the headset; an error of the place is
// not: vrlink gives no depth, so what is near is drawn from where the eyes are not, and slides as the head turns. The eyes are
// 11 cm from the point of the neck the head turns about, and most of their speed is that turn. Carried on in a straight line
// at the speed they have, they were short of the head as a turn began and went past it as it ended (the turn's braking,
// above, left the place alone). The velocity given now takes them, over Q1_EYES_AHEAD_S, where the head's turn takes them:
// about the neck, with the turn's own acceleration, not past the moment it stops; the neck goes on at its speed. The
// acceleration is the gyroscope's, over 11 cm: it adds no shake, where the linear velocity's own slope doubled it (simulated).
// Numbers: docs/streaming.md, "The eyes' place while the head turns".
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define Q1_RATE_SPAN_NS 20000000ll
#define Q1_BRAKE_GAIN 2.0
#define Q1_BRAKE_SCALE 0.9
#define Q1_BRAKE_HORIZON_S 0.09 // the PC's horizon, about, as the braking was measured (83 ms on a bench, 97 worn)
//! How far ahead the eyes' velocity is made for: the PC's horizon since 2026-12-23 (64 ms from the picture's start to the
//! light). It need not be exact: with the PC anywhere from 50 to 95 ms ahead, the error is within 15 % of what the true
//! horizon would give (simulated).
#define Q1_EYES_AHEAD_S 0.065
#define Q1_TURN_ACCEL_MAX 60.0 // rad/s^2, as Monado's own prediction (quest1_hmd.c): p99 of the user's head is 32
#define Q1_RATE_HIST 32

//! From the neck's turning point to between the eyes, in the head's frame (x right, y up, -z ahead): the Oculus SDK's
//! head model, as driver_quest1's own neck model (ApplyNeckModel)
static const double q1_neck_to_eyes[3] = {0, 0.075, -0.0805};

struct q1_head_rate
{
	struct
	{
		int64_t t;
		double w[3];
	} hist[Q1_RATE_HIST];
	unsigned n, next;
};

//! The driver's pose of time t_ns has angular velocity w (rad/s, the head's frame). The same pose again changes nothing.
static inline void q1_head_rate_add(struct q1_head_rate *s, int64_t t_ns, const double w[3])
{
	if (s->n && s->hist[(s->next + Q1_RATE_HIST - 1) % Q1_RATE_HIST].t == t_ns)
		return;
	s->hist[s->next].t = t_ns;
	memcpy(s->hist[s->next].w, w, sizeof(s->hist[s->next].w));
	s->next = (s->next + 1) % Q1_RATE_HIST;
	s->n += s->n < Q1_RATE_HIST;
}

//! The angular velocity's slope over the Q1_RATE_SPAN_NS before t_ns (rad/s^2); false with too few poses.
static inline bool q1_head_rate_slope(const struct q1_head_rate *s, int64_t t_ns, double a[3])
{
	double st = 0, stt = 0, sw[3] = {0}, swt[3] = {0};
	unsigned m = 0;
	for (unsigned k = 0; k < s->n; k++) {
		const unsigned i = (s->next + Q1_RATE_HIST - 1 - k) % Q1_RATE_HIST;
		const int64_t age = t_ns - s->hist[i].t;
		if (age < 0 || age > Q1_RATE_SPAN_NS)
			break;
		const double x = -age / 1e9;
		st += x, stt += x * x, m++;
		for (int c = 0; c < 3; c++)
			sw[c] += s->hist[i].w[c], swt[c] += s->hist[i].w[c] * x;
	}
	const double den = m * stt - st * st;
	if (m < 3 || den <= 0)
		return false;
	for (int c = 0; c < 3; c++)
		a[c] = (m * swt[c] - st * sw[c]) / den;
	return true;
}

static inline double q1_dot3(const double a[3], const double b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static inline void q1_cross3(const double a[3], const double b[3], double o[3])
{
	o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}

//! The angular velocity to give for a head turning at w at time t_ns (its pose added before): braked, see the top.
static inline void q1_head_rate_braked(const struct q1_head_rate *s, int64_t t_ns, const double w[3], double out[3])
{
	for (int c = 0; c < 3; c++)
		out[c] = w[c] * Q1_BRAKE_SCALE;
	double slope[3];
	const double wn = sqrt(q1_dot3(w, w));
	if (wn < 1e-6 || !q1_head_rate_slope(s, t_ns, slope))
		return;
	const double a = q1_dot3(slope, w) / wn * Q1_BRAKE_GAIN; // the rate's change along the turn, rad/s^2 (< 0: braking)
	if (a >= 0)
		return;
	const double h = Q1_BRAKE_HORIZON_S;
	const double ang = wn * h, stop = wn * wn / (2 * -a);
	const double braked = wn / -a < h ? stop : wn * h + 0.5 * a * h * h;
	if (braked < ang) {
		const double k = (braked > 0 ? braked : 0) / ang;
		for (int c = 0; c < 3; c++)
			out[c] = w[c] * k * Q1_BRAKE_SCALE;
	}
}

//! v turned by the rotation vector r (rad)
static inline void q1_turn3(const double r[3], const double v[3], double o[3])
{
	const double a = sqrt(q1_dot3(r, r));
	if (a < 1e-9) {
		memcpy(o, v, 3 * sizeof(double));
		return;
	}
	const double k[3] = {r[0] / a, r[1] / a, r[2] / a}, s = sin(a), c = cos(a), d = q1_dot3(k, v) * (1 - c);
	double x[3];
	q1_cross3(k, v, x);
	for (int i = 0; i < 3; i++)
		o[i] = v[i] * c + x[i] * s + k[i] * d;
}

//! The linear velocity to give for eyes that move at v (m/s, the driver's space) with the head at q (w x y z, in it) turning
//! at w (rad/s, the head's frame) at time t_ns, its pose added before: the mean one over Q1_EYES_AHEAD_S, see the top.
static inline void q1_head_eyes_velocity(const struct q1_head_rate *s, int64_t t_ns, const double q[4], const double w[3],
                                         const double v[3], double out[3])
{
	const double T = Q1_EYES_AHEAD_S, *r = q1_neck_to_eyes;
	double a[3];
	if (!q1_head_rate_slope(s, t_ns, a))
		a[0] = a[1] = a[2] = 0;
	const double an = sqrt(q1_dot3(a, a)), wn = sqrt(q1_dot3(w, w));
	if (an > Q1_TURN_ACCEL_MAX)
		for (int c = 0; c < 3; c++)
			a[c] *= Q1_TURN_ACCEL_MAX / an;
	// the turn over T: with its acceleration, and no further than where it stops
	const double along = wn > 1e-6 ? q1_dot3(a, w) / wn : 0;
	double turn[3];
	for (int c = 0; c < 3; c++)
		turn[c] = along < 0 && wn / -along < T ? w[c] * wn / (2 * -along) : w[c] * T + 0.5 * a[c] * T * T;
	// what it moves the eyes by, less what their speed due to it now would: in the head's frame, per second
	double to[3], now[3], d[3], c1[3], c2[3];
	q1_turn3(turn, r, to);
	q1_cross3(w, r, now);
	for (int c = 0; c < 3; c++)
		d[c] = (to[c] - r[c]) / T - now[c];
	// to the driver's space: q d q^-1
	q1_cross3(q + 1, d, c1);
	q1_cross3(q + 1, c1, c2);
	for (int c = 0; c < 3; c++)
		out[c] = v[c] + d[c] + 2 * (q[0] * c1[c] + c2[c]);
}
