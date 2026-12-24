// test_head_line: what the PC of a stream is told of the head (quest1_head_line.h), on made-up heads and a made-up PC that takes
// now one pose, now another. Exits 0 when every check passes.
// Build anywhere: cc -std=gnu11 -O2 -o test_head_line test_head_line.c -lm
#include <stdio.h>
#include <stdlib.h>

#include "quest1_head_line.h"
#include "quest1_hmd_read.h"

static int fails;

static void check(const char *what, bool ok)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	fails += !ok;
}

static double rnd(void) // -1 to 1, the same each run
{
	static uint32_t x = 1;
	x = x * 1664525u + 1013904223u;
	return (x >> 8) / 8388608.0 - 1;
}

static void place(int kind, double t, double q[4], double p[3])
{
	double yaw = 0, pitch = 0, x = 0;
	if (kind == 0) // looks about, slowly
		yaw = 0.35 * sin(1.7 * t) + 0.08 * sin(4.3 * t), pitch = 0.15 * sin(2.3 * t + 1), x = 0.04 * sin(1.1 * t);
	if (kind == 1) { // sharp turns of 55 degrees in 0.3 s, and rests
		const double c = fmod(t, 1.4) - 0.5, s = c < 0 ? 0 : c > 0.3 ? 1 : c / 0.3, k = s * s * s * (10 - 15 * s + 6 * s * s);
		yaw = 0.96 * ((int)(t / 1.4) & 1 ? 1 - k : k);
	}
	const double a[4] = {cos(yaw / 2), 0, sin(yaw / 2), 0}, b[4] = {cos(pitch / 2), sin(pitch / 2), 0, 0};
	q1_qmul(a, b, q);
	q1_qturn(q, q1_neck_to_eyes, p);
	p[0] += x;
}

static double apart(const double a[3], const double b[3])
{
	const double d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
	return sqrt(q1_dot3(d, d));
}

static struct q1_head_pose head(int kind, double t)
{
	struct q1_head_pose h;
	double qa[4], qb[4], pa[3], pb[3], d[4];
	place(kind, t - 1e-4, qa, pa), place(kind, t + 1e-4, qb, pb), place(kind, t, h.q, h.p);
	qa[1] = -qa[1], qa[2] = -qa[2], qa[3] = -qa[3];
	q1_qmul(qa, qb, d);
	for (int c = 0; c < 3; c++)
		h.w[c] = 2 * d[c + 1] / 2e-4, h.v[c] = (pb[c] - pa[c]) / 2e-4;
	return h;
}

//! The PC: h seconds after its pose, in a straight line
static void draw(const struct q1_head_pose *g, double h, double q[4], double p[3])
{
	double e[4], r[3];
	for (int c = 0; c < 3; c++)
		r[c] = g->w[c] * h, p[c] = g->p[c] + g->v[c] * h;
	q1_qexp(r, e);
	q1_qmul(g->q, e, q);
}

struct seen
{
	double shake; //!< mm: the picture's eyes against the head's, second difference / 2, rms
	double off;   //!< mm rms
	double past;  //!< the furthest a turn went past its end, degrees
	double wrong; //!< of the measured pictures, how many were wrong by more than 0.2 ms, %
	double told;  //!< the pictures it was measured on, of all
	double ahead; //!< the range's middle at the end, ms
};

//! 30 s: poses each 4.5 ms with gaps of up to 16, 90 pictures a second, each drawn for 21 ms after its submit from a pose
//! `age` +- `spread` ms old then. `line`: what the PC is told goes through quest1_head_line.h, or is the head as measured.
//! `gap`: every 2 s no pose comes for that many ms; the PC is then told the last one again, or, once q1_head_line_keeps says no, the
//! head as it is with no speed (vrserver's).
static struct seen stream(int kind, bool line, double age, double spread, bool loop, double turned, double gap)
{
	enum { N = 8000 };
	static struct q1_head_line s;
	static struct { double t; struct q1_head_pose g; } sent[N];
	memset(&s, 0, sizeof(s));
	struct seen o = {0};
	double t = 1, e[3][3] = {{0}}, sum = 0, all = 0;
	int n = 0, m = 0, told = 0, lost = 0;
	for (int k = 0; k < 2700; k++) {
		const double submit = 1.3 + k / 90.0;
		for (; t < submit && n < N; n++) {
			const struct q1_head_pose is = head(kind, t);
			sent[n].t = t;
			if (line)
				q1_head_line(&s, (int64_t)(t * 1e9), &is, &sent[n].g);
			else
				sent[n].g = is;
			t += n % 23 == 0 ? 0.016 : 0.0045;
			if (gap > 0 && fmod(t, 2) < 0.0045) {
				const double last = t;
				for (t += 0.0045; t < last + gap / 1e3 && n + 1 < N; t += 0.0045) {
					if (!lost && q1_head_line_keeps((int64_t)(t * 1e9), (int64_t)(sent[n].t * 1e9)))
						continue;
					lost++;
					sent[++n].t = t, sent[n].g = head(kind, t);
					memset(sent[n].g.w, 0, sizeof(sent[n].g.w)), memset(sent[n].g.v, 0, sizeof(sent[n].g.v));
				}
				lost = 0;
			}
		}
		const double old = submit - (age + spread * rnd()) / 1e3, target = submit + 0.021;
		int u = n - 1;
		while (u > 0 && sent[u].t > old)
			u--;
		double q[4], p[3], qt[4], pt[3];
		draw(&sent[u].g, target - sent[u].t, q, p);
		place(kind, target + Q1_LINE_LIGHT_S, qt, pt);
		if (loop) { // the picture comes back, in a space of its own: turned about the vertical
			const double c[4] = {cos(turned / 2), 0, sin(turned / 2), 0}, y[3] = {0, 1, 0};
			double w[4], up[3], h;
			int64_t from;
			q1_qmul(c, q, w);
			const double back[4] = {w[0], -w[1], -w[2], -w[3]};
			q1_qturn(back, y, up);
			for (int i = 0; i < 3; i++)
				up[i] = (float)up[i];
			if (q1_head_line_seen(&s, (int64_t)(submit * 1e9), up, &h, &from))
				o.wrong += fabs(h - (target - sent[u].t)) > 2e-4, told++;
		}
		memmove(e, e + 1, sizeof(e[0]) * 2);
		for (int c = 0; c < 3; c++)
			e[2][c] = (p[c] - pt[c]) * 1e3;
		if (k > 200) {
			for (int c = 0; c < 3; c++)
				sum += pow((e[2][c] - 2 * e[1][c] + e[0][c]) / 2, 2), all += e[2][c] * e[2][c];
			m++;
		}
		const double yaw = 2 * atan2(q[2], q[0]) * 180 / M_PI;
		if (kind == 1)
			o.past = fmax(o.past, fmax(yaw - 0.96 * 180 / M_PI, -yaw));
	}
	o.shake = sqrt(sum / m), o.off = sqrt(all / m), o.told = told / 2700.0, o.wrong *= told ? 100.0 / told : 0, o.ahead = s.ahead * 1e3;
	return o;
}

int main(void)
{
	char w[300];
	// The point: whichever pose the PC takes, the pictures' eyes move as if it had always taken one of the same age.
	const struct seen plain = stream(0, false, 58, 7, false, 0, 0), even = stream(0, false, 58, 0, false, 0, 0),
	                  line = stream(0, true, 58, 7, false, 0, 0), worse = stream(0, true, 58, 14, true, 0, 0),
	                  was = stream(0, false, 58, 14, false, 0, 0);
	snprintf(w, sizeof(w), "a head that looks about: the eyes shake %.3f mm, %.3f told as measured, %.3f if the PC's pose were always as old",
	         line.shake, plain.shake, even.shake);
	check(w, line.shake < 0.4 * plain.shake && line.shake < 1.5 * even.shake);
	// (this head has no noise and no surprise: on a recorded one the line is nearer, and what costs a little here is why)
	snprintf(w, sizeof(w), "and are where they were: %.2f mm off, %.2f", line.off, plain.off);
	check(w, line.off < 1.5 * plain.off);
	snprintf(w, sizeof(w), "poses twice as spread: %.3f mm, %.3f told as measured", worse.shake, was.shake);
	check(w, worse.shake < 0.4 * was.shake);

	// Poses that do not come for 74 ms, a gap of the recorded head: the line goes on (vrserver's pose instead: 11 cm off in a bench).
	const struct seen gap = stream(0, true, 58, 7, true, 0, 74), longer = stream(0, true, 58, 7, true, 0, 150);
	snprintf(w, sizeof(w), "no pose for 74 ms: %.3f mm, for 150, vrserver's then: %.3f", gap.shake, longer.shake);
	check(w, gap.shake < 0.5 * longer.shake);

	// A sharp turn does not go far past its end and come back.
	const struct seen turn = stream(1, true, 58, 7, true, 0, 0), bounce = stream(1, false, 58, 7, false, 0, 0);
	snprintf(w, sizeof(w), "sharp turns go %.1f degrees past their end at most, %.1f told as measured", turn.past, bounce.past);
	check(w, turn.past < 0.4 * bounce.past);

	// The range, from the pictures, whatever turn about the vertical the PC's space has.
	const struct seen near = stream(0, true, 34, 5, true, 1.1, 0), far = stream(0, true, 75, 5, true, -2.5, 0);
	snprintf(w, sizeof(w), "a PC that draws 57 ms ahead: measured %.1f, on %.0f %% of the pictures, %.1f %% of them wrong", near.ahead,
	         near.told * 100, near.wrong);
	check(w, fabs(near.ahead - 57) < 3 && near.told > 0.5 && near.wrong < 2);
	snprintf(w, sizeof(w), "98 ms ahead: measured %.1f, on %.0f %%, %.1f %% wrong", far.ahead, far.told * 100, far.wrong);
	check(w, fabs(far.ahead - 98) < 3 && far.told > 0.5 && far.wrong < 2);
	snprintf(w, sizeof(w), "turns about the vertical alone tell nothing: %.0f %%", turn.told * 100);
	check(w, turn.told == 0);

	// A head at rest is told where it is; the same pose twice, the same line.
	struct q1_head_line s;
	memset(&s, 0, sizeof(s));
	struct q1_head_pose rest = {{cos(0.4), 0, sin(0.4), 0}, {1, 1.6, -2}, {0}, {0}}, a, b;
	for (int i = 0; i < 40; i++)
		q1_head_line(&s, 1000000000ll + i * 4500000ll, &rest, &a);
	check("a head at rest", apart(a.p, rest.p) < 1e-9 && fabs(a.q[0] - rest.q[0]) < 1e-9 && fabs(a.q[2] - rest.q[2]) < 1e-9 &&
	                            q1_dot3(a.v, a.v) < 1e-12 && q1_dot3(a.w, a.w) < 1e-12);
	rest.v[0] = 1;
	q1_head_line(&s, 1000000000ll + 39 * 4500000ll, &rest, &b);
	check("the same pose again", !memcmp(&a, &b, sizeof(a)));
	// The room's centre moves 2 m, and tracking stops for a second: nothing of before is in the line.
	rest.v[0] = 0, rest.p[0] = 3;
	q1_head_line(&s, 1000000000ll + 40 * 4500000ll, &rest, &a);
	check("a place that jumps", apart(a.p, rest.p) < 1e-9 && q1_dot3(a.v, a.v) < 1e-12);
	rest.p[0] = 3.01;
	q1_head_line(&s, 2500000000ll, &rest, &a);
	check("after a gap", apart(a.p, rest.p) < 1e-9 && q1_dot3(a.v, a.v) < 1e-12);
	double h;
	int64_t from;
	const double nan3[3] = {NAN, NAN, NAN}, up[3] = {0, 1, 0};
	check("a picture of a head at rest tells nothing", !q1_head_line_seen(&s, 2580000000ll, up, &h, &from) &&
	                                                       !q1_head_line_seen(&s, 2580000000ll, nan3, &h, &from));

	// The driver's pose as it is written: the last whole one, never none.
	struct q1_hmd_pose shm = {.seq = 2, .valid = 1, .time_ns = 100}, last = {0};
	bool good = q1_hmd_read(&shm, &last) == Q1_HMD_READ && last.time_ns == 100;
	shm.time_ns = 200, shm.seq = 3; // its thread is put aside in the middle
	good = good && q1_hmd_read(&shm, &last) == Q1_HMD_WRITTEN && last.time_ns == 100 && last.valid;
	shm.seq = 4;
	good = good && q1_hmd_read(&shm, &last) == Q1_HMD_READ && last.time_ns == 200;
	shm.seq = 6, shm.valid = 0, shm.time_ns = 300; // no pose of the tracking's
	good = good && q1_hmd_read(&shm, &last) == Q1_HMD_NONE && last.time_ns == 200 && last.valid;
	check("a pose being written, or none: the last one", good);
	return fails != 0;
}
