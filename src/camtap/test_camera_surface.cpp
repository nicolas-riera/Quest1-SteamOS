// camera_surface.h: a near thing lies whole on its own distance, however wrong the depth's outline of it is, and nothing is torn.
#include "camera_surface.h"

#include <math.h>
#include <stdio.h>

#include <vector>

static int bad = 0;
static void Check(bool ok, const char *what) { printf("%s: %s\n", ok ? "ok" : "FAILED", what), bad += !ok; }

int main()
{
	const int W = CameraSurface::kCols, H = CameraSurface::kRows;
	const uint16_t wall = 3000, hand = 24000;
	std::vector<uint16_t> z(W * H, wall);
	auto at = [&](const uint16_t *v, int x, int y) { return v[y * W + x]; };

	CameraSurface s;
	const uint16_t *o = s.Build(z.data());
	bool flat = true;
	for (int i = 0; i < W * H; i++)
		flat = flat && o[i] == wall;
	Check(flat, "a wall stays as it is, to the picture's edges");

	// a hand of 12 x 12 vertices, its outline wrong by a vertex at random
	const int x0 = 30, y0 = 20, n = 12;
	for (int y = y0; y < y0 + n; y++)
		for (int x = x0; x < x0 + n; x++) {
			const bool edge = x == x0 || y == y0 || x == x0 + n - 1 || y == y0 + n - 1;
			if (!edge || (x * 7 + y * 13) % 3)
				z[y * W + x] = hand;
		}
	z[50 * W + 10] = 60000, z[50 * W + 11] = 60000; // and two wrong matches on the wall
	s.Reset(), o = s.Build(z.data());
	bool whole = true;
	for (int y = y0; y < y0 + n; y++)
		for (int x = x0; x < x0 + n; x++)
			whole = whole && at(o, x, y) == hand;
	Check(whole, "a hand has one distance, to its edge");
	Check(at(o, 10, 50) == wall && at(o, 12, 52) == wall, "a wrong match is no thing");
	Check(at(o, x0 - 14, y0 + 5) == wall && at(o, x0 + n + 13, y0 + 5) == wall, "away from it the wall is where it was");
	int step = 0;
	for (int y = 0; y < H; y++)
		for (int x = 0; x + 1 < W; x++)
			step = std::max(step, abs(at(o, x, y) - at(o, x + 1, y)));
	printf("  the steepest step: %d of %d\n", step, hand - wall);
	Check(step < (hand - wall) / 3, "no tear, no jump");

	// the hand leaves: its distance goes slower than it came, so that a moving hand is not seen at the wall's
	std::vector<uint16_t> bare(W * H, wall);
	o = s.Build(bare.data());
	const int left = at(o, x0 + 5, y0 + 5) - wall;
	CameraSurface t;
	t.Build(bare.data()), o = t.Build(z.data());
	const int come = at(o, x0 + 5, y0 + 5) - wall;
	Check(left > (hand - wall) * 0.7 && come > (hand - wall) * 0.6, "it comes at once and goes slowly");
	for (int i = 0; i < 30; i++)
		o = s.Build(bare.data());
	Check(abs(at(o, x0 + 5, y0 + 5) - wall) < 20, "and it does go");
	return bad != 0;
}
