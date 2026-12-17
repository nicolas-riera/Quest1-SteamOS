// The depth grid (stereo_dense.h) on a small rendered scene: two plain cameras 11 cm apart, a textured wall at 3 m, a card
// at 50 cm in front of it. What the user saw wrong (2026-12-17): a moving hand's depth came late, and the room bent
// around it.
#include "stereo_dense.cpp"

#include <stdio.h>
#include <stdlib.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

static const double kF = 200, kCard = 0.5, kWall = 3, kHalf = 0.06; // pixels, metres
static uint32_t Hash(int x, int y) { uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return h ^ (h >> 16); }
static double Texture(double x, double y) // value noise
{
	const int ix = (int)floor(x), iy = (int)floor(y);
	const double fx = x - ix, fy = y - iy;
	auto v = [&](int a, int b) { return (Hash(ix + a, iy + b) & 255) / 255.0; };
	return (v(0, 0) * (1 - fx) + v(1, 0) * fx) * (1 - fy) + (v(0, 1) * (1 - fx) + v(1, 1) * fx) * fy;
}

// the card's centre is at cardX (off the picture: no card); a camera at (camX, 0, 0) looking along -z
static void Render(double camX, double cardX, std::vector<uint8_t> &img)
{
	img.assign(640 * 480, 0);
	for (int y = 0; y < 480; y++)
		for (int x = 0; x < 640; x++) {
			const double u = (x - 319.5) / kF, v = -(y - 239.5) / kF;
			double X = camX + u * kCard, Y = v * kCard, g;
			if (fabs(X - cardX) < kHalf && fabs(Y) < kHalf)
				g = 120 + 120 * Texture(X * 120, Y * 120 + 500);
			else
				X = camX + u * kWall, Y = v * kWall, g = 40 + 90 * Texture(X * 22, Y * 22);
			img[y * 640 + x] = (uint8_t)g;
		}
}

struct Room
{
	StereoDenseRig rig;
	StereoDense grid;
	Room()
	{
		auto cam = [](double cx) {
			return [cx](const double p[3], double &px, double &py) {
				if (p[2] > -0.01)
					return false;
				px = 319.5 + kF * (p[0] - cx) / -p[2], py = 239.5 - kF * p[1] / -p[2];
				return px >= 0 && py >= 0 && px < 640 && py < 480;
			};
		};
		const double l[3] = {-0.055, 0, 0}, r[3] = {0.055, 0, 0}, view[3] = {0, 0, -1};
		CHECK("the rig is usable", rig.Configure(StereoDenseRig::Params(), cam(l[0]), cam(r[0]), l, r, view, 640, 480));
		grid.Configure(StereoDense::Params());
		grid.AddRig(&rig);
	}
	void Frame(double cardX)
	{
		static const double pose[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
		std::vector<uint8_t> a, b;
		Render(-0.055, cardX, a), Render(0.055, cardX, b);
		rig.Compute(a.data(), b.data(), 640);
		grid.SetPose(pose);
		grid.Update(1 / 15.0);
	}
	// share of the cells in an azimuth range (degrees, elevation within +-4) whose depth is within 12 % of the truth
	double Right(double azFrom, double azTo, double plane)
	{
		int n = 0, ok = 0;
		for (int i = 0; i < grid.Cols() * grid.Rows(); i++) {
			const double *d = grid.Direction(i), az = atan2(d[0], -d[2]) * 180 / M_PI, el = asin(d[1]) * 180 / M_PI;
			if (az < azFrom || az > azTo || fabs(el) > 4)
				continue;
			const double truth = plane / -d[2];
			n++, ok += fabs(grid.Depth(i) - truth) < 0.12 * truth;
		}
		printf("  azimuth %.0f to %.0f at %.1f m: %d of %d cells right\n", azFrom, azTo, plane, ok, n);
		return n ? (double)ok / n : 0;
	}
};

int main()
{
	Room room;
	for (int i = 0; i < 6; i++)
		room.Frame(9);
	CHECK("the wall", room.Right(-40, 40, kWall) > 0.95);
	room.Frame(0); // the card spans -6.8 to 6.8 degrees
	CHECK("a hand comes in: its depth is right in the first update", room.Right(-5, 5, kCard) > 0.85);
	CHECK("the room beside it keeps its place, what one camera cannot see included",
	      room.Right(9, 30, kWall) > 0.9 && room.Right(-30, -9, kWall) > 0.9);
	room.Frame(0.2); // 21.8 degrees to the right: 0.2 m in one update
	CHECK("it moves: right at the new place at once", room.Right(17, 26, kCard) > 0.85);
	CHECK("and the wall is back where it was", room.Right(-30, 5, kWall) > 0.9);
	room.Frame(9), room.Frame(9);
	CHECK("it leaves: no ghost", room.Right(-40, 40, kWall) > 0.95);
	{ // each camera sees something else (a desk under the headset, nearer than the disparities reach, with the sensors' noise):
		// nothing there is a measurement (2026-12-17: a tenth of it was, in lone pieces at any distance)
		std::vector<uint8_t> a, b;
		Render(0, 9, a), Render(0, 9, b);
		for (int y = 0; y < 480; y++)
			for (int x = 0; x < 640; x++)
				a[y * 640 + x] = (uint8_t)(60 + 80 * Texture(x * 0.12, y * 0.12 + 900)), b[y * 640 + x] = (uint8_t)(60 + 80 * Texture(x * 0.12 + 700, y * 0.12));
		room.rig.Compute(a.data(), b.data(), 640);
		const StereoDenseRig::Stats &st = room.rig.LastStats();
		printf("  unrelated pictures: %d of %d pixels\n", st.matched, st.pixels);
		CHECK("two pictures of different things give no depth", st.matched < st.pixels / 50);
	}
	{ // past the ends of the range: whatever looks a bit alike was taken there, 20 cm in front of a wall or at 90 m (2026-12-17)
		auto plane = [&](double top, double bottom) { // as far as that at the picture's top and bottom
			std::vector<uint8_t> img[2];
			for (int k = 0; k < 2; k++) {
				img[k].resize(640 * 480);
				for (int i = 0; i < 640 * 480; i++) {
					const double z = top + (bottom - top) * (i / 640) / 479;
					img[k][i] = (uint8_t)(60 + 150 * Texture(((k ? 0.055 : -0.055) * kF / z + i % 640) * 0.1 + 500, i / 640 * 0.1));
				}
			}
			room.rig.Compute(img[0].data(), img[1].data(), 640);
			printf("  a wall at %.2f to %.2f m: %d of %d pixels\n", top, bottom, room.rig.LastStats().matched, room.rig.LastStats().pixels);
			return (double)room.rig.LastStats().matched / room.rig.LastStats().pixels;
		};
		CHECK("a wall at 30 cm is measured", plane(0.3, 0.3) > 0.5);
		CHECK("one at 19 cm by itself is not believed", plane(0.19, 0.19) < 0.02);
		CHECK("nor one at 40 m", plane(40, 40) < 0.02);
		CHECK("what comes from 40 cm to 15, as a forearm does, is measured", plane(0.4, 0.15) > 0.5);
		int low = 0;
		for (int x = 0; x < room.rig.Width(); x++) // a row where it is 20 cm away
			low += room.rig.Disparity()[(int)(room.rig.Height() * 0.72) * room.rig.Width() + x] > 0;
		printf("  its row at 20 cm: %d of %d pixels\n", low, room.rig.Width());
		CHECK("down to there", low > room.rig.Width() / 4);
	}
	{ // a hand that does not match, in front of a wall that does on both its sides: not the wall's distance (2026-12-17); a bare part of
	  // the wall itself is
		auto hints = [&](int light) {
			std::vector<uint8_t> img[2];
			for (int k = 0; k < 2; k++) {
				img[k].resize(640 * 480);
				srand(7 + k);
				for (int i = 0; i < 640 * 480; i++) {
					const int x = i % 640;
					img[k][i] = (uint8_t)(60 + 60 * Texture(((k ? 0.055 : -0.055) * kF / 2 + x) * 0.1 + 500, i / 640 * 0.1));
					if (x > 300 && x < 350) // in each picture its own
						img[k][i] = (uint8_t)(light + rand() % 9);
				}
			}
			room.rig.Compute(img[0].data(), img[1].data(), 640);
			const int W = room.rig.Width(), H = room.rig.Height();
			int n = 0, all = 0;
			for (int y = H / 4; y < H * 3 / 4; y++)
				for (int x = 0; x < W; x++)
					if (abs(room.rig.RectifiedLeft()[y * W + x] - light - 4) < 8 && abs(x - W / 2) < 8)
						all++, n += room.rig.HintLeft()[y * W + x] > 0 || room.rig.Disparity()[y * W + x] > 0;
			printf("  something of gray %d between two pieces of wall: %d of %d pixels have the wall's distance\n", light, n, all);
			return all ? (double)n / all : -1;
		};
		CHECK("what looks like the wall gets its distance", hints(90) > 0.6);
		const double hand = hints(200);
		CHECK("a hand does not", hand >= 0 && hand < 0.2);
	}
	{ // a bare wall: nothing but each sensor's own noise, which is the same from one picture to the next for a part
		int most = 0;
		for (int seed = 0; seed < 8; seed++) {
			std::vector<uint8_t> img[2];
			for (int k = 0; k < 2; k++) {
				img[k].resize(640 * 480);
				for (int i = 0; i < 640 * 480; i++)
					img[k][i] = (uint8_t)(100 + 6 * Texture((i % 640 + k * 777 + seed * 5000) * 0.35, i / 640 * 0.35 + k * 333));
			}
			room.rig.Compute(img[0].data(), img[1].data(), 640);
			most = std::max(most, room.rig.LastStats().matched);
		}
		printf("  a bare wall: at most %d of %d pixels\n", most, room.rig.LastStats().pixels);
		CHECK("noise is no measurement", most == 0);
	}
	return failed ? 1 : 0;
}
