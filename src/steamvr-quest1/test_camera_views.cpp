// The depth as each camera sees it (camera_views.h) on a small rendered scene: four plain cameras, a textured wall at 3 m, a
// card at 50 cm. What was wrong on the real cameras (2026-12-17): lone wrong matches in the mesh, cameras that took over from
// each other from one triangle to the next.
#include "stereo_dense.cpp"

#include "camera_views.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

static const double kF = 200, kCard = 0.5, kWall = 3; // pixels, metres
static double kHalf = 0.08; // the card's half width
static const double kPos[4][3] = {{-0.055, 0, 0}, {-0.055, 0.07, 0}, {0.055, 0, 0}, {0.055, 0.07, 0}}; // by id: bottom left, top left, ...
static uint32_t Hash(int x, int y) { uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16); }
static double Texture(double x, double y)
{
	const int ix = (int)floor(x), iy = (int)floor(y);
	const double fx = x - ix, fy = y - iy;
	auto v = [&](int a, int b) { return (Hash(ix + a, iy + b) & 255) / 255.0; };
	return (v(0, 0) * (1 - fx) + v(1, 0) * fx) * (1 - fy) + (v(0, 1) * (1 - fx) + v(1, 1) * fx) * fy;
}

static bool OnCard(int cam, double px, double py, double cardX, double margin = 0)
{
	const double X = kPos[cam][0] + (px - 319.5) / kF * kCard, Y = kPos[cam][1] - (py - 239.5) / kF * kCard;
	return fabs(X - cardX) < kHalf - margin && fabs(Y) < kHalf - margin;
}

static void Render(int cam, double cardX, std::vector<uint8_t> &img)
{
	img.assign(640 * 480, 0);
	for (int y = 0; y < 480; y++)
		for (int x = 0; x < 640; x++) {
			const bool card = OnCard(cam, x, y, cardX);
			const double z = card ? kCard : kWall, X = kPos[cam][0] + (x - 319.5) / kF * z, Y = kPos[cam][1] - (y - 239.5) / kF * z;
			img[y * 640 + x] = (uint8_t)(card ? 120 + 120 * Texture(X * 120, Y * 120 + 500) : 40 + 90 * Texture(X * 22, Y * 22));
		}
}

struct Setup
{
	StereoDenseRig rig;
	CameraViews views;
	std::vector<float> grid;
	Setup()
	{
		CameraViews::Camera cam[4];
		for (int c = 0; c < 4; c++) {
			memcpy(cam[c].pos, kPos[c], sizeof(cam[c].pos));
			cam[c].project = [c](const double p[3], double &px, double &py) {
				if (p[2] > -0.01)
					return false;
				px = 319.5 + kF * (p[0] - kPos[c][0]) / -p[2], py = 239.5 - kF * (p[1] - kPos[c][1]) / -p[2];
				return px >= 0 && py >= 0 && px < 640 && py < 480;
			};
			cam[c].ray = [](double px, double py, double d[3]) {
				const double u = (px - 320) / kF, v = -(py - 240) / kF, n = sqrt(1 + u * u + v * v);
				return d[0] = u / n, d[1] = v / n, d[2] = -1 / n, true;
			};
		}
		const double view[3] = {0, 0, -1};
		CHECK("the rig is usable", rig.Configure(StereoDenseRig::Params(), cam[0].project, cam[2].project, kPos[0], kPos[2], view, 640, 480));
		const StereoDense::Params p;
		StereoDense dirs;
		dirs.Configure(p);
		for (int i = 0; i < p.cols * p.rows; i++) // the grid knows the wall only
			grid.push_back(dirs.Direction(i)[2] < -0.2 ? (float)(kWall / -dirs.Direction(i)[2]) : 10);
		views.Configure(cam, rig, 0, 2, 1, 3, p);
	}
	void Frame(double cardX)
	{
		std::vector<uint8_t> a, b;
		Render(0, cardX, a), Render(2, cardX, b);
		rig.Compute(a.data(), b.data(), 640);
		std::vector<uint8_t> c, d;
		Render(1, cardX, c), Render(3, cardX, d);
		const uint8_t *img[4] = {a.data(), c.data(), b.data(), d.data()};
		views.Update(rig, img, grid.data(), nullptr, nullptr, true, false);
	}
	// the share of a camera's vertices on the card (or well off it) that are at the right distance (12 %)
	double Right(int cam, double cardX, bool card)
	{
		int n = 0, ok = 0;
		for (int i = 0; i < CameraViews::kVerts; i++) {
			const double px = i % CameraViews::kCols * 8, py = i / CameraViews::kCols * 8, u = (px - 320) / kF, v = (py - 240) / kF;
			if (fabs(u) > 0.9 || fabs(v) > 0.7 || (card ? !OnCard(cam, px, py, cardX, 0.02) : OnCard(cam, px, py, cardX, -0.08)))
				continue;
			const double inv = 1 / ((card ? kCard : kWall) * sqrt(1 + u * u + v * v));
			n++, ok += fabs(views.Vertices(cam)[i] / Q1CAM_VIEW_SCALE - inv) < 0.12 * inv;
		}
		printf("  camera %d, %s: %d of %d vertices right\n", cam, card ? "the card" : "the wall", ok, n);
		return n ? (double)ok / n : 0;
	}
};

int main()
{
	Setup s;
	for (int i = 0; i < 4; i++)
		s.Frame(9);
	CHECK("the wall, in all four", s.Right(0, 9, false) > 0.97 && s.Right(1, 9, false) > 0.97 && s.Right(2, 9, false) > 0.97 && s.Right(3, 9, false) > 0.97);
	s.Frame(0);
	CHECK("what one picture alone has is not believed yet", s.Right(0, 0, true) < 0.1);
	s.Frame(0);
	CHECK("a card that stays is there in the second picture, in the pair that measures it", s.Right(0, 0, true) > 0.9 && s.Right(2, 0, true) > 0.9);
	CHECK("and in the top cameras", s.Right(1, 0, true) > 0.9 && s.Right(3, 0, true) > 0.9);
	CHECK("the wall keeps its place", s.Right(0, 0, false) > 0.95 && s.Right(1, 0, false) > 0.95);
	s.Frame(0.06), s.Frame(0.12); // 1.8 m/s
	CHECK("a moving one is believed as it goes", s.Right(0, 0.12, true) > 0.85);
	for (int i = 0; i < 5; i++)
		s.Frame(0.12);
	for (int i = 0; i < 6; i++)
		s.Frame(9);
	CHECK("the card leaves: no ghost", s.Right(0, 9, false) > 0.97 && s.Right(1, 9, false) > 0.97);
	// the card gone, the wall that it hid is measured in the very next picture: not one more picture at the card's distance, though it
	// was not there to be seen in the picture before (2026-12-23). A wide one: near its outline the wall was seen before
	kHalf = 0.16;
	for (int i = 0; i < 4; i++)
		s.Frame(0);
	s.Frame(9);
	int back = 0, was = 0;
	for (int i = 0; i < CameraViews::kVerts; i++)
		if (OnCard(0, i % CameraViews::kCols * 8, i / CameraViews::kCols * 8, 0, 0.08))
			was++, back += s.views.Vertices(0)[i] < Q1CAM_VIEW_SCALE; // over a metre
	printf("  where the card was: %d of %d vertices let go of it\n", back, was);
	CHECK("what it hid is back at once", back > was * 8 / 10);
	return failed ? 1 : 0;
}
