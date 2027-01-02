// test_ctrls_fit.c: a hand and a head that move, vrcompositor's draws made from them as SteamVR does, and what quest1_ctrls_fit.h makes of these.
// Build: gcc -std=gnu11 -O2 test_ctrls_fit.c -o test_ctrls_fit -lm
#include "quest1_ctrls_fit.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c) && fails++ < 20) \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	} while (0)

static float rnd(float a, float b) { return a + (b - a) * (float)rand() / (float)RAND_MAX; }

static void any_pose(float m[12], float far)
{
	const float q[4] = {rnd(-1, 1), rnd(-1, 1), rnd(-1, 1), rnd(-1, 1)}, p[3] = {rnd(-far, far), rnd(-far, far), rnd(-far, far)};
	q1_ctrl_mat(q, p, m);
}

//! The hand `t` seconds on: 20 cm to and fro, turning; rates as fractions of what SteamVR gets are given with it
static void hand_at(double t, double speed, struct q1_ctrl_pose *p)
{
	memset(p, 0, sizeof(*p));
	const double w = 4 * speed;
	const float a = (float)(0.5 * sin(w * t));
	p->at_ns = (int64_t)(t * 1e9);
	p->valid = 1;
	p->q[0] = cosf(a / 2), p->q[2] = sinf(a / 2);
	p->pos[0] = (float)(0.2 * sin(w * t)), p->pos[1] = 1, p->pos[2] = -0.4f;
	p->vel[0] = (float)(0.5 * 0.2 * w * cos(w * t));
	p->ang[1] = (float)(0.5 * 0.5 * w * cos(w * t));
	const float d[4] = {0.9f, 0.3f, 0.2f, 0.1f};
	const float n = sqrtf(0.95f);
	for (int i = 0; i < 4; i++)
		p->dq[i] = d[i] / n;
	p->dt[0] = 0.01f, p->dt[1] = -0.02f, p->dt[2] = 0.05f;
}

// What Monado's log says of a stream at 104 Hz (2026-12-25), 2 s each: the GPU at a warp, in ms x 100, at the longest, and the late commits. `with`: this layer drew the
// controllers at each vsync; `without`: vrcompositor did
struct seen
{
	int warp, most;
	unsigned late;
};
static const struct seen page_with[] = {
	{434, 481, 0}, {410, 466, 0}, {410, 465, 0}, {425, 494, 0}, {447, 516, 0}, {435, 480, 0}, {426, 538, 0}, {390, 498, 0}, {399, 450, 0},
	{397, 451, 0}, {390, 437, 0}, {424, 1207, 18}, {446, 529, 0}, {463, 530, 0}, {446, 516, 0}, {415, 490, 0}, {419, 481, 0}, {418, 489, 0},
	{436, 521, 0}, {455, 523, 0}, {454, 515, 0}, {449, 511, 0}, {442, 514, 0}, {446, 540, 0}, {442, 503, 0}, {440, 528, 0}, {439, 503, 0},
	{412, 483, 0}, {423, 489, 0}, {420, 494, 0}, {413, 482, 0}, {413, 476, 0}, {398, 468, 0}, {404, 465, 0}, {411, 465, 0}, {437, 507, 0},
	{438, 499, 0}, {446, 550, 0}, {394, 449, 0}, {378, 467, 0}, {384, 424, 0}, {388, 438, 0}, {384, 441, 0}, {444, 828, 11}, {456, 529, 0},
	{450, 509, 0}, {417, 491, 0}, {420, 486, 0}, {404, 480, 0}, {399, 475, 0}, {344, 518, 0}, {400, 467, 0}, {396, 455, 0}, {400, 455, 0},
	{429, 502, 0}, {432, 487, 0}, {440, 491, 0}, {451, 518, 0}, {448, 497, 0}, {432, 524, 4}, {384, 448, 0}, {388, 434, 3}, {390, 446, 0},
	{388, 430, 0}, {388, 445, 0}, {462, 993, 15}, {457, 519, 0}, {463, 554, 0}, {439, 514, 0}, {419, 522, 0}, {438, 536, 0}, {429, 529, 0},
	{422, 493, 0}, {417, 490, 0}, {453, 551, 0}, {436, 544, 0}, {430, 522, 0}, {394, 448, 0}, {396, 460, 0}, {402, 456, 0}, {402, 460, 0},
	{394, 458, 0}, {395, 453, 0}, {400, 459, 0}, {412, 483, 0}, {449, 520, 0}, {429, 496, 0}, {447, 531, 0}, {437, 516, 0}, {427, 498, 0},
	{445, 535, 0}, {428, 515, 0}, {427, 503, 0}, {397, 504, 0},
};
static const struct seen page_without[] = {
	{413, 491, 0}, {387, 450, 0}, {395, 454, 0}, {399, 498, 0}, {411, 489, 0}, {421, 474, 0}, {423, 491, 0}, {443, 496, 0}, {438, 494, 0},
	{435, 485, 0}, {399, 504, 0}, {377, 446, 0}, {377, 438, 0}, {384, 442, 0}, {381, 436, 0}, {423, 1162, 13}, {448, 534, 0}, {437, 527, 0},
	{413, 493, 0}, {383, 472, 0}, {384, 449, 0}, {400, 495, 0}, {410, 498, 0}, {433, 499, 0}, {431, 508, 0}, {433, 498, 0}, {431, 504, 0},
	{425, 495, 0}, {409, 482, 0}, {415, 476, 0}, {396, 466, 0}, {422, 468, 0}, {418, 502, 0}, {388, 443, 0}, {393, 580, 0}, {353, 408, 0},
	{367, 427, 0}, {370, 434, 0}, {389, 449, 0}, {387, 452, 0}, {388, 453, 0}, {388, 568, 0}, {419, 522, 0}, {410, 507, 0}, {388, 492, 0},
	{385, 434, 0}, {386, 448, 0}, {389, 437, 0}, {388, 840, 6}, {387, 450, 0}, {395, 509, 0}, {354, 421, 0}, {359, 554, 0}, {414, 477, 0},
	{408, 500, 1}, {388, 451, 0}, {403, 462, 0}, {421, 484, 0}, {419, 514, 0}, {451, 540, 0}, {449, 544, 2}, {444, 520, 0}, {440, 496, 0},
	{428, 510, 1}, {422, 496, 0}, {424, 495, 0}, {421, 483, 0}, {400, 475, 0}, {390, 447, 0}, {392, 459, 0}, {435, 498, 0}, {426, 495, 0},
	{427, 500, 0}, {446, 509, 0}, {434, 494, 0}, {440, 503, 0}, {429, 496, 0}, {419, 490, 0}, {412, 483, 0}, {395, 631, 3},
};
static const struct seen room_with[] = {
	{625, 804, 141}, {612, 730, 136}, {617, 821, 135}, {612, 730, 144}, {603, 779, 144}, {578, 722, 72}, {591, 740, 92}, {599, 750, 120}, {580, 726, 73},
	{588, 729, 82}, {601, 756, 120}, {603, 724, 116}, {613, 722, 80}, {611, 784, 92}, {618, 734, 162}, {602, 715, 110}, {607, 789, 119}, {618, 796, 139},
	{581, 747, 112}, {588, 726, 85}, {580, 734, 60}, {592, 710, 95}, {572, 708, 57}, {562, 679, 44}, {590, 748, 122}, {556, 641, 3}, {569, 708, 18},
	{542, 634, 15}, {536, 615, 4}, {535, 655, 2}, {631, 876, 83}, {591, 769, 134}, {657, 908, 103}, {577, 976, 85}, {579, 719, 55}, {531, 625, 0},
	{550, 792, 25}, {548, 609, 0}, {553, 796, 5}, {605, 822, 103}, {583, 893, 28}, {544, 676, 19}, {546, 625, 5}, {554, 746, 44}, {531, 663, 3},
	{536, 617, 0}, {534, 648, 4},
};
static const struct seen room_without[] = {
	{524, 630, 0}, {609, 1025, 70}, {593, 727, 40}, {580, 714, 11}, {587, 693, 0}, {593, 767, 16}, {575, 762, 6}, {540, 660, 0}, {554, 668, 0},
	{563, 710, 19}, {530, 619, 0}, {538, 658, 0}, {545, 666, 0}, {548, 717, 17}, {549, 736, 26}, {545, 659, 0}, {574, 692, 1}, {560, 677, 2},
	{598, 745, 29}, {543, 776, 29}, {581, 716, 39}, {567, 688, 24}, {567, 650, 0}, {578, 699, 6}, {564, 689, 19}, {556, 650, 2}, {567, 643, 0},
	{562, 640, 0}, {564, 658, 0}, {563, 647, 0}, {567, 653, 6}, {566, 680, 7}, {551, 636, 2}, {574, 683, 0}, {547, 622, 0}, {549, 618, 0},
	{560, 678, 2}, {569, 691, 0}, {596, 808, 42}, {572, 805, 23}, {597, 876, 31}, {575, 730, 22}, {639, 895, 81}, {562, 683, 17}, {568, 644, 11},
	{563, 641, 0}, {571, 694, 4}, {568, 650, 4}, {563, 647, 6}, {555, 633, 0}, {562, 638, 0}, {561, 668, 4}, {560, 702, 0}, {559, 650, 0},
	{569, 659, 0}, {570, 667, 2}, {554, 645, 3}, {562, 653, 28}, {564, 660, 12}, {566, 785, 19}, {550, 768, 33}, {562, 679, 24}, {556, 641, 13},
	{537, 643, 17}, {581, 744, 38}, {576, 705, 26}, {559, 662, 3}, {592, 827, 84}, {572, 656, 27}, {557, 634, 1}, {556, 656, 4}, {582, 724, 47},
	{558, 709, 38},
};
#define PLAY(a) a, sizeof(a) / sizeof(*(a))

//! 90 s of a scene, over and over; which of its two recordings goes on is the rule's answer. Returns the vsyncs with a picture of the layer's; `late`: the late
//! commits that came, `own`: those there are without the controllers
static unsigned played(const struct seen *with, size_t nw, const struct seen *without, size_t no, float per, unsigned *late, unsigned *own)
{
	struct q1k_give g = {0};
	uint64_t now = 1000000000000ull;
	unsigned drawn = 0, said = 0;
	const unsigned each = 104 * 2;
	*late = *own = 0;
	for (unsigned k = 0; k < 45; k++) {
		const struct seen *s[2] = {&with[k % nw], &without[k % no]};
		// (each 2 s have their late commits in one go, somewhere)
		unsigned at[2];
		for (int i = 0; i < 2; i++)
			at[i] = (unsigned)rnd(0, (float)(each - s[i]->late));
		for (unsigned v = 0; v < each; v++, now += (uint64_t)(per * 1e6f)) {
			const int i = g.gives;
			const unsigned l = v >= at[i] && v < at[i] + s[i]->late;
			*late += l;
			said += l;
			*own += v >= at[1] && v < at[1] + s[1]->late;
			// (the long warps are those of the late commits, or a single one)
			const int warp = l ? (s[i]->warp + s[i]->most) / 2 : v == at[i] ? s[i]->most : s[i]->warp;
			drawn += !q1k_give_look(&g, per - (float)warp / 100 - 2.4f - 1.0f + rnd(-0.4f, 0.4f), said, per, now);
		}
	}
	return drawn;
}

int main(void)
{
	float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
	for (int k = 0; k < 1000; k++) {
		float a[12], b[12], c[12], deg, m;
		any_pose(a, 3);
		for (int i = 0; i < 12; i++)
			a[i] *= i % 4 < 3 ? 0.3f : 1; // (a model has a scale)
		CHECK(q1k_inv(a, b));
		q1k_mul(a, b, c);
		q1k_apart(c, id, &deg, &m);
		CHECK(deg < 0.1f && m < 1e-4f);
	}
	const float none[12] = {0};
	float gone[12];
	CHECK(!q1k_inv(none, gone));
	{ // a turn of 10 degrees is one of 10 degrees
		const float q[4] = {cosf(0.0872665f), 0, sinf(0.0872665f), 0}, p[3] = {0, 0.5f, 0};
		float a[12], deg, m;
		q1_ctrl_mat(q, p, a);
		q1k_apart(a, id, &deg, &m);
		CHECK(fabsf(deg - 10) < 0.05f && fabsf(m - 0.5f) < 1e-5f);
	}

	// the driver's space, the room, a head, two eyes: the way, and the model's seat, from frames with the hand in motion
	for (int run = 0; run < 40; run++) {
		float way[12], seat[12], back[12];
		any_pose(way, 2); // (the room to the driver's space)
		CHECK(q1k_inv(way, back));
		any_pose(seat, 0.05f);
		struct q1k_way w = {0};
		struct q1k_seat s = {0};
		float worst_deg = 0, worst_m = 0;
		for (int f = 0; f < 300; f++) {
			const double t = 1 + f / 30.0, speed = f < 150 ? 1 : 0.02; // (moving, then nearly still)
			float head[12], view[2][12], middle[12], eye[2][3];
			any_pose(head, 1);
			float in_room[12];
			q1k_mul(back, head, in_room);
			for (int e = 0; e < 2; e++) {
				float at[12];
				memcpy(at, in_room, sizeof(at));
				for (int r = 0; r < 3; r++)
					at[4 * r + 3] += in_room[4 * r] * (e ? 0.0326f : -0.0326f);
				CHECK(q1k_inv(at, view[e]));
			}
			CHECK(q1k_eyes(view, middle, eye));
			CHECK(fabsf(eye[0][0] + 0.0326f) < 1e-4f && fabsf(eye[1][0] - 0.0326f) < 1e-4f && fabsf(eye[1][1]) < 1e-4f);
			q1k_way_look(&w, head, middle);
			CHECK(w.known == (f >= Q1K_AGREE - 1));
			if (!w.known)
				continue;
			CHECK(q1k_near(w.way, way, 0.1f, 1e-3f));
			// vrcompositor's draw: the hand as SteamVR predicts it, for a moment up to 10 ms off ours
			struct q1_ctrl_pose p;
			hand_at(t, speed, &p);
			float at[12], ours[12], model[12], in[12], inv[12];
			q1_ctrl_at(&p, p.at_ns + 25000000 + (int64_t)rnd(-1e7f, 1e7f), at);
			q1k_mul(back, at, model);
			q1k_mul(model, seat, model);
			q1_ctrl_at(&p, p.at_ns + 25000000, ours);
			CHECK(q1k_inv(ours, inv));
			q1k_mul(w.way, model, in);
			q1k_mul(inv, in, in);
			q1k_seat_look(&s, in, &p, (uint64_t)p.at_ns);
			float deg, m;
			q1k_apart(s.in, seat, &deg, &m);
			worst_deg = fmaxf(worst_deg, deg), worst_m = fmaxf(worst_m, m);
			if (f == 299) {
				CHECK(q1k_seat_sure(&s));
				CHECK(deg < 0.4f && m < 0.003f);
			}
		}
		CHECK(worst_deg < 4 && worst_m < 0.03f);
		// another model: found within half a second
		float other[12];
		any_pose(other, 0.05f);
		struct q1_ctrl_pose p;
		hand_at(1, 0, &p);
		for (int f = 0; f < 15; f++)
			q1k_seat_look(&s, other, &p, 20000000000ull + (uint64_t)f * 33000000ull);
		CHECK(q1k_near(s.in, other, 0.1f, 1e-4f));
	}

	// whose laser: the right hand's, while the left one comes nearer to where it starts than the right one is, points at it, and passes by
	{
		int wrong = 0, none = 0, right = 0;
		for (int known = 0; known < 2; known++) { // (0: the layer has no pose of the right one)
			struct q1k_ray ray[2] = {{0}};
			const float tip[2][12] = {{1, 0, 0, 0.01f, 0, 0.8f, 0.6f, 0.02f, 0, -0.6f, 0.8f, -0.03f}, {1, 0, 0, 0, 0, 0.9f, 0.4359f, 0.05f, 0, -0.4359f, 0.9f, -0.14f}};
			for (int f = 0; f < 900; f++) {
				const float t = (float)f / 90, c = cosf(2 * t), s = sinf(2 * t), away = f < 200 ? 0.6f : 0.17f + 0.15f * sinf(3 * t);
				const float at[2][12] = {{c, 0, s, -away, 0, 1, 0, 0.05f, -s, 0, c, -0.14f}, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}};
				const struct q1_ctrl_pose p[2] = {{.valid = 1, .vel = {0.45f, 0, 0}, .ang = {0, 2, 0}}, {.valid = 1}};
				const uint64_t now = 1000000000ull + (uint64_t)f * 11111111ull;
				const bool have[2] = {true, known};
				for (int whose = f < 200 ? 0 : 1; whose < 2; whose++) { // (the left one has had its own, before)
					float d[12], in[2][12] = {{0}}, inv[12];
					q1k_mul(at[whose], tip[whose], d);
					for (int k = 0; k < 2; k++)
						if (have[k] && q1k_inv(at[k], inv))
							q1k_mul(inv, d, in[k]);
					const int is = q1k_beam_hand(ray, have, in, p, now);
					wrong += is >= 0 && is != whose;
					none += is < 0 && known && f >= 260;
					right += is == 1;
				}
			}
			CHECK(known ? right > 650 : right == 0);
			CHECK(wrong == 0);
		}
		CHECK(none == 0);
	}

	// the laser: a ray of 1.2 m that ends in the plane z = -1.5, the hand moved and turned by a little
	for (int k = 0; k < 500; k++) {
		const float lo[3] = {-0.5f, -0.5f, -1}, hi[3] = {0.5f, 0.5f, 0}, box[3] = {1, 1, 1};
		CHECK(q1k_is_beam(lo, hi) && !q1k_is_beam(lo, box));
		const float a = rnd(-0.3f, 0.3f), b = rnd(-0.3f, 0.3f);
		float beam[12] = {0.002f, 0, 0, rnd(-0.3f, 0.3f), 0, 0.002f, 0, rnd(-0.3f, 0.3f), 0, 0, 1, rnd(-0.6f, -0.2f)};
		beam[2] = a, beam[6] = b; // (-z of it: the ray, not of length one)
		const float dot[12] = {0.02f, 0, 0, 0.1f, 0, 0.02f, 0, 0.2f, 0, 0, k % 2 ? 0.02f : 0, -1.5f};
		float share = 0, at[3] = {0};
		CHECK(q1k_beam(beam, dot, &share, at));
		CHECK(fabsf(at[2] + 1.5f) < 1e-5f && fabsf(share - (1.5f + beam[11])) < 1e-5f);
		CHECK(fabsf(at[0] - (beam[3] - a * share)) < 1e-5f);
		beam[10] = -1; // (away from it)
		CHECK(!q1k_beam(beam, dot, &share, at));
		beam[10] = 0; // (along it)
		CHECK(!q1k_beam(beam, dot, &share, at));
	}

	// a laser through the face: as SteamVR recentres its room, one frame has the laser where it was in the old room, seen from the new one (#303). The numbers are a
	// recording's: the hand at rest, the room turned by `turn` and moved, the laser from the hand to a panel in front
	{
		const float eye[2][3] = {{-0.032f, 0, 0}, {0.032f, 0, 0}};
		const float held[12] = {0.0016f, 0, 0, 0.19f, 0, 0.0016f, 0, -0.28f, 0, 0, 0.99f, -0.41f}; // (points forward)
		CHECK(!q1k_in_face(held, eye));
		int through = 0, kept = 0;
		for (int turn = -180; turn < 180; turn += 5)
			for (int k = 0; k < 200; k++) {
				const float c = cosf((float)turn * 0.0174533f), s = sinf((float)turn * 0.0174533f);
				const float room[12] = {c, 0, s, rnd(-1, 1), 0, 1, 0, rnd(-0.1f, 0.5f), -s, 0, c, rnd(-1, 1)};
				float seen[12], least = INFINITY;
				q1k_mul(room, held, seen);
				for (int e = 0; e < 2; e++)
					for (int i = 0; i <= 400; i++) { // (along it, by hand)
						const float f = (float)i / 400, x = seen[3] - f * seen[2] - eye[e][0], y = seen[7] - f * seen[6] - eye[e][1], z = seen[11] - f * seen[10] - eye[e][2];
						least = fminf(least, sqrtf(x * x + y * y + z * z));
					}
				const bool in = q1k_in_face(seen, eye);
				CHECK(in == (least < Q1K_FACE_M) || fabsf(least - Q1K_FACE_M) < 1e-3f);
				through += in, kept += !in;
			}
		if (!(through > 50 && kept > 10000))
			printf("%d through, %d kept\n", through, kept), fails++;
		// wide as a wall, without a length, not a number
		const float wall[12] = {0.16f, 0, 0, 0.19f, 0, 0.16f, 0, -0.28f, 0, 0, 0.99f, -0.41f}, point[12] = {0.0016f, 0, 0, 0.19f, 0, 0.0016f, 0, -0.28f, 0, 0, 0, -0.41f};
		const float none[12] = {0.0016f, 0, 0, NAN, 0, 0.0016f, 0, -0.28f, 0, 0, 0.99f, -0.41f};
		CHECK(q1k_in_face(wall, eye) && !q1k_in_face(point, eye) && q1k_in_face(none, eye));
	}

	// which frames: a stream's once its pictures go by themselves, and those without a stream
	CHECK(q1k_may(false, false) && q1k_may(true, true) && !q1k_may(true, false));
	// over nothing, a stream that goes by itself, SteamVR's surroundings; not over a picture that is bound to its frame, nor when they are in the frame
	CHECK(q1k_over(true, -1, false, false) && q1k_over(true, 2, true, false) && q1k_over(true, 1, false, true) && !q1k_over(true, 2, false, false));
	CHECK(!q1k_over(false, -1, false, false) && !q1k_over(false, 2, true, false) && !q1k_over(false, 1, false, true));

	// giving way to the stream: a minute and a half of each scene as it was recorded
	{
		const float n = 104 * 90;
		unsigned late, own;
		// Steam's page: there is room, and late commits now and then: drawn at each vsync
		CHECK((float)played(PLAY(page_with), PLAY(page_without), 9.64f, &late, &own) > 0.99f * n);
		// the room view: none, and no more late commits than without them
		CHECK((float)played(PLAY(room_with), PLAY(room_without), 9.64f, &late, &own) < 0.02f * n);
		CHECK((float)late < 1.1f * (float)own + 20);
		// ... whose late commits come all the same where a longer vsync has the room (90 Hz): not the controllers' fault
		CHECK((float)played(PLAY(room_without), PLAY(room_without), 11.1f, &late, &own) > 0.8f * n);
		// late commits that the controllers do bring, with room enough by the figures: they give way, and are tried again now and then
		const unsigned some = played(PLAY(room_with), PLAY(page_without), 11.6f, &late, &own);
		CHECK((float)some < 0.35f * n && some > 0 && late < 45 * 95 / 10);
	}
	{ // a pause, then on again: the late commits of the pause are nobody's (they made it wait 32 s, 2026-12-25)
		struct q1k_give g = {0};
		uint64_t now = 1000000000000ull;
		for (int i = 0; i < 200; i++, now += 9640000)
			CHECK(!q1k_give_look(&g, 2.2f, 7, 9.64f, now));
		g.counted = false;
		for (int i = 0; i < 200; i++, now += 9640000)
			CHECK(!q1k_give_look(&g, 2.2f, 90, 9.64f, now));
	}
	{ // the room view closed: they are back within a few seconds
		struct q1k_give g = {0};
		uint64_t now = 1000000000000ull;
		int i = 0;
		for (; i < 104 * 10; i++, now += 9640000)
			q1k_give_look(&g, 0.7f, 0, 9.64f, now);
		CHECK(g.gives);
		for (i = 0; i < 104 * 10 && q1k_give_look(&g, 2.2f, 0, 9.64f, now); i++)
			now += 9640000;
		CHECK(i < 104 * 3 / 2);
	}

	// each slice of the depth is wholly nearer than the last, and in the range
	for (int way = -1; way <= 1; way += 2) {
		float z0, z1, w0 = way > 0 ? 1 : 0, w1 = w0;
		for (unsigned k = 0; k < Q1K_SLICES; k++) {
			q1k_slice(k, way, &z0, &z1);
			CHECK(z0 >= 0 && z1 <= 1 && z1 > z0 && (way > 0 ? z1 <= w0 : z0 >= w1));
			w0 = z0, w1 = z1;
		}
	}
	CHECK(q1k_slice_way(3) == 1 && q1k_slice_way(6) == -1 && q1k_slice_way(7) == 0 && q1k_slice_way(2) == 0);

	// drawn again: with the poses of the frame, exactly where vrcompositor had it
	for (int k = 0; k < 200; k++) {
		const float proj[16] = {1, 0, 0.1f, 0, 0, 1.1f, -0.05f, 0, 0, 0, 0, 0.1f, 0, 0, -1, 0};
		float way[12], head[12], hand[12], in[12], back[12], model[12], eye[12], view[12], seen[12], clip[16];
		any_pose(way, 1), any_pose(head, 1), any_pose(hand, 1), any_pose(in, 0.1f);
		const float off[3] = {0.03f, 0, 0};
		q1k_inv(way, back);
		q1k_mul(back, hand, model);
		q1k_mul(model, in, model);
		q1k_mul(back, head, eye);
		for (int r = 0; r < 3; r++)
			eye[4 * r + 3] += eye[4 * r] * off[0];
		q1k_inv(eye, view);
		CHECK(q1k_seen(head, off, hand, in, seen) && q1k_clip(proj, seen, clip));
		const float v[4] = {rnd(-0.1f, 0.1f), rnd(-0.1f, 0.1f), rnd(-0.1f, 0.1f), 1};
		float a[12], e[4] = {0, 0, 0, 1};
		q1k_mul(view, model, a);
		for (int r = 0; r < 3; r++)
			for (int c = 0; c < 4; c++)
				e[r] += a[4 * r + c] * v[c];
		for (int r = 0; r < 4; r++) {
			float want = 0, got = 0;
			for (int c = 0; c < 4; c++)
				want += proj[4 * r + c] * e[c], got += clip[4 * r + c] * v[c];
			CHECK(fabsf(want - got) < 1e-4f);
		}
	}
	printf(fails ? "%d checks failed\n" : "ok\n", fails);
	return fails != 0;
}
