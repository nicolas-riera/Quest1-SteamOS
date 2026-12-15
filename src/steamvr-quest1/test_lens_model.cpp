// test_lens_model.cpp: unit test of quest1_lens_model.h, the lens model of the driver's direct scanout
// (ComputeDistortion) and its inverse (ComputeInverseDistortion). Standard C++11 only, no SDK, no headset:
//   c++ -std=c++11 -O2 -o test_lens_model test_lens_model.cpp && ./test_lens_model
//   cl /EHsc /O2 test_lens_model.cpp && test_lens_model.exe          (MSVC)
// Exits 0 when every check passes. It checks properties, not exact counts, so it holds across compilers and
// architectures (x86_64 or arm64, with or without FMA contraction).
#include "quest1_lens_model.h"

#include <cstdio>

static int failures = 0;
#define CHECK(cond, ...)                                                                                               \
	do {                                                                                                           \
		if (!(cond)) {                                                                                         \
			if (++failures <= 20) {                                                                        \
				std::printf("FAIL %s:%d: ", __FILE__, __LINE__);                                       \
				std::printf(__VA_ARGS__);                                                              \
				std::printf("\n");                                                                     \
			}                                                                                              \
		}                                                                                                      \
	} while (0)

static const float kDeg = 3.14159265358979f / 180.0f;

static q1lens::Tangents Fov(int eye, int flip)
{
	// a Quest 1-like field of view (deg): wider on the nose side's opposite, 47 up / 53 down as the lens centre's
	// height; flip 16 swaps up and down like the driver's VFov
	float l = eye == 0 ? -52.0f : -43.0f, r = eye == 0 ? 43.0f : 52.0f, u = 47.0f, d = -53.0f;
	if (flip & 16) {
		float up = u;
		u = -d;
		d = -up;
	}
	q1lens::Tangents t = {std::tan(l * kDeg), std::tan(r * kDeg), std::tan(u * kDeg), std::tan(d * kDeg)};
	return t;
}

static void TestCatmullRom()
{
	// the knots: 1 at the centre, Meta's 2.3 at rsq = 1, and increasing in between
	CHECK(std::fabs(q1lens::CatmullRom10(0.0f) - 1.0f) < 1e-6f, "K(0) = %f", q1lens::CatmullRom10(0.0f));
	CHECK(std::fabs(q1lens::CatmullRom10(1.0f) - 2.3f) < 1e-5f, "K(1) = %f", q1lens::CatmullRom10(1.0f));
	CHECK(std::fabs(q1lens::CatmullRom10(0.5f) - 1.2754f) < 1e-5f, "K(0.5) = %f", q1lens::CatmullRom10(0.5f));
	float prev = q1lens::CatmullRom10(0.0f);
	for (int i = 1; i <= 1200; i++) {
		float k = q1lens::CatmullRom10(i / 1000.0f);
		CHECK(k > prev, "not increasing at rsq %f", i / 1000.0f);
		prev = k;
	}
}

static void TestInverse(int flip, const float shift[2])
{
	const int N = 41;
	for (int eye = 0; eye < 2; eye++) {
		const q1lens::Tangents t = Fov(eye, flip);
		for (int ch = 0; ch < 3; ch++) {
			auto fwd = [&](float x, float y, float out[2]) {
				float o[3][2];
				q1lens::Distort(eye, flip, shift, t, x, y, o);
				out[0] = o[ch][0];
				out[1] = o[ch][1];
			};
			int inside = 0;
			// every viewport point whose image falls in the texture comes back from its image
			for (int j = 0; j < N; j++)
				for (int i = 0; i < N; i++) {
					const float x = i / float(N - 1), y = j / float(N - 1);
					float img[2], back[2] = {-9.0f, -9.0f};
					fwd(x, y, img);
					CHECK(std::fabs(img[0]) < 100.0f && std::fabs(img[1]) < 100.0f, "forward not finite");
					if (img[0] < 0.0f || img[0] > 1.0f || img[1] < 0.0f || img[1] > 1.0f)
						continue;
					inside++;
					const bool ok = q1lens::Invert(fwd, img[0], img[1], back);
					CHECK(ok, "flip %d eye %d ch %d: no inverse for (%f, %f) -> (%f, %f)", flip, eye, ch, x, y,
					      img[0], img[1]);
					if (ok)
						CHECK(std::fabs(back[0] - x) < 2e-4f && std::fabs(back[1] - y) < 2e-4f,
						      "flip %d eye %d ch %d: (%f, %f) came back as (%f, %f)", flip, eye, ch, x, y, back[0],
						      back[1]);
				}
			CHECK(inside > N * N / 4, "flip %d eye %d ch %d: only %d points inside", flip, eye, ch, inside);
			// any texture point, also outside: when an inverse is returned, the model maps it back to the point (Invert
			// stops within 2e-5; the margin covers recomputing the model under other float contraction)
			for (int j = -4; j <= N + 4; j++)
				for (int i = -4; i <= N + 4; i++) {
					const float u = i / float(N - 1), v = j / float(N - 1);
					float back[2], img[2];
					if (!q1lens::Invert(fwd, u, v, back))
						continue;
					fwd(back[0], back[1], img);
					CHECK(std::fabs(img[0] - u) < 5e-5f && std::fabs(img[1] - v) < 5e-5f,
					      "flip %d eye %d ch %d: inverse of (%f, %f) maps to (%f, %f)", flip, eye, ch, u, v, img[0],
					      img[1]);
				}
		}
	}
}

static void TestFlips()
{
	// bit 1 mirrors v going in and bit 2 coming out: together, the image of (u, 1 - v) is the image of (u, v)
	// mirrored in v; bit 8 does the same for u, in and out
	const float shift[2] = {0.0f, 0.0f};
	const q1lens::Tangents t = Fov(0, 0);
	float a[3][2], b[3][2], c8[3][2];
	q1lens::Distort(0, 0, shift, t, 0.3f, 0.6f, a);
	q1lens::Distort(0, 1 | 2, shift, t, 0.3f, 0.4f, b);
	q1lens::Distort(0, 8, shift, t, 0.7f, 0.6f, c8);
	for (int c = 0; c < 3; c++) {
		CHECK(std::fabs(a[c][0] - b[c][0]) < 1e-6f && std::fabs(a[c][1] - (1.0f - b[c][1])) < 1e-6f,
		      "flips 1|2 are not a v mirror (ch %d)", c);
		CHECK(std::fabs(a[c][0] - (1.0f - c8[c][0])) < 1e-6f && std::fabs(a[c][1] - c8[c][1]) < 1e-6f,
		      "flip 8 is not a u mirror (ch %d)", c);
	}
	// chromatic aberration: away from the centre, blue lands farther out than green, green farther than red
	float o[3][2];
	q1lens::Distort(0, 0, shift, t, 0.05f, 0.5f, o);
	const float cx = (0.0f - t.left) / (t.right - t.left);
	CHECK(std::fabs(o[2][0] - cx) > std::fabs(o[1][0] - cx) && std::fabs(o[1][0] - cx) > std::fabs(o[0][0] - cx),
	      "channels not ordered: %f %f %f", o[0][0], o[1][0], o[2][0]);
}

int main()
{
	TestCatmullRom();
	TestFlips();
	const float none[2] = {0.0f, 0.0f}, decentred[2] = {0.00042f, -0.00031f};
	const int flips[] = {0, 3, 8, 16, 19, 27};
	for (int f : flips) {
		TestInverse(f, none);
		TestInverse(f, decentred);
	}
	if (failures) {
		std::printf("%d check(s) failed\n", failures);
		return 1;
	}
	std::printf("lens model: all checks passed\n");
	return 0;
}
