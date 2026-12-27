// test_walls.c: quest1_walls.h, SteamVR's play area bounds over an app's picture: where they lie in it, and when they are taken out of
// vrcompositor's eyes. Exits 0 when every check passes. Built and run by tests/test_native.py.
#include <stdio.h>
#include <stdlib.h>

#include "quest1_walls.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static float rnd(float lo, float hi) { return lo + (hi - lo) * (float)rand() / (float)RAND_MAX; }

//! A turn by yaw, pitch, roll and a place: row-major, for column vectors
static void pose(float m[16], float yaw, float pitch, float roll, float x, float y, float z)
{
	const float a = cosf(yaw), b = sinf(yaw), c = cosf(pitch), d = sinf(pitch), e = cosf(roll), f = sinf(roll);
	const float t[16] = {a * e + b * d * f, -a * f + b * d * e, b * c, x, c * f, c * e, -d, y, -b * e + a * d * f, b * f + a * d * e, a * c, z, 0, 0, 0, 1};
	memcpy(m, t, sizeof(t));
}
static void mul(const float a[16], const float b[16], float r[16])
{
	float t[16];
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			t[4 * i + j] = a[4 * i] * b[j] + a[4 * i + 1] * b[4 + j] + a[4 * i + 2] * b[8 + j] + a[4 * i + 3] * b[12 + j];
	memcpy(r, t, sizeof(t));
}
static void inverse(const float m[16], float r[16]) // of a pose
{
	float t[16] = {0};
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			t[4 * i + j] = m[4 * j + i];
			t[4 * i + 3] -= m[4 * j + i] * m[4 * j + 3];
		}
	}
	t[15] = 1;
	memcpy(r, t, sizeof(t));
}
static void turned(const float m[16], float r[16]) // the other way round, as the distortion pass' uniforms are
{
	float t[16];
	for (int i = 0; i < 16; i++)
		t[i] = m[4 * (i % 4) + i / 4];
	memcpy(r, t, sizeof(t));
}
static void apply(const float m[16], const float p[4], float r[4])
{
	for (int i = 0; i < 4; i++)
		r[i] = m[4 * i] * p[0] + m[4 * i + 1] * p[1] + m[4 * i + 2] * p[2] + m[4 * i + 3] * p[3];
}
static const float projection[16] = {1.1f, 0, -.12f, 0, 0, .95f, .06f, 0, 0, 0, -1.01f, -.1f, 0, 0, -1, 0};

//! Points of a room anywhere: the shader's place for them is where the picture's own eye saw them
static void places(void)
{
	for (int round = 0; round < 200; round++) {
		float frame[16], app[16], way[16], view[16], app_view[16], P[16], got[16], u[Q1W_UNIFORMS] = {0};
		pose(frame, rnd(-3, 3), rnd(-1, 1), rnd(-.4f, .4f), rnd(-2, 2), rnd(.5f, 2), rnd(-2, 2)); // the frame's eye, in the pictures' room
		if (round & 1)
			pose(way, rnd(-3, 3), 0, 0, rnd(-2, 2), rnd(-1, 1), rnd(-2, 2)); // the walls' room to the pictures'
		else
			pose(way, 0, 0, 0, 0, 0, 0);
		float step[16];
		pose(step, rnd(-.1f, .1f), rnd(-.1f, .1f), rnd(-.1f, .1f), rnd(-.05f, .05f), rnd(-.05f, .05f), rnd(-.05f, .05f));
		mul(frame, step, app); // the app's, a little before
		inverse(frame, view);
		mul(view, way, view);
		inverse(app, app_view);
		memcpy(P, projection, sizeof(P));
		P[0] = rnd(.7f, 1.4f), P[2] = rnd(-.2f, .2f), P[6] = rnd(-.2f, .2f);

		struct q1w_pic pic = {.have = true, .uv = {0, 0, 1, 1}};
		turned(P, pic.proj);
		turned(app_view, pic.view);
		turned(frame, pic.pose);
		if (round % 3 == 1)
			pic.uv[1] = 1, pic.uv[3] = 0; // a picture whose first row is its last
		if (round % 3 == 2)
			pic.uv[0] = .1f, pic.uv[2] = .8f;
		q1w_way(got, pic.pose, view);
		const float at[3] = {rnd(-1, 1), rnd(-1, 1), rnd(-1, 1)};
		CHECK(q1w_within(got, way, at, .05f, 1e-4f));

		pose(u, rnd(-3, 3), rnd(-1, 1), 0, rnd(-2, 2), rnd(0, 2), rnd(-2, 2));
		u[106] = u[107] = 1; // the texture coordinates as they are
		struct q1w_mesh mesh;
		struct q1w_part part[2], in[2];
		struct q1w_push push, wide, inset;
		const uint32_t w = 1216, h = 1344, eye[2] = {w, h};
		CHECK(q1w_app_parts(part, eye) == 2 && part[0].y == 0 && part[1].y == h + 2 * Q1_APP_EDGE && part[1].half == 1);
		CHECK(q1w_mesh_from(&mesh, u, u) && q1w_view_from(&part[1], &pic, got, 800));
		q1w_push_from(&push, &mesh, &part[1].v);
		// the same picture as one of a stream's: its view in an atlas of 1024 x 4096, with a sharp inset
		struct q1w_pic link = pic;
		const float place[4] = {.2f, .8125f, .6f, .9375f}, tile[4] = {0, .5f, 1, .75f};
		link.uv[0] = 0, link.uv[1] = .75f, link.uv[2] = 1, link.uv[3] = 1;
		CHECK(q1w_link_parts(in, 1, link.uv, place, tile, 1024, 4096) == 2 && in[0].y == 3072 && in[1].y == 2048 && in[1].h == 1024 && in[1].half == 1);
		CHECK(q1w_view_from(&in[0], &link, got, 800) && q1w_view_from(&in[1], &link, got, 800));
		CHECK(fabsf(in[1].v.px - fmaxf(.7f, fminf(2.5f, P[0] * 512 / .4f / 800))) < 1e-4f);
		q1w_push_from(&wide, &mesh, &in[0].v);
		q1w_push_from(&inset, &mesh, &in[1].v);
		for (int k = 0; k < 50; k++) {
			const float p[4] = {rnd(-3, 3), rnd(-2, 2), rnd(-3, 3), 1};
			float in_room[4], there[4], eye[4], clip[4], d[3], s[3];
			apply(u, p, in_room);
			apply(way, in_room, there);
			apply(app_view, there, eye);
			apply(P, eye, clip);
			for (int r = 0; r < 3; r++)
				d[r] = push.model[4 * r] * p[0] + push.model[4 * r + 1] * p[1] + push.model[4 * r + 2] * p[2] + push.model[4 * r + 3];
			for (int r = 0; r < 3; r++)
				s[r] = push.at[3 * r] * d[0] + push.at[3 * r + 1] * d[1] + push.at[3 * r + 2] * d[2];
			CHECK(fabsf(s[2] - clip[3]) < 1e-4f);
			CHECK(fabsf(sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) - sqrtf(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2])) < 1e-4f);
			if (clip[3] < .2f)
				continue;
			// the texture's place of it, as the distortion pass has it, then the copy's row
			const float tu = pic.uv[0] + (.5f + .5f * clip[0] / clip[3]) * (pic.uv[2] - pic.uv[0]);
			const float tv = pic.uv[1] + (.5f - .5f * clip[1] / clip[3]) * (pic.uv[3] - pic.uv[1]);
			const float x = (.5f + .5f * s[0] / s[2]) * w, y = (.5f + .5f * s[1] / s[2]) * (h + 2 * Q1_APP_EDGE) - Q1_APP_EDGE;
			const float room = 0.01f + 1e-5f * (fabsf(x) + fabsf(y));
			CHECK(fabsf(x - tu * w) < room && fabsf(y - tv * h) < room);
			const float lo[3] = {p[0] - .02f, p[1] - .02f, p[2] - .02f}, hi[3] = {p[0] + .02f, p[1] + .02f, p[2] + .02f};
			if (tu > 0 && tu < 1 && tv > 0 && tv < 1)
				CHECK(q1w_seen(&push, lo, hi));
			const struct q1w_push *two[2] = {&wide, &inset};
			const float au = .5f + .5f * clip[0] / clip[3], av = .75f + .25f * (.5f - .5f * clip[1] / clip[3]); // its place in the atlas
			for (int q = 0; q < 2; q++) {
				const float *o = in[q].of;
				for (int r = 0; r < 3; r++)
					s[r] = two[q]->at[3 * r] * d[0] + two[q]->at[3 * r + 1] * d[1] + two[q]->at[3 * r + 2] * d[2];
				const float x = .5f + .5f * s[0] / s[2], y = .5f + .5f * s[1] / s[2], tx = (au - o[0]) / (o[2] - o[0]), ty = (av - o[1]) / (o[3] - o[1]);
				CHECK(fabsf(x - tx) < 1e-4f * (1 + fabsf(x)) && fabsf(y - ty) < 1e-4f * (1 + fabsf(y)));
				if (tx > 0 && tx < 1 && ty > 0 && ty < 1)
					CHECK(q1w_seen(two[q], lo, hi));
			}
		}
		// what is behind the picture's eye, and far beside it, is not drawn
		float back[4], from[16];
		inverse(way, from);
		mul(from, app, from);
		float m[16];
		inverse(u, m);
		mul(m, from, m);
		for (int k = 0; k < 2; k++) {
			const float away[4] = {k ? 5.f : 0, 0, k ? -1.f : 1.f, 1};
			apply(m, away, back);
			const float lo[3] = {back[0] - .1f, back[1] - .1f, back[2] - .1f}, hi[3] = {back[0] + .1f, back[1] + .1f, back[2] + .1f};
			CHECK(!q1w_seen(&push, lo, hi));
		}
	}
}

static void meshes(void)
{
	float u[Q1W_UNIFORMS] = {0};
	struct q1w_mesh m;
	pose(u, .3f, 0, 0, 1, 2, 3);
	u[96] = .1f, u[97] = .2f, u[98] = .3f, u[99] = .4f;
	u[104] = .25f, u[105] = .5f, u[106] = 1.25f, u[107] = 2;
	CHECK(q1w_mesh_from(&m, u, u) && m.colour[3] == .4f && m.model[3] == 1);
	CHECK(fabsf(m.uv[0] * .5f + m.uv[4] - .75f) < 1e-6f && fabsf(m.uv[3] * .5f + m.uv[5] - 1.25f) < 1e-6f && !m.uv[1] && !m.uv[2]);
	u[125] = .7f; // turned around the middle
	CHECK(q1w_mesh_from(&m, u, u));
	const float x = .9f, y = .2f, c = cosf(.7f), s = sinf(.7f);
	CHECK(fabsf(m.uv[0] * x + m.uv[1] * y + m.uv[4] - ((x - .5f) * c - (y - .5f) * s + .5f)) < 1e-6f);
	CHECK(fabsf(m.uv[2] * x + m.uv[3] * y + m.uv[5] - ((x - .5f) * s + (y - .5f) * c + .5f)) < 1e-6f);
	u[13] = .5f; // no place in a room
	CHECK(!q1w_mesh_from(&m, u, u));
	u[13] = 0, u[7] = NAN;
	CHECK(!q1w_mesh_from(&m, u, u));

	// a picture that is not one: SteamVR's uniforms before an app's first, or another layout
	struct q1w_part v[2];
	const uint32_t eye[2] = {1000, 1000};
	q1w_app_parts(v, eye);
	struct q1w_pic p = {.have = true, .uv = {0, 0, 1, 1}};
	float one[16];
	pose(one, 0, 0, 0, 0, 0, 0);
	CHECK(!q1w_view_from(v, &p, one, 800));
	turned(projection, p.proj);
	turned(one, p.view);
	CHECK(q1w_view_from(v, &p, one, 800));
	CHECK(!q1w_view_from(v, &p, one, 0));
	p.uv[2] = 0;
	CHECK(!q1w_view_from(v, &p, one, 800));
	p.uv[2] = 1;
	memcpy(p.proj, projection, sizeof(projection)); // (the other way round)
	CHECK(!q1w_view_from(v, &p, one, 800));
	turned(projection, p.proj);
	p.view[0] = NAN;
	CHECK(!q1w_view_from(v, &p, one, 800));

	// a stream's parts: no inset, and views that are not in the buffer
	const float wide[4] = {0, .25f, 1, .5f}, none[4] = {0}, place[4] = {.2f, .3f, .6f, .4f}, tile[4] = {0, 0, 1, .25f}, off[4] = {0, .9f, 1, 1.1f};
	const float bad[4] = {0, NAN, 1, .5f}, thin[4] = {.2f, .4f, .6f, .4f};
	CHECK(q1w_link_parts(v, 0, wide, none, none, 1024, 4096) == 1 && v[0].x == 0 && v[0].y == 1024 && v[0].w == 1024 && v[0].h == 1024);
	CHECK(q1w_link_parts(v, 0, wide, place, tile, 1024, 4096) == 2 && v[1].y == 0 && v[1].of[1] == .3f);
	CHECK(!q1w_link_parts(v, 0, none, none, none, 1024, 4096) && !q1w_link_parts(v, 0, off, none, none, 1024, 4096));
	CHECK(!q1w_link_parts(v, 0, bad, none, none, 1024, 4096) && !q1w_link_parts(v, 0, wide, place, none, 1024, 4096));
	CHECK(!q1w_link_parts(v, 0, wide, thin, tile, 1024, 4096));
	// a picture has its walls for a while
	// (a late frame is no reason to give them up, one without any is, a moment later)
	CHECK(!q1w_known(0, false, 5) && q1w_known(5, false, 4 + Q1W_SLOW_NS) && !q1w_known(5, false, 5 + Q1W_SLOW_NS));
	CHECK(q1w_known(5, true, 4 + Q1W_OLD_NS) && !q1w_known(5, true, 5 + Q1W_OLD_NS) && !q1w_known(9, false, 5));
	CHECK(!q1w_carried(0, 5) && q1w_carried(5, 5) && q1w_carried(5, 4 + Q1W_OLD_NS) && !q1w_carried(5, 5 + Q1W_OLD_NS));

	// a game's picture: since when it was drawn from the same place
	struct q1w_age age = {0};
	float at0[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, .1f, 1.6f, 0}, near0[12], moved0[12];
	memcpy(near0, at0, sizeof(near0)), near0[9] += 5e-5f;
	memcpy(moved0, at0, sizeof(moved0)), moved0[9] += 5e-4f;
	CHECK(!q1w_carried(age.ns, 1000)); // none yet
	q1w_aged(&age, at0, 1000);
	CHECK(age.ns == 1000 && q1w_carried(age.ns, 999 + Q1W_OLD_NS));
	q1w_aged(&age, near0, 2000);
	CHECK(age.ns == 1000 && !q1w_carried(age.ns, 1000 + Q1W_OLD_NS)); // the same one again
	q1w_aged(&age, moved0, 3000);
	CHECK(age.ns == 3000);

	static struct q1w_list l;
	l.n[1] = 2;
	l.d[1][1].vb = 7, l.d[1][0].ib = 9, l.d[1][2].vb = 11;
	CHECK(q1w_reads(&l, 7) && q1w_reads(&l, 9) && !q1w_reads(&l, 11) && !q1w_reads(&l, 5));
}

//! A frame of a head at yaw `now`, whose pose was written for `then` (radians): its way, in a room `room` away from the walls'
static void frame_way(float out[16], const float room[16], float now, float then, float x, float at[3])
{
	float drawn[16], written[16], view[16], p[16];
	pose(drawn, now, .1f * now, 0, x + .1f * now, 1.6f, 0);
	pose(written, then, .1f * then, 0, x + .1f * then, 1.6f, 0);
	for (int i = 0; i < 3; i++)
		at[i] = drawn[4 * i + 3];
	inverse(drawn, view);
	mul(room, written, written); // the eye, in the pictures' room
	turned(written, p);
	q1w_way(out, p, view);
}

static void rooms(void)
{
	const uint64_t ms = 1000000, frame = 10 * ms;
	const float at[3] = {.5f, 1.6f, -.3f}, rad = 3.14159265f / 180;
	uint64_t t = 1000000 * ms;
	float a[16], b[16], none[16], far[16], eye[3];
	pose(none, 0, 0, 0, 0, 0, 0);
	pose(far, 1.2f, 0, 0, 1, 0, -2);
	// the head at rest: known after a few frames, and nothing when it is next to nothing
	struct q1w_room r = {0};
	pose(a, .002f, 0, 0, 0, .003f, 0);
	q1w_look(&r, a, at, INFINITY, INFINITY, t); // (the first one says nothing: how the head moves is not known)
	CHECK(!r.steady);
	for (int i = 0; i < Q1W_LEARN; i++, t += frame) {
		CHECK(!q1w_ready(&r, t));
		q1w_look(&r, a, at, 0, 0, t);
	}
	CHECK(q1w_ready(&r, t) && r.way[0] == 1 && r.way[7] == 0);

	// a head that never rests, its pose written up to two frames late or early: known within a quarter of a second, in either room, and
	// never moved about by it
	for (int k = 0; k < 2; k++) {
		const float *room = k ? far : none;
		for (int late = -2; late <= 2; late++)
			for (float speed = 10; speed < 120; speed += 25) { // degrees a second
				struct q1w_room m = {0};
				int known = 0;
				float worst = 0, before = 0;
				for (int i = 0; i < 400; i++, t += frame) {
					// to and fro, and a tremor
#define YAW(n) (rad * speed * (.5f * sinf((n) * .01f / .5f) + .002f * sinf((n) * .5f)))
					const float now = YAW(i);
					frame_way(a, room, now, YAW(i + late), .4f, eye);
					q1w_look(&m, a, eye, i ? fabsf(now - before) / rad * 1.02f : INFINITY, i ? .11f * fabsf(now - before) : INFINITY, t);
					before = now;
					if (!q1w_ready(&m, t)) {
						CHECK(!known);
						continue;
					}
					known += !known ? i + 1 : 0;
					float deg, off;
					q1w_apart(m.way, room, eye, &deg, &off);
					worst = fmaxf(worst, deg);
				}
				CHECK(known && known <= 60);
				CHECK(worst <= Q1W_SURE_DEG + .01f);
				if (!k)
					CHECK(q1w_within(m.way, none, eye, 1e-3f, 1e-6f));
				float deg, off;
				q1w_apart(m.way, room, eye, &deg, &off);
				if (!(deg < .4f && off < .02f) || known > 60 || worst > Q1W_SURE_DEG)
					printf("room %d, %.0f degrees a second, %d frames late: known after %d, %.2f degrees at the worst, %.2f and %.3f at the end\n", k, speed, late, known, worst, deg, off);
				CHECK(deg < .4f && off < .02f); // (as the head turned back, it was at rest for a moment)
			}
	}
	// a head that turns evenly makes no room of its own
	struct q1w_room e = {0};
	for (int i = 0; i < 60; i++, t += frame) {
		frame_way(a, none, .01f * i, .01f * (i - 1), 0, eye); // 57 degrees a second, a frame late
		q1w_look(&e, a, eye, .576f, .001f, t);
	}
	CHECK(q1w_ready(&e, t) && q1w_within(e.way, none, eye, 1e-3f, 1e-6f));
	// too fast to tell anything: nothing is learnt, and what is known stays
	struct q1w_room m = {0};
	for (int i = 0; i < 60; i++, t += frame) {
		frame_way(a, none, .07f * i, .07f * (i - 1), 0, eye);
		q1w_look(&m, a, at, 4, 0, t);
		q1w_look(&e, a, at, 4, 0, t);
		CHECK(!q1w_ready(&m, t) && q1w_ready(&e, t));
	}
	// ways that are not one: never
	for (int i = 0; i < 200; i++, t += frame) {
		pose(a, .05f * (float)(i % 5), 0, 0, 0, 0, 0);
		q1w_look(&m, a, at, .1f, .001f, t);
		CHECK(!q1w_ready(&m, t));
	}
	// a frame that does not carry them starts it over
	for (int i = 0; i < 3 * Q1W_LEARN; i++, t += frame) {
		if (i % (Q1W_LEARN - 1) == 0)
			q1w_unfit(&m);
		else
			q1w_look(&m, none, at, 0, 0, t);
		CHECK(!q1w_ready(&m, t));
	}
	// another room at once: vrcompositor's until frames agree on it
	q1w_look(&r, far, at, 0, 0, t);
	CHECK(!q1w_ready(&r, t));
	for (int i = 0; i < Q1W_LEARN; i++, t += frame)
		q1w_look(&r, far, at, 0, 0, t);
	CHECK(q1w_ready(&r, t) && q1w_within(r.way, far, at, .01f, 1e-4f));
	// moved a little, and frames never agree: not for long
	for (int i = 0; i < 60; i++, t += frame) {
		pose(a, 1.2f + .09f + .006f * (i % 2), 0, 0, 1, 0, -2);
		q1w_look(&r, a, at, 0, 0, t);
		CHECK(q1w_ready(&r, t) == (i * frame <= Q1W_LATE_NS));
	}
	// moved a little, and they agree: there
	pose(b, 1.23f, 0, 0, 1, 0, -2);
	for (int i = 0; i < 2 * Q1W_LEARN; i++, t += frame)
		q1w_look(&r, b, at, 0, 0, t);
	CHECK(q1w_ready(&r, t) && q1w_within(r.way, b, at, .01f, 1e-4f));
	// a picture that did not come: a second, two, four, eight, eight
	for (int f = 0; f < 6; f++) {
		CHECK(q1w_ready(&r, t));
		q1w_failed(&r, t);
		const uint64_t hold = (uint64_t)1000 * ms << (f < 3 ? f : 3);
		CHECK(!q1w_ready(&r, t + hold - 1) && q1w_ready(&r, t + hold));
		t += hold;
	}
	t += 60000 * ms;
	q1w_failed(&r, t);
	CHECK(q1w_ready(&r, t + 1000 * ms)); // (long ago)
	// not a number is no way
	struct q1w_room n = {0};
	for (int i = 0; i < 16; i++)
		a[i] = NAN;
	for (int i = 0; i < 2 * Q1W_LEARN; i++)
		q1w_look(&n, a, at, 0, 0, t);
	CHECK(!q1w_ready(&n, t));
}

int main(void)
{
	places();
	meshes();
	rooms();
	if (!failed)
		printf("ok\n");
	return failed;
}
