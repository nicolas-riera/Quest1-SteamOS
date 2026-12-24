// test_head_rate: the rates the PC predicts the head with (quest1_head_rate.h), on made-up head turns: the eyes, 11 cm from
// the neck, against where the PC draws them. Exits 0 when every check passes.
// Build anywhere: cc -std=gnu11 -O2 -o test_head_rate test_head_rate.c -lm
#include <stdio.h>
#include <stdlib.h>

#include "quest1_head_rate.h"

static int fails;

static void check(const char *what, bool ok)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

struct pose
{
	double q[4], p[3], w[3], v[3];
};

// A head that turns back and forth by `deg` in `secs` (minimum jerk: smooth start and stop), then rests 0.3 s; about the
// vertical, or a nod (pitch). The neck moves at `walk` m/s to the right.
struct motion
{
	double deg, secs, walk;
	bool nod;
};

static double angle(const struct motion *m, double t)
{
	const double cycle = m->secs + 0.3;
	const int turn = (int)floor(t / cycle);
	double s = (t - turn * cycle) / m->secs;
	s = s < 0 ? 0 : s > 1 ? 1 : s;
	const double k = s * s * s * (10 - 15 * s + 6 * s * s);
	return m->deg * M_PI / 180 * (turn & 1 ? 1 - k : k);
}

static void place(const struct motion *m, double t, double q[4], double p[3])
{
	const double a = angle(m, t), r[3] = {m->nod ? a : 0, m->nod ? 0 : a, 0};
	q[0] = cos(a / 2), q[1] = m->nod ? sin(a / 2) : 0, q[2] = m->nod ? 0 : sin(a / 2), q[3] = 0;
	q1_turn3(r, q1_neck_to_eyes, p);
	p[0] += m->walk * t;
}

static struct pose head(const struct motion *m, double t)
{
	struct pose h;
	double q[4], a[3], b[3];
	place(m, t - 1e-4, q, a);
	place(m, t + 1e-4, q, b);
	const double w = (angle(m, t + 1e-4) - angle(m, t - 1e-4)) / 2e-4;
	h.w[0] = m->nod ? w : 0, h.w[1] = m->nod ? 0 : w, h.w[2] = 0;
	for (int c = 0; c < 3; c++)
		h.v[c] = (b[c] - a[c]) / 2e-4;
	place(m, t, h.q, h.p);
	return h;
}

struct result
{
	double rms, lag, past; // mm; ms (> 0: the PC's eyes are ahead of the head's); the furthest past them, mm
};

// The PC draws from p + velocity * ahead: against the eyes then, while they move. As measured, or with the rates' velocity
static struct result run(const struct motion *m, double ahead, bool measured)
{
	struct q1_head_rate s;
	memset(&s, 0, sizeof(s));
	double ee = 0, ev = 0, vv = 0, past = 0;
	unsigned n = 0;
	for (int i = 0; i < 5000; i++) {
		const double t = 0.004 * i;
		const struct pose h = head(m, t), then = head(m, t + ahead);
		const int64_t ns = 1000000000ll + i * 4000000ll;
		double v[3];
		q1_head_rate_add(&s, ns, h.w);
		q1_head_eyes_velocity(&s, ns, h.q, h.w, h.v, v);
		if (measured)
			memcpy(v, h.v, sizeof(v));
		const double speed = sqrt(q1_dot3(then.v, then.v));
		if (i < 25 || speed < 0.02)
			continue;
		double e[3];
		for (int c = 0; c < 3; c++)
			e[c] = h.p[c] + v[c] * ahead - then.p[c];
		const double along = q1_dot3(e, then.v);
		ee += q1_dot3(e, e), ev += along, vv += speed * speed, n++;
		past = along / speed > past ? along / speed : past;
	}
	return (struct result){sqrt(ee / n) * 1e3, ev / vv * 1e3, past * 1e3};
}

int main(void)
{
	static const struct
	{
		const char *name;
		struct motion m;
	} turns[] = {
	    {"a sharp turn, 70 deg in 0.4 s", {70, 0.4, 0, false}},
	    {"a turn, 40 deg in 0.45 s", {40, 0.45, 0, false}},
	    {"a nod, 25 deg in 0.4 s", {25, 0.4, 0, true}},
	    {"a turn while walking", {60, 0.5, 0.8, false}},
	};
	for (unsigned k = 0; k < sizeof(turns) / sizeof(turns[0]); k++)
		for (double ahead = 0.050; ahead < 0.081; ahead += 0.015) {
			const struct result was = run(&turns[k].m, ahead, true), is = run(&turns[k].m, ahead, false);
			printf("     %s, %2.0f ms ahead: %.1f mm rms, %+.0f ms, %.1f past -> %.1f, %+.0f, %.1f\n", turns[k].name, ahead * 1e3,
			       was.rms, was.lag, was.past, is.rms, is.lag, is.past);
			check("the eyes' error is 40 % less at least", is.rms < 0.6 * was.rms);
			check("they go less far past the head", is.past < 0.75 * was.past);
			check("they are neither behind nor ahead by more than 5 ms", fabs(is.lag) < 5);
		}

	// a head that turns at a constant rate: the eyes go on their circle, not off it
	struct q1_head_rate s;
	memset(&s, 0, sizeof(s));
	const double w[3] = {0, 3.5, 0};
	for (int i = 0; i < 10; i++)
		q1_head_rate_add(&s, 1 + i * 4000000ll, w);
	const double q[4] = {cos(0.4), 0, sin(0.4), 0}, turned[3] = {0, 0.8, 0}, then[3] = {0, 0.8 + 3.5 * Q1_EYES_AHEAD_S, 0};
	double p[3], at[3], rate[3] = {0, 3.5, 0}, v[3], out[3];
	q1_turn3(turned, q1_neck_to_eyes, p);
	q1_turn3(then, q1_neck_to_eyes, at);
	q1_cross3(rate, p, v);
	q1_head_eyes_velocity(&s, 1 + 9 * 4000000ll, q, w, v, out);
	double far = 0, straight = 0;
	for (int c = 0; c < 3; c++) {
		far += fabs(p[c] + out[c] * Q1_EYES_AHEAD_S - at[c]);
		straight += fabs(p[c] + v[c] * Q1_EYES_AHEAD_S - at[c]);
	}
	check("a steady turn: on the circle", far < 1e-6 && straight > 1e-3);

	// no turn: the speed as measured
	const double still[3] = {0, 0, 0}, walk[3] = {0.3, -0.1, 0.7};
	memset(&s, 0, sizeof(s));
	for (int i = 0; i < 10; i++)
		q1_head_rate_add(&s, 1 + i * 4000000ll, still);
	q1_head_eyes_velocity(&s, 1 + 9 * 4000000ll, q, still, walk, out);
	check("no turn: the speed as it is", fabs(out[0] - 0.3) + fabs(out[1] + 0.1) + fabs(out[2] - 0.7) < 1e-9);

	// the turn's own rate, as before: 0.9 of it steady, less while it brakes, never the other way
	q1_head_rate_braked(&s, 1, w, out);
	check("the rate steady: 0.9 of it", fabs(out[1] - 3.5 * 0.9) < 1e-9 && out[0] == 0 && out[2] == 0);
	memset(&s, 0, sizeof(s));
	double wb[3] = {0, 3.5, 0};
	for (int i = 0; i < 10; i++, wb[1] -= 0.12) // 30 rad/s^2
		q1_head_rate_add(&s, 1 + i * 4000000ll, wb);
	wb[1] += 0.12;
	q1_head_rate_braked(&s, 1 + 9 * 4000000ll, wb, out);
	// it stops wn / 60 s from now, before the 90 ms: half of what it would turn until then
	check("the rate while braking: as far as it stops", fabs(out[1] - 0.9 * wb[1] * wb[1] / (2 * 60) / 0.09) < 1e-6);

	printf("%s\n", fails ? "FAILED" : "all passed");
	return fails != 0;
}
