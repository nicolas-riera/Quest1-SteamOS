// SPDX-License-Identifier: MIT
/*
 * q1room_test: the room correction (q1room.h) on synthetic poses, no engine needed. A still head; the engine's
 * frame E jumps (as it does when it falls into a temporary map context, 2026-12-01: 1.37 m and 95 degrees), comes
 * back (relocalized), and jumps again after a tracking gap (standby). Prints where the published head ends up in
 * each phase: it must stay put through the first two, and follow the engine after the gap until a target comes.
 * Build anywhere: cc -O2 -o q1room_test q1room_test.c -lm
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "q1room.h"

static struct pose7 mk(float yaw_deg, float x, float y, float z)
{
	struct pose7 r;
	float h = yaw_deg * 0.0087266f;
	r.q[0] = 0, r.q[1] = sinf(h), r.q[2] = 0, r.q[3] = cosf(h);
	r.p[0] = x, r.p[1] = y, r.p[2] = z;
	return r;
}

static int fails;

static void check(const char *what, struct pose7 got, struct pose7 want, float tol_m, float tol_deg)
{
	float d[3] = {got.p[0] - want.p[0], got.p[1] - want.p[1], got.p[2] - want.p[2]};
	float dm = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), da = q_angle_deg(got.q, want.q);
	int ok = dm <= tol_m && da <= tol_deg;
	fails += !ok;
	printf("%-58s %7.1f mm %6.2f deg  %s\n", what, dm * 1000, da, ok ? "ok" : "FAIL");
}

int main(void)
{
	static struct room r;
	memset(&r, 0, sizeof(r));
	r.c = p_ident();
	r.have_c = 1;
	r.have_world = 1;
	memset(r.world, 0xaa, 16);
	/* the world anchor has a reference: the room is the saved map's frame */
	struct pose7 anchor = mk(10, 0.5f, -0.2f, -1.0f);
	memcpy(r.ref[0].uuid, r.world, 16);
	r.ref[0].t_room_anchor = anchor;
	r.nref = 1;

	struct pose7 head = mk(-95, -0.11f, -0.72f, -1.08f); /* true head, in the saved frame */
	struct pose7 J = mk(95, 1.2f, 0.7f, 0.6f);            /* a temporary context's frame */
	struct pose7 J2 = mk(-30, -0.3f, 0.2f, 0.4f);         /* another one, after a tracking gap */
	float zero[3] = {0, 0, 0};
	struct eng_state s;
	int64_t t = 1000000000LL;
	struct pose7 pub = head;

	/* phase: frame F (pose of the saved frame in the engine's current frame), anchor located or not, tracking state */
	struct { const char *name; struct pose7 F; int located, tracking, pos, ms; } ph[] = {
		{"1. saved map, anchor located", p_ident(), 1, 1, 1, 1000},
		{"2. temporary context, nothing located (carried)", J, 0, 0, 1, 2000},
		{"3. relocalized, anchor located again", p_ident(), 1, 1, 1, 1000},
		{"4. tracking gap (standby)", p_ident(), 0, 0, 0, 2000},
		{"5. after the gap: temporary context, nothing located", J2, 0, 0, 1, 1000},
		{"6. relocalized after the gap", p_ident(), 1, 1, 1, 1000},
	};
	for (unsigned k = 0; k < sizeof(ph) / sizeof(ph[0]); k++) {
		for (int i = 0; i < ph[k].ms * 500 / 1000; i++, t += 2000000) {
			struct pose7 h = p_mul(ph[k].F, head); /* the head as the engine reports it */
			room_track(&r, h.q, h.p, zero, zero, ph[k].pos, t);
			if (i % 25 == 0) {
				memset(&s, 0, sizeof(s));
				s.ok = 1;
				s.nsub = 1;
				memcpy(s.a[0].uuid, r.world, 16);
				s.a[0].handle = 1;
				s.a[0].located = ph[k].located;
				s.a[0].odo = p_mul(ph[k].F, anchor);
				for (int j = 1; j < AS_MAXANCH; j++)
					s.a[j].handle = -1;
				room_update(&r, &s, h.p, ph[k].tracking, t);
			}
			if (ph[k].pos)
				pub = p_mul(r.c, h);
		}
		struct pose7 want = k == 4 ? p_mul(J2, head) : head; /* after a gap the room follows the engine until a target */
		check(ph[k].name, pub, want, 0.005f, 0.5f);
	}
	fails += r.jumps != 2;
	/* 7. two submaps 3 cm and 1.5 degrees apart, the engine going from one to the other five times a second, while the head
	 * moves as a head does (2026-12-23). What is shown must never step: 3 mm between two samples 2 ms apart at the most */
	struct pose7 G = mk(1.5f, 0.03f, 0.0f, 0.0f), last = pub;
	float step = 0, away = 0;
	int before = r.jumps, slides = r.slides;
	for (int i = 0; i < 500 * 6; i++, t += 2000000) {
		float a = i * 0.002f, v[3] = {0.9f * cosf(3 * a), 0.2f * cosf(5 * a), 0}, w[3] = {0, 2 * cosf(4 * a), 0};
		struct pose7 h = mk(-95 + 28.6f * sinf(4 * a), 0.3f * sinf(3 * a), 0.04f * sinf(5 * a), -1.0f), real = h;
		if (i / 100 % 2)
			h = p_mul(G, h);
		room_track(&r, h.q, h.p, v, w, 1, t);
		if (i % 25 == 0) {
			s.a[0].odo = i / 100 % 2 ? p_mul(G, anchor) : anchor;
			room_update(&r, &s, h.p, 1, t);
		}
		pub = p_mul(r.c, h);
		float d = 0, e = 0;
		for (int k = 0; k < 3; k++)
			d += (pub.p[k] - last.p[k]) * (pub.p[k] - last.p[k]), e += (pub.p[k] - real.p[k]) * (pub.p[k] - real.p[k]);
		if (i > 1 && sqrtf(d) > step)
			step = sqrtf(d);
		if (i > 500 && sqrtf(e) > away)
			away = sqrtf(e);
		last = pub;
	}
	int ok = step < 0.003f && away < 0.02f && r.jumps - before >= 25;
	fails += !ok;
	printf("7. between two submaps: %.1f mm at most a sample, %.0f mm from the truth, %d absorbed  %s\n", step * 1000, away * 1000,
	       r.jumps - before, ok ? "ok" : "FAIL");
	/* 8. a head shaken hard with samples that come late (28 ms) is no jump */
	before = r.jumps;
	int64_t t0 = t += 5000000;
	for (int i = 0; i < 2000; i++) {
		float a = (t - t0) * 1e-9f, v[3] = {1.2f * cosf(12 * a), 0, 0}, w[3] = {0, 8 * cosf(12 * a), 0};
		struct pose7 h = mk(-95 + 38.2f * sinf(12 * a), 0.1f * sinf(12 * a), 0, -1.0f);
		if (i == 0)
			r.have_prev = 0;
		room_track(&r, h.q, h.p, v, w, 1, t);
		t += i % 50 == 0 ? 28000000 : 2000000;
	}
	ok = r.jumps == before && r.slides == slides;
	fails += !ok;
	printf("8. a head shaken, samples late: %d jumps, %d slides  %s\n", r.jumps - before, r.slides - slides, ok ? "ok" : "FAIL");
	/* 9. the headset put on: the engine's frame steps by 2.4 then 6.3 degrees, mostly sideways, 20 cm aside, and no target
	 * for 5 s (2026-12-23: the world leant by 8.7 degrees). The world leans by 2 degrees at the most, by none 1.5 s
	 * later, and the head is shown where it was, heading included */
	r.c = p_ident();
	r.have_prev = 0, r.carry = 1;
	struct pose7 lean1 = mk(1, 0, 0, 0), lean2 = mk(5, 0.2f, 0, 0), real = mk(-95, 0.3f, 1.2f, -1.0f), h9 = real;
	float side1[4] = {0, 0, sinf(1.2f / 57.29578f), cosf(1.2f / 57.29578f)}, side2[4] = {0, 0, sinf(4.35f / 57.29578f), cosf(4.35f / 57.29578f)}, qq[4], id[4];
	q_mul(side1, lean1.q, qq), memcpy(lean1.q, qq, sizeof(qq));
	q_mul(side2, lean2.q, qq), memcpy(lean2.q, qq, sizeof(qq));
	float most = 0, end = 0, moved = 0;
	before = r.jumps;
	memset(&s, 0, sizeof(s));
	s.ok = 1;
	for (int j = 0; j < AS_MAXANCH; j++)
		s.a[j].handle = -1;
	for (int i = 0; i < 2500; i++, t += 2000000) {
		h9 = i < 100 ? real : i < 400 ? p_mul(lean1, real) : p_mul(lean2, real);
		room_track(&r, h9.q, h9.p, zero, zero, 1, t);
		if (i % 25 == 0)
			room_update(&r, &s, h9.p, 0, t);
		end = q_level(r.c.q, 180, id);
		if (end > most)
			most = end;
		pub = p_mul(r.c, h9);
		for (int k = 0; k < 3; k++)
			if (fabsf(pub.p[k] - real.p[k]) > moved)
				moved = fabsf(pub.p[k] - real.p[k]);
		if (i == 1150 && end > 0.05f)
			most = 99;
	}
	ok = r.jumps - before == 2 && most <= 2.01f && end < 0.05f && moved < 0.002f;
	fails += !ok;
	printf("9. put on, the frame straightened by the engine: leant %.2f deg at most, %.2f at the end, head moved %.1f mm, %d jumps  %s\n",
	       most, end, moved * 1000, r.jumps - before, ok ? "ok" : "FAIL");
	printf("%d jumps absorbed, %s\n", r.jumps, fails ? "FAILED" : "all ok");
	return fails != 0;
}
