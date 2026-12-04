// q1rings: how far the eye sees through the Quest 1's lens (test tool for a hidden area mesh, docs/todo.md). A
// head-locked overlay 10 m ahead with rings around the view's axis at lens radii 0.70 to 1.00 (Meta's lens model:
// a panel point r from the lens centre, in tangent units before the lens' scale, is seen at the angle whose tangent is
// r * CatmullRom10(r^2), as driver_quest1's ComputeDistortion): red 0.70, orange 0.75, yellow 0.80, green 0.85,
// cyan 0.90, blue 0.95, magenta 1.00, and a white cross on the axis. The eye's render spans tangents ~1.0-1.3 left,
// right, up and down (r ~0.85-0.9) and its corners r ~0.93: what lies beyond the last ring seen whole is rendered for
// nothing. Look with one eye at a time, ahead then at each edge and corner. Runs until killed.
// Build (WSL): aarch64-linux-gnu-g++ -std=c++17 -O2 -I/root/openvr-sdk/headers q1rings.cpp
//   -L/root/openvr-sdk/lib/linuxarm64 -lopenvr_api -o q1rings
#include <openvr.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <vector>

static float catmull_rom10(float rsq)
{
	static const float K[11] = {1.0f, 1.0374f, 1.0810f, 1.1330f, 1.1970f, 1.2754f,
	                            1.3771f, 1.5133f, 1.7018f, 1.9732f, 2.3000f};
	float fk = 10.0f * rsq;
	int k = (int)floorf(fk);
	k = k < 0 ? 0 : (k > 10 ? 10 : k);
	float t = fk - (float)k, p0, m0, p1, m1;
	if (k == 0) {
		p0 = 1.0f, m0 = K[1] - K[0], p1 = K[1], m1 = 0.5f * (K[2] - K[0]);
	} else if (k < 9) {
		p0 = K[k], m0 = 0.5f * (K[k + 1] - K[k - 1]), p1 = K[k + 1], m1 = 0.5f * (K[k + 2] - K[k]);
	} else if (k == 9) {
		p0 = K[9], m0 = 0.5f * (K[10] - K[8]), p1 = K[10], m1 = K[10] - K[9];
	} else {
		p0 = K[10], m0 = K[10] - K[9], p1 = p0 + m0, m1 = m0;
	}
	float omt = 1.0f - t;
	return (p0 * (1.0f + 2.0f * t) + m0 * t) * omt * omt + (p1 * (1.0f + 2.0f * omt) - m1 * omt) * t * t;
}

int main()
{
	vr::EVRInitError err = vr::VRInitError_None;
	vr::VR_Init(&err, vr::VRApplication_Overlay);
	if (err != vr::VRInitError_None) {
		fprintf(stderr, "q1rings: VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(err));
		return 1;
	}
	vr::IVROverlay *ov = vr::VROverlay();
	vr::VROverlayHandle_t h = vr::k_ulOverlayHandleInvalid;
	if (ov->CreateOverlay("q1.rings", "q1rings", &h) != vr::VROverlayError_None)
		return 1;
	const int N = 1024;
	const float D = 10.0f, T = 1.6f; // the quad: tangents -T..T at D metres
	static const float ring_r[7] = {0.70f, 0.75f, 0.80f, 0.85f, 0.90f, 0.95f, 1.00f};
	static const unsigned char col[7][3] = {{255, 0, 0},   {255, 128, 0}, {255, 255, 0}, {0, 255, 0},
	                                        {0, 255, 255}, {40, 80, 255}, {255, 0, 255}};
	float ring_t[7];
	for (int k = 0; k < 7; k++) {
		ring_t[k] = ring_r[k] * catmull_rom10(ring_r[k] * ring_r[k]);
		printf("q1rings: r %.2f: tangent %.3f, %.1f deg\n", ring_r[k], ring_t[k], atanf(ring_t[k]) * 57.29578f);
	}
	std::vector<unsigned char> px((size_t)N * N * 4, 0);
	const float step = 2.0f * T / N, half_w = 1.6f * step; // ~3 px wide rings
	for (int y = 0; y < N; y++)
		for (int x = 0; x < N; x++) {
			float tx = -T + (x + 0.5f) * step, ty = T - (y + 0.5f) * step, tr = sqrtf(tx * tx + ty * ty);
			unsigned char *p = &px[((size_t)y * N + x) * 4];
			for (int k = 0; k < 7; k++)
				if (fabsf(tr - ring_t[k]) < half_w) {
					p[0] = col[k][0], p[1] = col[k][1], p[2] = col[k][2], p[3] = 255;
				}
			if ((fabsf(tx) < half_w && fabsf(ty) < 0.1f) || (fabsf(ty) < half_w && fabsf(tx) < 0.1f))
				p[0] = p[1] = p[2] = p[3] = 255;
		}
	ov->SetOverlayRaw(h, px.data(), N, N, 4);
	ov->SetOverlayWidthInMeters(h, 2.0f * T * D);
	vr::HmdMatrix34_t t = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, -D}}};
	ov->SetOverlayTransformTrackedDeviceRelative(h, vr::k_unTrackedDeviceIndex_Hmd, &t);
	ov->ShowOverlay(h);
	printf("q1rings: shown, head-locked\n");
	fflush(stdout);
	for (;;)
		sleep(1);
}
