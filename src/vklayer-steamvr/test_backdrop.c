// test_backdrop.c: quest1_backdrop.h: an older drawing of the surroundings lies where the new camera sees it, nothing drawn over them
// falls outside the parts Monado is told of, and one eye's are drawn in a frame, never both. Exits 0 when every check passes. Built and
// run by tests/test_native.py.
#include <stdio.h>
#include <stdlib.h>

#include "quest1_backdrop.h"
#include "quest1_eyerect.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static float rnd(float a, float b) { return a + (b - a) * (float)rand() / (float)RAND_MAX; }

//! r = a * b, 4x4 row-major
static void mul(float r[16], const float a[16], const float b[16])
{
	float t[16];
	for (int i = 0; i < 4; i++)
		for (int k = 0; k < 4; k++) {
			t[i * 4 + k] = 0;
			for (int j = 0; j < 4; j++)
				t[i * 4 + k] += a[i * 4 + j] * b[j * 4 + k];
		}
	memcpy(r, t, sizeof(t));
}

static void turn(float r[16], float yaw, float pitch, float roll)
{
	const float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch), cr = cosf(roll), sr = sinf(roll);
	const float Y[16] = {cy, 0, sy, 0, 0, 1, 0, 0, -sy, 0, cy, 0, 0, 0, 0, 1}, P[16] = {1, 0, 0, 0, 0, cp, -sp, 0, 0, sp, cp, 0, 0, 0, 0, 1},
	            R[16] = {cr, -sr, 0, 0, sr, cr, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	mul(r, P, Y);
	mul(r, R, r);
}

//! A draw's uniforms: an eye at `pos`, turned, with the Quest's uneven view
static void uniforms(float u[48], const float pos[3], float yaw, float pitch, float roll)
{
	const float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, P[16] = {0.917f, 0, -0.174f, 0, 0, 0.834f, -0.106f, 0, 0, 0, -1, -0.1f, 0, 0, -1, 0};
	float R[16], T[16];
	memcpy(T, id, sizeof(T));
	for (int i = 0; i < 3; i++)
		T[i * 4 + 3] = -pos[i];
	turn(R, yaw, pitch, roll);
	memcpy(u, id, sizeof(id));
	mul(u + 16, R, T);
	memcpy(u + 32, P, sizeof(P));
}

static void project(const float u[48], const float p[3], float c[4])
{
	float M[16];
	mul(M, u + 16, u);
	mul(M, u + 32, M);
	for (int r = 0; r < 4; r++)
		c[r] = M[r * 4] * p[0] + M[r * 4 + 1] * p[1] + M[r * 4 + 2] * p[2] + M[r * 4 + 3];
}

static bool inside(const float r[4], float u, float v)
{
	const float m = 1e-3f;
	return u >= r[0] - m && u <= r[2] + m && v >= r[1] - m && v <= r[3] + m;
}

int main(void)
{
	int outlined = 0;
	CHECK(qbd_is_backdrop("distort_geom_aurora_sky_ps.spv") && qbd_is_backdrop("distort_geom_fresnel_ps.spv"));
	CHECK(!qbd_is_backdrop("distort_geom_ps.spv") && !qbd_is_backdrop("distort_geom_grid_ps.spv") && !qbd_is_backdrop(NULL));

	for (int t = 0; t < 20000; t++) {
		float ua[48], ub[48], pos[3] = {rnd(-2, 2), rnd(0.5f, 2), rnd(-2, 2)};
		const float y = rnd(-3, 3), p = rnd(-1.2f, 1.2f), r = rnd(-1, 1);
		uniforms(ua, pos, y, p, r);
		uniforms(ub, pos, y + rnd(-.03f, .03f), p + rnd(-.03f, .03f), r + rnd(-.03f, .03f));
		struct qbd_cam was, now;
		CHECK(qbd_cam_from(&was, ua) && qbd_cam_from(&now, ub));
		float e[3];
		qbd_eye_pos(&now, e);
		CHECK(fabsf(e[0] - pos[0]) + fabsf(e[1] - pos[1]) + fabsf(e[2] - pos[2]) < 1e-3f);

		// a far point: where the new frame shows it, the older drawing is read at the point itself
		const float a = rnd(-3.14f, 3.14f), b = rnd(-1.5f, 1.5f);
		const float far_[3] = {pos[0] + 1e4f * cosf(b) * sinf(a), pos[1] + 1e4f * sinf(b), pos[2] - 1e4f * cosf(b) * cosf(a)};
		float c1[4], c2[4], h[9];
		project(ub, far_, c1);
		project(ua, far_, c2);
		if (c1[3] > 0.3e4f && c2[3] > 0.3e4f) {
			qbd_map(&now, &was, h);
			const float x = c1[0] / c1[3], v = c1[1] / c1[3];
			const float X = x * h[0] + v * h[3] + h[6], Y = x * h[1] + v * h[4] + h[7], Z = x * h[2] + v * h[5] + h[8];
			CHECK(fabsf(X / Z - c2[0] / c2[3]) < 2e-3f && fabsf(Y / Z - c2[1] / c2[3]) < 2e-3f);
		}

		// a mesh that SteamVR bends: each of its vertices, put as its vertex shader puts it, is in the box
		{
			float um[136] = {0}, l[3] = {-0.5f, -0.5f, 0}, g[3] = {0.5f, 0.5f, rnd(0, 0.1f)};
			const float tilt = rnd(-1, 1), sy = rnd(0.05f, 1);
			um[48] = 1, um[53] = cosf(tilt) * sy, um[54] = sinf(tilt), um[57] = -sinf(tilt) * sy, um[58] = cosf(tilt), um[63] = 1;
			um[121] = rnd(0.3f, 6), um[122] = 1 / um[121], um[123] = um[122] / 2;
			const float bl[3] = {l[0], l[1], l[2]}, bg[3] = {g[0], g[1], g[2]};
			qbd_bend(um, l, g);
			for (int k = 0; k < 20; k++) {
				const float s = rnd(0, 1), v[3] = {s - 0.5f, rnd(bl[1], bg[1]), rnd(bl[2], bg[2])};
				const float y = um[53] * v[1] + um[54] * v[2], z = um[57] * v[1] + um[58] * v[2], t = s * um[122] - um[123];
				const float q[3] = {sinf(t) * um[121] - sinf(t) * z, y, (1 - cosf(t)) * um[121] + cosf(t) * z};
				for (int c = 0; c < 3; c++)
					CHECK(q[c] >= l[c] - 1e-4f && q[c] <= g[c] + 1e-4f);
			}
			CHECK(g[1] - l[1] < fabsf(um[53]) + 0.1f * fabsf(um[54]) + 1e-4f); // (no higher than it is)
		}

		// a box anywhere, the eye in it too: every point of it that the eye sees is in the rectangle
		float lo[3], hi[3], rect[4] = {0};
		for (int i = 0; i < 3; i++) {
			lo[i] = pos[i] + rnd(-3, 3);
			hi[i] = lo[i] + rnd(0, 3);
		}
		const bool seen = qbd_rect(ua, lo, hi, rect);
		for (int k = 0; k < 20; k++) {
			const float q[3] = {rnd(lo[0], hi[0]), rnd(lo[1], hi[1]), rnd(lo[2], hi[2])};
			float c[4];
			project(ua, q, c);
			if (c[3] < 0.021f || fabsf(c[0]) > c[3] || fabsf(c[1]) > c[3])
				continue;
			CHECK(seen && inside(rect, .5f + .5f * c[0] / c[3], .5f - .5f * c[1] / c[3]));
		}

		// the same box by its outline: every point of it lies in the cells
		struct qer_cells cells = qer_none();
		float edge[QBD_EDGES][4];
		const unsigned ne = qbd_outline(ua, lo, hi, 1500, 1664, edge);
		CHECK(ne == 0 || ne == QBD_EDGES);
		qer_add_outline(&cells, (const float(*)[4])edge, ne, 1, 1500, 1664);
		for (int k = 0; k < 20 && ne; k++) {
			const float q[3] = {rnd(lo[0], hi[0]), rnd(lo[1], hi[1]), rnd(lo[2], hi[2])};
			float c[4];
			project(ua, q, c);
			CHECK(c[3] > 0.0199f);
			const float x = (.5f + .5f * c[0] / c[3]) * 1500, y = (.5f - .5f * c[1] / c[3]) * 1664;
			if (x >= 0 && x < 1500 && y >= 0 && y < 1664)
				CHECK((cells.row[(int)y / 32] >> ((int)x / 32)) & 1);
		}
		outlined += ne != 0;

		// what is drawn adds up
		struct q1d_stream_half s = {0};
		CHECK(qbd_cover_area(&s, 1500, 1664) == 0);
		qbd_cover(&s, cells.row);
		CHECK(s.ncover == qer_count(&cells));
		cells = qer_none();
		qer_add(&cells, (struct qhr){0, 0, 1500, 832}, 1500, 1664);
		qbd_cover(&s, cells.row);
		CHECK(s.ncover >= 47 * 26 && (s.cells[3] & 1) && qbd_cover_area(&s, 1500, 1664) >= 0.5f && qbd_cover_area(&s, 1500, 1664) <= 1);
		s.ncover = Q1D_COVER_ALL;
		qbd_cover(&s, cells.row);
		CHECK(s.ncover == Q1D_COVER_ALL && qbd_cover_area(&s, 1500, 1664) == 1);
	}
	CHECK(outlined > 100);
	float bad[48];
	const float o[3] = {0, 1, 0};
	uniforms(bad, o, 0, 0, 0);
	bad[20] = 0.0f / 0.0f;
	struct qbd_cam c;
	CHECK(!qbd_cam_from(&c, bad));

	// a still head: from the third frame on, one eye's are drawn in each frame, and none is shown for more than two frames after its own
	unsigned age[2] = {0, 0}, drawn = 0;
	bool have[2] = {false, false};
	for (int f = 0; f < 200; f++) {
		int draws = 0;
		for (int e = 0; e < 2; e++) {
			age[e]++;
			const struct qbd_state s = {.have = have[e], .freebuf = true, .age = age[e], .other_draws = draws > 0};
			const enum qbd_mode m = qbd_decide(&s);
			CHECK(m != QBD_FRAME);
			if (m == QBD_DRAW)
				age[e] = 0, have[e] = true, draws++;
			CHECK(age[e] <= QBD_FRAMES);
		}
		CHECK(f < 4 || draws == 1);
		drawn += (unsigned)draws;
	}
	CHECK(drawn < 205);
	// it moves: drawn again as soon as they would lie more than a pixel or two off; fast: in the frame, as SteamVR does; no buffer free
	struct qbd_state s = {.have = true, .freebuf = true, .age = 1, .px = 0.7f * QBD_PX, .step_px = 0.7f * QBD_PX};
	CHECK(qbd_decide(&s) == QBD_DRAW);
	s.step_px = QBD_PX * 2;
	CHECK(qbd_decide(&s) == QBD_FRAME);
	s = (struct qbd_state){.have = true, .age = 2};
	CHECK(qbd_decide(&s) == QBD_KEEP);
	s.age = 9;
	CHECK(qbd_decide(&s) == QBD_FRAME);

	// the same head, frames at the panels' rate and at half of it: not faster (it was, and each frame with the surroundings drawn into it made the
	// next ones later)
	const uint64_t per = 9640000;
	float every = 0, late = 0;
	for (int f = 0; f < 100; f++)
		every = qbd_every(every, per), late = qbd_every(late, 2 * per);
	CHECK(fabsf(qbd_pace(every, per) - 1) < 1e-3f && fabsf(qbd_pace(late, per) - 0.5f) < 1e-3f && qbd_pace(every, 0) == 1);
	for (float v = 0.1f; v < 6; v += 0.1f) {
		const struct qbd_state a = {.have = true, .freebuf = true, .age = 2, .px = v, .step_px = v};
		const float w = 2 * v * qbd_pace(late, per);
		const struct qbd_state b = {.have = true, .freebuf = true, .age = 2, .px = w, .step_px = w};
		CHECK(fabsf(v - QBD_PX) < 0.05f || qbd_decide(&a) == qbd_decide(&b));
	}
	every = qbd_every(every, 5000000000ull); // (a pause)
	CHECK(every < 3e7f);

	// an eye that fills up: at once; empty again: after a while, and not for a moment's gap
	struct qbd_full full = {0};
	uint64_t t = 1000000000ull;
	CHECK(!qbd_full(&full, 0.6f, t) && qbd_full(&full, 1, t += 10000000));
	CHECK(qbd_full(&full, 0, t += 10000000) && qbd_full(&full, 1, t += 10000000) && qbd_full(&full, 0.1f, t += QBD_FULL_NS / 2));
	CHECK(!qbd_full(&full, 0.1f, t += QBD_FULL_NS));

	// the play area's walls, all over the view, from frame 50 to 350, and a head that turned fast just before: the surroundings are in the frame for a moment,
	// then apart again with the walls in them. (Until 2026-12-25 the walls counted as covering the eye: in the frame for as long as there were any.)
	struct qbd_full wf = {0};
	unsigned wage = 0, apart = 0;
	bool whave = false, held = false; // (`held`: the buffer has the walls)
	float area = 0.3f;
	for (int f = 0; f < 400; f++) {
		const bool walls = f >= 50 && f < 350;
		wage++;
		const struct qbd_state ws = {.have = whave, .freebuf = true, .age = wage, .step_px = f >= 45 && f < 55 ? 9 : 0};
		const enum qbd_mode m = qbd_full(&wf, area, t += 9640000) ? QBD_FRAME : qbd_decide(&ws);
		if (m == QBD_DRAW)
			wage = 0, whave = true, held = false;
		if (m == QBD_FRAME)
			whave = false;
		area = 0.3f; // (a panel)
		if (walls) {
			const enum qbd_is is = qbd_wall(true, m);
			CHECK(is == (m == QBD_DRAW ? QBD_IS_BACK : m == QBD_KEEP ? QBD_IS_LEFT_OUT : QBD_IS_OVER));
			held |= is == QBD_IS_BACK;
			CHECK(f < 60 || (is != QBD_IS_OVER && held));
			apart += is != QBD_IS_OVER;
		}
		CHECK(f < 355 || !held);
	}
	CHECK(apart >= 290);
	CHECK(qbd_wall(false, QBD_KEEP) == QBD_IS_OVER && qbd_wall(false, QBD_DRAW) == QBD_IS_OVER); // (no surroundings: the room view)
	if (!failed)
		printf("test_backdrop: all checks passed\n");
	return failed;
}
