// The roomview mesh's vertices (roomview_mesh.h), the depth they read (q1cam_depth_at) and when a new depth is due
// (scene_change.h).
#include "quest1_camera_ring.h"
#include "roomview_mesh.h"
#include "scene_change.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

int main()
{
	RoomviewMeshLayout m;
	printf("%d rings, %d segments, %zu vertices\n", m.Rings(), m.Segments(), m.Vertices());
	CHECK("under the 64 KB vrcompositor updates inline", m.Vertices() * 12 < 65536);
	bool rising = true, fine = true;
	const float deg = (float)(180 / M_PI);
	for (const std::vector<float> *v : {&m.theta, &m.phi})
		for (size_t i = 1; i < v->size(); i++) {
			rising = rising && (*v)[i] > (*v)[i - 1];
			const float mid = ((*v)[i] + (*v)[i - 1]) * 0.5f * deg - (v == &m.theta ? 90 : 270);
			if (fabsf(mid) < 55)
				fine = fine && ((*v)[i] - (*v)[i - 1]) * deg < 2.26f;
		}
	CHECK("angles rise, whole sphere", rising && m.theta[0] == 0 && m.phi[0] == 0 && fabsf(m.theta.back() * deg - 180) < 1e-3f &&
	                                       fabsf(m.phi.back() * deg - 360) < 1e-3f);
	CHECK("2.25 degrees apart where the eyes look", fine);
	bool found = true;
	for (float th = 0.05f; th < 3.1f; th += 0.07f)
		for (float ph = 0.02f; ph < 6.28f; ph += 0.05f) {
			const float d[3] = {sinf(th) * cosf(ph), cosf(th), sinf(th) * sinf(ph)};
			int r, s;
			float fr, fs;
			m.Locate(d, r, fr, s, fs);
			found = found && fabsf(m.theta[r] + fr * (m.theta[r + 1] - m.theta[r]) - th) < 1e-3f &&
			        fabsf(m.phi[s] + fs * (m.phi[s + 1] - m.phi[s]) - ph) < 1e-3f;
		}
	CHECK("a direction is found back in its cell, the seam included", found);

	const float step[4] = {0.5f, 3, 0.5f, 3}, slope[4] = {2.0f, 2.1f, 2.0f, 2.1f};
	CHECK("at a cell's centre, the cell", fabsf(q1cam_depth_at(step, 2, 2, 0, 0) - 0.5f) < 1e-4f && fabsf(q1cam_depth_at(step, 2, 2, 1, 1) - 3) < 1e-3f);
	CHECK("across a step: the near side from 45 % of it, the far side under 15 %, nothing in mid-air",
	      fabsf(q1cam_depth_at(step, 2, 2, 0.5f, 0.5f) - 0.5f) < 1e-3f && fabsf(q1cam_depth_at(step, 2, 2, 0.9f, 0.5f) - 3) < 1e-2f);
	const float mid = q1cam_depth_at(slope, 2, 2, 0.5f, 0.5f);
	CHECK("a slope is interpolated", mid > 2.04f && mid < 2.06f);
	bool continuous = true;
	for (float x = 0; x < 1; x += 0.001f)
		continuous = continuous && fabsf(1 / q1cam_depth_at(step, 2, 2, x, 0) - 1 / q1cam_depth_at(step, 2, 2, x + 0.001f, 0)) < 0.02f;
	CHECK("no hard switch", continuous);

	std::vector<uint8_t> img(640 * 480);
	uint32_t seed = 7;
	auto frame = [&](float gain, int handX) {
		for (int y = 0; y < 480; y++)
			for (int x = 0; x < 640; x++) {
				seed = seed * 1664525u + 1013904223u;
				const float v = (x / 40 + y / 40) % 2 ? 60.f : 100.f, n = (float)((seed >> 8) % 13) - 6;
				img[y * 640 + x] = (uint8_t)std::max(0.f, std::min(255.f, (abs(x - handX) < 30 && abs(y - 240) < 30 ? 160 : v) * gain + n));
			}
	};
	SceneChange s;
	frame(1, 320);
	CHECK("the first picture counts as new", s.Update(img.data(), 640, 480, 640));
	frame(1, 320);
	CHECK("noise alone does not", !s.Update(img.data(), 640, 480, 640));
	frame(1.1f, 320);
	CHECK("nor does the exposure", !s.Update(img.data(), 640, 480, 640));
	frame(1, 328);
	CHECK("a hand 8 pixels further does", s.Update(img.data(), 640, 480, 640));
	frame(1, 328);
	CHECK("and is the new reference", !s.Update(img.data(), 640, 480, 640));
	return failed ? 1 : 0;
}
