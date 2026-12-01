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
	printf("%d jumps absorbed, %s\n", r.jumps, fails ? "FAILED" : "all ok");
	return fails != 0;
}
