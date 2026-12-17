// camera_layers.h: where a camera's mesh is cut into a near and a far surface, and with which distances.
#include "camera_layers.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

static const int C = CameraLayers::kCols, R = CameraLayers::kRows, N = CameraLayers::kVerts;
static std::vector<uint16_t> inv(N);
static std::vector<uint8_t> img(640 * 480);

// a wall at 2 m and something at 50 cm from column 30 to 50, in the depth (gone: not there) and, brighter, in the picture
static void Scene(bool depth, uint8_t near)
{
	for (int i = 0; i < N; i++)
		inv[i] = (uint16_t)(Q1CAM_VIEW_SCALE * (depth && i % C >= 30 && i % C <= 50 ? 2.0f : 0.5f));
	for (int i = 0; i < 640 * 480; i++)
		img[i] = i % 640 >= 30 * 8 - 4 && i % 640 < 50 * 8 + 4 ? near : 60;
}
static float Inv(uint16_t v) { return v / (float)Q1CAM_VIEW_SCALE; }

int main()
{
	CameraLayers l;
	const std::vector<uint8_t> all(N, 1);
	l.Configure(all.data(), all.data());
	const size_t cells = (size_t)(C - 1) * (R - 1) * 6;

	Scene(true, 200);
	l.Build(inv.data(), img.data());
	CHECK("every cell is drawn, with one surface or with two", l.Whole().size() + l.Split().size() == cells && l.All().size() == cells);
	bool at = true, far = true, seam = true;
	const CameraLayers::Vertex *v = l.Vertices();
	std::vector<uint8_t> two(N, 0), one(N, 0);
	for (uint16_t i : l.Split())
		two[i] = 1;
	for (uint16_t i : l.Whole())
		one[i] = 1;
	for (int y = 10; y < R - 10; y++) {
		at = at && two[y * C + 29] && two[y * C + 30] && two[y * C + 50] && two[y * C + 51];
		far = far && !two[y * C + 15] && !two[y * C + 40];
		for (int x : {28, 29, 30, 31}) {
			const CameraLayers::Vertex &q = v[y * C + x];
			seam = seam && fabsf(Inv(q.hi) - 2) < 0.01f && fabsf(Inv(q.lo) - 0.5f) < 0.01f && fabsf(q.fill / 257.0f - 60) < 3;
		}
	}
	CHECK("two at the edge", at);
	CHECK("one away from it", far);
	CHECK("both surfaces go on past the edge, with the far one's gray", seam);
	bool meet = true;
	for (int i = 0; i < N; i++)
		if (one[i] && two[i]) // a vertex of both kinds of cells: the surface that is seen there must not move
			meet = meet && (v[i].inv == v[i].hi || v[i].inv == v[i].lo);
	CHECK("no gap where the cut ends", meet);

	Scene(true, 200);
	for (int i = 0; i < N; i++)
		if (i % C == 29 || i % C == 51) // on the way from one to the other
			inv[i] = (uint16_t)(Q1CAM_VIEW_SCALE * 1.6f);
	l.Build(inv.data(), img.data());
	bool clean = true;
	for (int y = 10; y < R - 10; y++)
		for (int x : {28, 29, 30})
			clean = clean && fabsf(Inv(v[y * C + x].hi) - 2) < 0.05f && fabsf(Inv(v[y * C + x].lo) - 0.5f) < 0.05f;
	CHECK("right at the edge, the distances beside it", clean);

	Scene(true, 60);
	l.Build(inv.data(), img.data());
	CHECK("no cut where the picture has no edge", l.Split().empty());

	Scene(false, 60);
	for (int y = 20; y < 40; y++) // a card in the picture, with one wrong vertex on it
		for (int x = 20 * 8; x < 60 * 8; x++)
			for (int k = 0; k < 8; k++)
				img[(y * 8 + k) * 640 + x] = 150;
	inv[21 * C + 21] = (uint16_t)(Q1CAM_VIEW_SCALE * 4);
	l.Build(inv.data(), img.data());
	CHECK("a vertex alone with its distance is a mistake", l.Split().empty() && Inv(l.Vertices()[21 * C + 21].inv) < 0.51f);

	// the picture goes black past the lens's edge: not an edge of a thing
	std::vector<uint8_t> lit(N, 1);
	for (int i = 0; i < N; i++)
		lit[i] = i % C < 60;
	l.Configure(all.data(), lit.data());
	Scene(false, 60);
	for (int i = 0; i < N; i++)
		inv[i] = (uint16_t)(Q1CAM_VIEW_SCALE * (i % C < 60 ? 0.5f : 1.5f));
	for (int i = 0; i < 640 * 480; i++)
		img[i] = i % 640 < 60 * 8 - 4 ? 60 : 0;
	l.Build(inv.data(), img.data());
	CHECK("the lens's black edge is no edge", l.Split().empty());
	return failed ? 1 : 0;
}
