// camera_surface.h: a near thing lies whole on its own distance, however wrong the depth's outline of it is; nothing is torn; and the
// cameras share one surface.
#include "camera_surface.h"

#include <math.h>
#include <stdio.h>

#include <vector>

static int bad = 0;
static void Check(bool ok, const char *what) { printf("%s: %s\n", ok ? "ok" : "FAILED", what), bad += !ok; }

static const int W = HeadSurface::kCols, H = HeadSurface::kRows, N = W * H;
static float dirs[4][N][3];
static const float pos[4][3] = {{-0.06f, -0.04f, -0.07f}, {-0.07f, 0.03f, -0.07f}, {0.06f, -0.04f, -0.07f}, {0.07f, 0.03f, -0.07f}};

// camera c's vertex (x, y) looks that many vertices (1.15 degrees each) beside straight ahead, equidistant
static void Dir(int x, int y, float d[3])
{
	const float u = (x - W / 2) * 0.02f, v = (H / 2 - y) * 0.02f, th = sqrtf(u * u + v * v), s = th > 1e-6f ? sinf(th) / th : 1;
	d[0] = u * s, d[1] = v * s, d[2] = -cosf(th);
}

// the inverse distance from camera c along its vertex i to a wall z metres ahead, with a square "hand" of side `hand` metres at
// `at` metres in front of the head (0: none)
static uint16_t Cast(int c, int i, float z, float hand, float at)
{
	const float *d = dirs[c][i];
	float r = (-z - pos[c][2]) / d[2];
	if (hand > 0) {
		const float s = (-at - pos[c][2]) / d[2], x = pos[c][0] + d[0] * s, y = pos[c][1] + d[1] * s;
		if (fabsf(x) < hand / 2 && fabsf(y) < hand / 2)
			r = s;
	}
	return (uint16_t)(Q1CAM_VIEW_SCALE / r);
}

int main()
{
	for (int c = 0; c < 4; c++)
		for (int i = 0; i < N; i++)
			Dir(i % W, i / W, dirs[c][i]);
	const float(*const d[4])[3] = {dirs[0], dirs[1], dirs[2], dirs[3]};
	std::vector<uint16_t> v[4];
	const uint16_t *in[4];
	auto scene = [&](float hand, float at, bool rough, bool all) {
		for (int c = 0; c < 4; c++) {
			v[c].resize(N);
			for (int i = 0; i < N; i++)
				v[c][i] = Cast(c, i, 1.5f, hand, at);
			in[c] = (all || c == 0) ? v[c].data() : nullptr;
		}
		if (rough) // camera 0's outline of the hand wrong by a vertex at random, and two wrong matches on the wall
			for (int i = 0; i < N; i++) {
				const int x = i % W, y = i / W;
				const bool on = v[0][i] > 3 * Q1CAM_VIEW_SCALE / 1.5f;
				int edge = 0;
				for (int k : {i - 1, i + 1, i - W, i + W})
					edge += k >= 0 && k < N && (v[0][k] > 3 * Q1CAM_VIEW_SCALE / 1.5f) != on;
				if (on && edge && (x * 7 + y * 13) % 3 == 0)
					v[0][i] = Cast(0, i, 1.5f, 0, 0);
				if ((x == 10 || x == 11) && y == 50)
					v[0][i] = 60000;
			}
	};
	auto inv = [](const uint16_t *o, int i) { return o[i] / Q1CAM_VIEW_SCALE; };

	HeadSurface s;
	s.Configure(d, pos);
	scene(0, 0, false, true);
	s.Build(in, nullptr);
	float worst = 0;
	int where = 0;
	for (int c = 0; c < 4; c++)
		for (int i = 0; i < N; i++) {
			const float e = fabsf(inv(s.Vertices(c), i) - inv(v[c].data(), i)) / inv(v[c].data(), i);
			if (e > worst)
				worst = e, where = c * N + i;
		}
	printf("  a wall: at most %.1f %% off (camera %d, vertex %d %d: %.3f for %.3f)\n", worst * 100, where / N, where % N % W, where % N / W,
	       inv(s.Vertices(where / N), where % N), inv(v[where / N].data(), where % N));
	Check(worst < 0.08f, "a wall stays where it is, for every camera, to the corners of their pictures");

	// a hand 16 cm wide, 40 cm away; only camera 0 measures it, with a rough outline
	scene(0.16f, 0.4f, true, false);
	s.Reset(), s.Build(in, nullptr);
	int on = 0, whole = 0, near = 0, two = 0;
	float step = 0;
	for (int i = 0; i < N; i++) {
		const float a = inv(s.Vertices(0), i), want = Cast(0, i, 1.5f, 0.16f, 0.4f) / Q1CAM_VIEW_SCALE;
		if (Cast(0, i, 1.5f, 0.12f, 0.4f) > 3 * Q1CAM_VIEW_SCALE / 1.5f) // well inside the hand
			on++, whole += fabsf(a - want) < 0.15f * want;
		if (i % W + 1 < W)
			step = std::max(step, fabsf(a - inv(s.Vertices(0), i + 1)));
		// camera 2 sees the hand where camera 0 does not measure for it: it must take the hand's distance from the shared surface
		if (Cast(2, i, 1.5f, 0.12f, 0.4f) > 3 * Q1CAM_VIEW_SCALE / 1.5f)
			two++, near += inv(s.Vertices(2), i) > 1.5f;
	}
	printf("  the hand: %d of %d vertices at its distance; camera 2: %d of %d near; the steepest step %.2f / m\n", whole, on, near, two, step);
	Check(whole == on, "a hand lies whole at its distance");
	Check(near == two, "the other cameras see it there too");
	Check(step < (1 / 0.33f - 1 / 1.43f) / 2, "no tear, no jump");
	Check(inv(s.Vertices(0), 50 * W + 10) < 1, "a wrong match is no thing");

	// a finger, one vertex wide and 8 long, on that hand: as thin as a wrong match, and not dropped as one (2026-12-23)
	scene(0.16f, 0.4f, false, true);
	int top = 0;
	for (int y = H - 1; y >= 0; y--)
		if (v[0][y * W + W / 2] > 3 * Q1CAM_VIEW_SCALE / 1.5f)
			top = y;
	for (int y = top - 8; y < top; y++)
		v[0][y * W + W / 2] = v[0][top * W + W / 2];
	s.Reset(), s.Build(in, nullptr);
	printf("  a finger's tip: %.2f / m, its hand %.2f\n", inv(s.Vertices(0), (top - 7) * W + W / 2), inv(s.Vertices(0), (top + 2) * W + W / 2));
	Check(inv(s.Vertices(0), (top - 7) * W + W / 2) > 2.5f, "a finger is on its hand's distance to its tip");

	// a box a metre away, half a metre in front of the wall: the wall is where it is two or three cells beside it. Until 2026-12-23 what
	// is near was made 5 cells wider and smoothed over 4 each way, however near it was: 16 degrees of the room bent beside anything
	scene(0.4f, 1.0f, false, true);
	s.Reset(), s.Build(in, nullptr);
	int beside = 0;
	for (int x = W / 2; x < W && !beside; x++)
		if (v[0][(H / 2) * W + x] < 0.85f * Q1CAM_VIEW_SCALE)
			beside = x;
	const float wall = inv(s.Vertices(0), (H / 2) * W + beside + 4), wants = inv(v[0].data(), (H / 2) * W + beside + 4);
	printf("  the wall 4 vertices beside a box: %.3f / m for %.3f\n", wall, wants);
	Check(wall < 1.05f * wants, "the wall beside something at a metre stays in its place");

	// the hand leaves: it goes a bit slower than it came, so that a moving hand keeps its distance
	scene(0.16f, 0.4f, false, true);
	s.Reset(), s.Build(in, nullptr);
	scene(0, 0, false, true);
	s.Build(in, nullptr);
	const int mid = (H / 2) * W + W / 2;
	const float left = inv(s.Vertices(0), mid);
	for (int k = 0; k < 2; k++)
		s.Build(in, nullptr);
	const float soon = inv(s.Vertices(0), mid);
	for (int k = 0; k < 30; k++)
		s.Build(in, nullptr);
	printf("  the hand gone: %.2f / m, then %.2f two pictures later, then %.2f\n", left, soon, inv(s.Vertices(0), mid));
	Check(left > 1.3f && soon < 1.05f && inv(s.Vertices(0), mid) < 0.75f, "it does not go at once, but in three pictures it is gone");

	// the head turns by 30 degrees with the room still: the surface turns with it, the room stays where it is
	scene(0.16f, 0.4f, false, true);
	s.Reset(), s.Build(in, nullptr);
	const float a = 30 * 3.14159265f / 180, turn[9] = {cosf(a), 0, sinf(a), 0, 1, 0, -sinf(a), 0, cosf(a)};
	float e[3] = {0, 0, -1}; // straight ahead now was 30 degrees to the side before: the hand is no longer there
	Check(s.At(e) > 2, "before the turn the hand is straight ahead");
	std::vector<uint16_t> bare[4];
	for (int c = 0; c < 4; c++) { // the room as the turned head sees it: the hand off to the side, out of every camera
		bare[c].resize(N);
		for (int i = 0; i < N; i++)
			bare[c][i] = Cast(c, i, 1.5f, 0, 0);
		in[c] = bare[c].data();
	}
	s.Build(in, turn);
	Check(s.At(e) < 1.2f, "after it the hand's distance is not dragged along");
	return bad != 0;
}
