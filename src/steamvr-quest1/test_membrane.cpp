// membrane.h: what the passthrough's depth takes where nothing is measured.
#include "membrane.h"

#include <math.h>
#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

static const int W = 64, H = 48;
static std::vector<float> gray(W * H);
static bool Hand(int x, int y) { return x >= 28 && x < 36 && y >= 16; }

int main()
{
	Membrane m;
	m.Configure(W, H);
	// a hand at 45 cm in front of a bare wall at 2.5 m; measured: the hand, a cell too wide, and nothing of the wall, which is
	// taken to be at 2.5 m until something says otherwise
	auto solve = [&](bool picture, bool wallSeen, bool rough = false) {
		for (int i = 0; i < W * H; i++)
			gray[i] = picture && Hand(i % W, i / W) ? (rough ? 0.2f + 0.1f * (i * 7 % 5) : 0.4f) : 0.65f;
		m.Links(gray.data(), 0.03f, 0.001f);
		for (int i = 0; i < W * H; i++) {
			const int x = i % W, y = i / W;
			const bool near = Hand(x, y) || Hand(x + 1, y) || Hand(x - 1, y) || Hand(x, y + 1), wall = wallSeen && x < 4;
			const float in = m.Inside(i), w = near || wall ? 0.05f + 100 * in * in * in * in : 0.04f;
			m.Weight()[i] = w, m.Value()[i] = w * (near ? 2.2f : wall ? 0.3f : 0.4f);
		}
		return m.Solve(6);
	};
	const float *x = solve(true, false);
	CHECK("the hand keeps its distance, to its edge", fabsf(x[30 * W + 32] - 2.2f) < 0.05f && fabsf(x[30 * W + 28] - 2.2f) < 0.3f && fabsf(x[17 * W + 32] - 2.2f) < 0.3f);
	CHECK("the wall beside it does not come along", x[30 * W + 24] < 0.7f && x[30 * W + 39] < 0.7f);
	CHECK("nor the wall over it", x[12 * W + 32] < 0.7f);
	printf("  beside %.2f %.2f, over %.2f\n", x[30 * W + 24], x[30 * W + 39], x[12 * W + 32]);
	x = solve(true, false, true);
	CHECK("a hand with lines all over it keeps its distance too", fabsf(x[30 * W + 32] - 2.2f) < 0.1f && fabsf(x[24 * W + 30] - 2.2f) < 0.1f);
	x = solve(true, true);
	printf("  wall %.2f %.2f\n", x[24 * W + 6], x[24 * W + 10]);
	CHECK("what is measured of the wall holds for the rest of it", x[24 * W + 6] < 0.37f && x[24 * W + 10] < 0.42f);
	x = solve(false, false);
	CHECK("where the picture has no line, the distance changes little by little", x[30 * W + 24] > 0.8f && x[30 * W + 24] < 2.2f);
	m.Links(gray.data(), 0.03f, 0.001f);
	CHECK("inside: 1 away from any line", m.Inside(10 * W + 10) > 0.99f);
	return failed ? 1 : 0;
}
