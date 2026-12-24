// quest1_head_line.h: the head as the PC of a Steam Link VR stream should hear it (quest1_vrlink.c, raw_pose).
// Plain C with no SteamVR type, so that test_head_line.c builds it anywhere.
//
// The PC draws each picture for a steady moment, about 21 ms after vrlink submits it, from ONE of the poses it was given,
// carried on in a straight line: place + velocity * h, turned at a constant rate for h. Which pose changes from picture to
// picture (2026-12-24, worn, 90 Hz: 51 to 65 ms before the submit), so h does too, 73 to 86 ms, while the head goes in curves.
// Given the head's place and speed as they are, each picture's eyes were wrong by another amount than the last one's: near
// things trembled as the head moved, and the PC's own view with them. The headset turns a picture right, never its place.
//
// So the line given is not the head's tangent now: it is the chord of a curve that is there already when the PC reaches it.
//
// The curve, from each pose: the turn goes on at its rate and that rate's slope over the last 45 ms, the eyes with it about the
// neck they are 11 cm from, and the neck at its own velocity and that one's slope; each with a gain below 1 (fitted on a
// recorded head: what is known now is worth less the further ahead). Where the turn brakes harder than that slope says (the slope
// over 28 ms), it is held back at once, not past its stop: without it a sharp turn went past its end and came back ("it bounces",
// 2026-11-21).
//
// The promise: the pose for a moment T is the one predicted when T was `far` ahead, and is not changed after. Every line
// given goes through the promises of the two ends of the PC's range, near and far. Whichever pose the PC takes, it draws T
// from the same promise, but for the curve between the two ends (0.05 mm).
//
// The range is measured: a picture comes back with its pose, and the line it was drawn on is found again exactly
// (q1_head_line_seen), whatever constant turn about the vertical and offset lie between the two spaces.
//
// Numbers, and what was tried and left: docs/streaming.md, "2026-12-24: one line for every pose the PC may take".
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define Q1_LINE_LONG_S 0.045  // the slope's span: shorter shakes more (20 ms: 2 to 3 times), longer comes late (60: 0.3 mm)
#define Q1_LINE_SHORT_S 0.028 // the braking's
#define Q1_LINE_NECK_V 0.85   // the gains, of a velocity and of its slope: the neck's
#define Q1_LINE_NECK_A 0.50
#define Q1_LINE_EYES_V 0.75 // the turn's, for the eyes' place
#define Q1_LINE_EYES_A 0.75
#define Q1_LINE_TURN_V 0.70 // the turn's, for the turn: less, the headset makes up what is short and not what is past
#define Q1_LINE_TURN_A 0.50
#define Q1_LINE_BRAKE 2.0      // how much more than its slope a braking head brakes, by the end
#define Q1_LINE_BRAKE_TURN 3.0 // rad/s^2 beyond the long slope before it counts: the gyroscope's noise is mostly under it,
#define Q1_LINE_BRAKE_EYES 10.0 // and for the eyes, whose place nothing corrects afterwards, well under
#define Q1_LINE_LIGHT_S 0.012   // the light comes that long after the moment the PC draws for
#define Q1_LINE_ACCEL_MAX 30.0  // m/s^2, and
#define Q1_LINE_TURN_ACCEL_MAX 100.0 // rad/s^2: no head does more, a tracking that jumps does
//! A pose that does not come (the driver's thread not run) is not replaced by another source's for this long: the last line goes
//! on, the PC along it. vrserver's own pose of the head has no speed: 2 to 3 times the step in the picture up to 100 ms
//! (simulated: 6.3 mm against 2.6 for a gap of 80), and less than the line's from about 130 on.
#define Q1_LINE_KEEP_NS 100000000ll
#define Q1_LINE_GAP_NS 60000000ll // poses further apart than this do not belong together
#define Q1_LINE_JUMP_M 0.05     // nor does a place this far from where the last one led (the room's centre moved)
#define Q1_LINE_HIST 64         // 270 ms at the 240 poses a second vrlink reads

#define Q1_LINE_AHEAD_S 0.080 // the PC's range until it is measured: its middle, and half of it
#define Q1_LINE_HALF_S 0.007
#define Q1_LINE_HALF_MIN_S 0.005
#define Q1_LINE_HALF_MAX_S 0.012

//! From the neck's turning point to between the eyes, in the head's frame (x right, y up, -z ahead): the Oculus SDK's
//! head model, as driver_quest1's own neck model (ApplyNeckModel)
static const double q1_neck_to_eyes[3] = {0, 0.075, -0.0805};

struct q1_head_pose
{
	double q[4]; //!< w x y z
	double p[3]; //!< m
	double w[3]; //!< rad/s, the head's frame
	double v[3]; //!< m/s
};

struct q1_head_line
{
	struct
	{
		int64_t t;
		struct q1_head_pose is;    //!< as measured
		struct q1_head_pose given; //!< as told to the PC
		double neck[3];            //!< the neck's velocity, m/s
		double an[3], aw[3];       //!< the slopes of neck and of w
		double brake[2];           //!< rad/s^2 along the turn, <= 0, beyond aw: for the turn and for the eyes
	} hist[Q1_LINE_HIST];
	unsigned n, next;
	double ahead, half; //!< the PC's range, s; 0 until measured
	unsigned seen;      //!< pictures measured
};

static inline double q1_dot3(const double a[3], const double b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static inline void q1_cross3(const double a[3], const double b[3], double o[3])
{
	o[0] = a[1] * b[2] - a[2] * b[1], o[1] = a[2] * b[0] - a[0] * b[2], o[2] = a[0] * b[1] - a[1] * b[0];
}

static inline void q1_qmul(const double a[4], const double b[4], double o[4])
{
	const double r[4] = {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3], a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
	                     a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1], a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
	memcpy(o, r, sizeof(r));
}

//! The rotation of vector r (rad, its length the angle)
static inline void q1_qexp(const double r[3], double o[4])
{
	const double a = sqrt(q1_dot3(r, r)), k = a > 1e-9 ? sin(a / 2) / a : 0.5;
	o[0] = cos(a / 2), o[1] = r[0] * k, o[2] = r[1] * k, o[3] = r[2] * k;
}

//! v turned by q
static inline void q1_qturn(const double q[4], const double v[3], double o[3])
{
	double c[3], d[3];
	q1_cross3(q + 1, v, c);
	q1_cross3(q + 1, c, d);
	for (int i = 0; i < 3; i++)
		o[i] = v[i] + 2 * (q[0] * c[i] + d[i]);
}

//! The entry k poses before the newest
static inline unsigned q1_line_at(const struct q1_head_line *s, unsigned k)
{
	return (s->next + 2 * Q1_LINE_HIST - 1 - k) % Q1_LINE_HIST;
}

static inline void q1_line_slopes(struct q1_head_line *s, double span, double an[3], double aw[3])
{
	const int64_t t = s->hist[q1_line_at(s, 0)].t;
	double sx = 0, sxx = 0, y[6] = {0}, xy[6] = {0};
	unsigned m = 0;
	for (unsigned k = 0; k < s->n; k++) {
		const unsigned i = q1_line_at(s, k);
		const double x = (s->hist[i].t - t) / 1e9;
		if (-x > span && k >= 4) // (four poses at least: after a gap, the slope of two would be noise)
			break;
		sx += x, sxx += x * x, m++;
		for (int c = 0; c < 6; c++) {
			const double z = c < 3 ? s->hist[i].neck[c] : s->hist[i].is.w[c - 3];
			y[c] += z, xy[c] += z * x;
		}
	}
	const double den = m * sxx - sx * sx;
	for (int c = 0; c < 6; c++)
		(c < 3 ? an : aw - 3)[c] = m < 4 || den <= 0 ? 0 : (m * xy[c] - sx * y[c]) / den;
}

static inline void q1_line_cap(double a[3], double most)
{
	const double n = sqrt(q1_dot3(a, a));
	for (int c = 0; c < 3 && n > most; c++)
		a[c] *= most / n;
}

//! How much less a turn at n (rad/s) with slope a (along itself) makes in x seconds for a further slope of b < 0, no further
//! than its stop: rad, <= 0
static inline double q1_line_held(double n, double a, double b, double x)
{
	if (b >= 0)
		return 0;
	const double free = n * x + a * x * x / 2, c = a + b;
	const double braked = c < 0 && n < -c * x ? n * n / (2 * -c) : n * x + c * x * x / 2;
	return braked < free ? braked - free : 0;
}

//! The turn from entry i, x seconds on, as a rotation vector in the head's frame, with gains gv and ga and that braking
static inline void q1_line_turn(const struct q1_head_line *s, unsigned i, double x, double gv, double ga, double brake, double r[3])
{
	const double *w = s->hist[i].is.w, *a = s->hist[i].aw, n = sqrt(q1_dot3(w, w));
	const double held = n > 1e-6 ? q1_line_held(n * gv, q1_dot3(a, w) / n * ga, brake, x) / n : 0;
	for (int c = 0; c < 3; c++)
		r[c] = gv * w[c] * x + ga * a[c] * x * x / 2 + held * w[c];
}

//! The curve from entry i, for h seconds after its pose
static inline void q1_line_curve(const struct q1_head_line *s, unsigned i, double h, double p[3], double q[4])
{
	const struct q1_head_pose *is = &s->hist[i].is;
	const double x = h + Q1_LINE_LIGHT_S;
	double r[3], e[4], to[3], d[3];
	q1_line_turn(s, i, x, Q1_LINE_EYES_V, Q1_LINE_EYES_A, s->hist[i].brake[1], r);
	q1_qexp(r, e);
	q1_qturn(e, q1_neck_to_eyes, to);
	for (int c = 0; c < 3; c++)
		to[c] -= q1_neck_to_eyes[c];
	q1_qturn(is->q, to, d);
	for (int c = 0; c < 3; c++)
		p[c] = is->p[c] + Q1_LINE_NECK_V * s->hist[i].neck[c] * x + Q1_LINE_NECK_A * s->hist[i].an[c] * x * x / 2 + d[c];
	q1_line_turn(s, i, x, Q1_LINE_TURN_V, Q1_LINE_TURN_A, s->hist[i].brake[0], r);
	q1_qexp(r, e);
	q1_qmul(is->q, e, q);
}

//! The promise for the moment `far` seconds after t: from the curves of the two poses around t.
static inline void q1_line_promise(const struct q1_head_line *s, int64_t t, double far, double p[3], double q[4])
{
	unsigned k = 0;
	while (k + 1 < s->n && s->hist[q1_line_at(s, k)].t > t)
		k++;
	const unsigned a = q1_line_at(s, k);
	q1_line_curve(s, a, (t - s->hist[a].t) / 1e9 + far, p, q);
	if (!k || s->hist[a].t > t)
		return;
	const unsigned b = q1_line_at(s, k - 1);
	const double f = (double)(t - s->hist[a].t) / (s->hist[b].t - s->hist[a].t);
	double pb[3], qb[4], n = 0;
	q1_line_curve(s, b, (t - s->hist[b].t) / 1e9 + far, pb, qb);
	const double sign = q[0] * qb[0] + q1_dot3(q + 1, qb + 1) < 0 ? -1 : 1;
	for (int c = 0; c < 4; c++)
		q[c] = q[c] * (1 - f) + sign * qb[c] * f, n += q[c] * q[c];
	for (int c = 0; c < 4; c++)
		q[c] /= sqrt(n);
	for (int c = 0; c < 3; c++)
		p[c] = p[c] * (1 - f) + pb[c] * f;
}

//! Whether the PC goes on being told the pose of time pose_ns, or its line, at now_ns
static inline bool q1_head_line_keeps(int64_t now_ns, int64_t pose_ns)
{
	return now_ns - pose_ns < Q1_LINE_KEEP_NS;
}

//! The head's pose `is` of time t_ns: gives what to tell the PC, for that time. The same pose again gives the same.
static inline void q1_head_line(struct q1_head_line *s, int64_t t_ns, const struct q1_head_pose *is, struct q1_head_pose *given)
{
	if (s->n) {
		const unsigned l = q1_line_at(s, 0);
		if (s->hist[l].t == t_ns) {
			*given = s->hist[l].given;
			return;
		}
		const double dt = (t_ns - s->hist[l].t) / 1e9;
		double off[3];
		for (int c = 0; c < 3; c++)
			off[c] = is->p[c] - s->hist[l].is.p[c] - (is->v[c] + s->hist[l].is.v[c]) / 2 * dt;
		if (dt < 0 || t_ns - s->hist[l].t > Q1_LINE_GAP_NS || q1_dot3(off, off) > Q1_LINE_JUMP_M * Q1_LINE_JUMP_M)
			s->n = 0;
	}
	const unsigned i = s->next;
	s->next = (i + 1) % Q1_LINE_HIST;
	s->n += s->n < Q1_LINE_HIST;
	s->hist[i].t = t_ns, s->hist[i].is = *is;
	double sn3[3], sw[3], turning[3], there[3];
	q1_cross3(is->w, q1_neck_to_eyes, turning);
	q1_qturn(is->q, turning, there);
	for (int c = 0; c < 3; c++)
		s->hist[i].neck[c] = is->v[c] - there[c];
	q1_line_slopes(s, Q1_LINE_LONG_S, s->hist[i].an, s->hist[i].aw);
	q1_line_slopes(s, Q1_LINE_SHORT_S, sn3, sw);
	q1_line_cap(s->hist[i].an, Q1_LINE_ACCEL_MAX);
	q1_line_cap(s->hist[i].aw, Q1_LINE_TURN_ACCEL_MAX);
	q1_line_cap(sw, Q1_LINE_TURN_ACCEL_MAX);
	const double n = sqrt(q1_dot3(is->w, is->w));
	const double more = n > 1e-6 ? (q1_dot3(sw, is->w) - q1_dot3(s->hist[i].aw, is->w)) / n : 0;
	const double least[2] = {Q1_LINE_BRAKE_TURN, Q1_LINE_BRAKE_EYES};
	for (int c = 0; c < 2; c++)
		s->hist[i].brake[c] = more < -least[c] ? (more + least[c]) * Q1_LINE_BRAKE : 0;

	const double half = s->half > 0 ? s->half : Q1_LINE_HALF_S, mid = s->ahead > 0 ? s->ahead : Q1_LINE_AHEAD_S;
	const double near = mid - half, far = mid + half;
	double p0[3], q0[4], p1[3], q1[4], d[4];
	q1_line_promise(s, t_ns - (int64_t)((far - near) * 1e9), far, p0, q0); // the one for t + near
	q1_line_promise(s, t_ns, far, p1, q1);                                 // the one for t + far
	const double back[4] = {q0[0], -q0[1], -q0[2], -q0[3]};
	q1_qmul(back, q1, d);
	const double sn = sqrt(q1_dot3(d + 1, d + 1)), k = sn > 1e-12 ? 2 * atan2(sn, fabs(d[0])) / sn * (d[0] < 0 ? -1 : 1) : 2;
	double r[3], e[4];
	for (int c = 0; c < 3; c++) {
		given->v[c] = (p1[c] - p0[c]) / (far - near);
		given->p[c] = p0[c] - given->v[c] * near;
		given->w[c] = d[c + 1] * k / (far - near);
		r[c] = -given->w[c] * near;
	}
	q1_qexp(r, e);
	q1_qmul(q0, e, given->q);
	s->hist[i].given = *given;
}

//! A picture came back from the PC at now_ns, drawn with the head's up direction `up` in the head's frame (the second row of its
//! 3x4 pose). That direction does not change with a turn about the vertical, which is all that may lie between the PC's space and
//! ours, so the line it was drawn on is found by itself: on a worn recording every picture of a head turning about
//! anything else at over 20 degrees a second (35 % of all) fitted its own pose to 0.4 millionths of a radian, the next best
//! pose 50 to 20,000 times worse. Gives h, how far ahead of its pose the picture was drawn, s, and the pose's time; false when it
//! can't tell (a head too still, a turn about the vertical alone).
static inline bool q1_head_line_seen(struct q1_head_line *s, int64_t now_ns, const double up[3], double *h_s, int64_t *pose_ns)
{
	double best = 1e9, second = 1e9, bh = 0;
	int64_t bt = 0;
	for (unsigned k = 0; k < s->n; k++) {
		const unsigned i = q1_line_at(s, k);
		const int64_t age = now_ns - s->hist[i].t;
		if (age < 15000000ll)
			continue;
		if (age > 160000000ll)
			break;
		const struct q1_head_pose *g = &s->hist[i].given;
		const double back[4] = {g->q[0], -g->q[1], -g->q[2], -g->q[3]}, y[3] = {0, 1, 0};
		double u[3], c0[3];
		q1_qturn(back, y, u);
		q1_cross3(g->w, u, c0);
		if (q1_dot3(c0, c0) < 0.17 * 0.17) // 10 degrees a second
			continue;
		double h = 0.08, e2 = 1e9;
		for (int it = 0; it < 4; it++) { // u(h) = u turned by -w h; Newton on h, then what is left
			const double r[3] = {-g->w[0] * h, -g->w[1] * h, -g->w[2] * h};
			double e[4], a[3], d[3], m[3];
			q1_qexp(r, e);
			q1_qturn(e, u, a);
			q1_cross3(a, g->w, d);
			for (int c = 0; c < 3; c++)
				m[c] = up[c] - a[c];
			e2 = q1_dot3(m, m);
			if (it < 3)
				h += q1_dot3(m, d) / q1_dot3(d, d);
			if (!(h > -0.1 && h < 0.4))
				break;
		}
		if (!(h > 0.02 && h < 0.2))
			continue;
		if (e2 < best)
			second = best, best = e2, bh = h, bt = s->hist[i].t;
		else if (e2 < second)
			second = e2;
	}
	if (best > 2e-6 * 2e-6 || second < 25 * best) // (squares: 5 times; a float is good to 0.1 millionth here)
		return false;
	*h_s = bh, *pose_ns = bt;
	// the range: its middle, and 1.6 times the mean distance from it (nine pictures in ten); a picture held up says nothing
	if (!s->seen++)
		s->ahead = Q1_LINE_AHEAD_S, s->half = Q1_LINE_HALF_S;
	const double most = 0.020, off = bh - s->ahead, o = off > most ? most : off < -most ? -most : off;
	const double rate = s->seen < 100 ? 0.05 : 0.01;
	double half = s->half + (1.6 * fabs(o) - s->half) * rate;
	s->half = half < Q1_LINE_HALF_MIN_S ? Q1_LINE_HALF_MIN_S : half > Q1_LINE_HALF_MAX_S ? Q1_LINE_HALF_MAX_S : half;
	const double mid = s->ahead + o * rate;
	s->ahead = mid < 0.035 ? 0.035 : mid > 0.120 ? 0.120 : mid;
	return true;
}
