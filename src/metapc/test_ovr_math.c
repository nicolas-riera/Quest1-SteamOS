// test_ovr_math: places, pictures' parts and buttons between Meta's way and SteamVR's
#include "quest1_ovr_math.h"
#include <stdio.h>
#include <stdlib.h>
#define NEAR(a, b) (fabsf((float)(a) - (float)(b)) < 1e-3f)
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static float any(void) { return (float)rand() / (float)RAND_MAX * 2 - 1; }
int main(void)
{
	for (int i = 0; i < 2000; i++) { // there and back, half turns too
		ovrPosef a = {{any(), any(), any(), i % 5 ? any() : 0}, {any(), any(), any()}}, b = {{0, 0, 0, 1}, {any(), any(), any()}};
		const float l = sqrtf(a.q.x * a.q.x + a.q.y * a.q.y + a.q.z * a.q.z + a.q.w * a.q.w);
		a.q.x /= l, a.q.y /= l, a.q.z /= l, a.q.w /= l;
		const vrMatrix m = matrix_of(a);
		const ovrPosef r = pose_of(&m);
		CHECK(NEAR(fabsf(r.q.x * a.q.x + r.q.y * a.q.y + r.q.z * a.q.z + r.q.w * a.q.w), 1) && NEAR(r.p.x, a.p.x) && NEAR(r.p.z, a.p.z));
		const ovrPosef n = joined(undone(a), a), k = joined(joined(a, b), undone(b));
		CHECK(NEAR(fabsf(n.q.w), 1) && NEAR(n.p.x, 0) && NEAR(n.p.y, 0) && NEAR(n.p.z, 0));
		CHECK(NEAR(k.p.x, a.p.x) && NEAR(k.p.y, a.p.y) && NEAR(k.p.z, a.p.z));
	}
	// head and hands are said to be followed and to be believed (1, 2, 4, 8): with the first two only, later games draw no hands
	CHECK(ovrStatus_There == (1 | 2 | 4 | 8));
	// a head that turns to the left at 2 rad/s and walks: 50 ms on, and only 20 ms of the way
	const float h = sqrtf(.5f);
	const ovrPosef still = {{0, h, 0, h}, {1, 1.5f, 2}}, later = ahead(still, (ovrVector3f){0, 2, 0}, (ovrVector3f){-1, 0, .5f}, .05f, .02f);
	CHECK(NEAR(2 * asinf(joined(undone(still), later).q.y), .1) && NEAR(later.p.x, .98) && NEAR(later.p.y, 1.5) && NEAR(later.p.z, 2.01));
	CHECK(apart(still, ahead(still, (ovrVector3f){0, 0, 0}, (ovrVector3f){0, 0, 0}, .1f, .1f)) < 1e-9f && apart(still, later) > 1e-3f);
	CHECK(apart(still, (ovrPosef){{0, -h, 0, -h}, still.p}) < 1e-9f); // the same way to look, written the other way round
	// a Quest 1's left eye: 1.28 to the left, 0.9 to the right, 1.07 up, 1.33 down. Up and down the wrong way round bend the world as the head nods
	const float sees[4][4] = {{2 / 2.18f, 0, -.38f / 2.18f, 0}, {0, 2 / 2.4f, -.26f / 2.4f, 0}, {0, 0, -1, -.1f}, {0, 0, -1, 0}};
	const ovrFovPort f = fov_of(sees);
	CHECK(NEAR(f.left, 1.28) && NEAR(f.right, .9) && NEAR(f.up, 1.07) && NEAR(f.down, 1.33));
	float p[4];
	part_of((ovrRecti){0, 0, 100, 200}, 200, 200, f, f, 0, p); // the left half of one picture for both eyes
	CHECK(NEAR(p[0], 0) && NEAR(p[1], 0) && NEAR(p[2], .5) && NEAR(p[3], 1));
	part_of((ovrRecti){0, 0, 100, 200}, 200, 200, f, f, 1, p);
	CHECK(NEAR(p[1], 1) && NEAR(p[3], 0));
	part_of((ovrRecti){0, 0, 100, 100}, 100, 100, (ovrFovPort){2, 2, 2, 2}, (ovrFovPort){1, 1, 1, 1}, 0, p); // drew more than is seen
	CHECK(NEAR(p[0], .25) && NEAR(p[1], .25) && NEAR(p[2], .75) && NEAR(p[3], .75));
	part_of((ovrRecti){0, 0, 100, 100}, 100, 100, (ovrFovPort){1, 1, 1, 1}, (ovrFovPort){2, 2, 2, 2}, 0, p); // and less
	CHECK(NEAR(p[0], 0) && NEAR(p[2], 1));
	CHECK(past(.05f, .1f) == 0 && NEAR(past(1, .1f), 1) && NEAR(past(-1, .1f), -1) && NEAR(past(.55f, .1f), .5));
	uint32_t b = 0, t = 0;
	buttons_of(1, 1ull << VR_A | 1ull << VR_STICK, 1ull << VR_A, 0, &b, &t);
	CHECK(b == (0x1 | 0x4) && t == (0x1 | 0x20));
	b = t = 0;
	buttons_of(0, 1ull << VR_MENU, 0, .5f, &b, &t);
	CHECK(b == 0x200 && t == (0x1000 | 0x4000));
	puts("ok");
	return 0;
}
