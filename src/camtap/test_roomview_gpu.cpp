// roomview_gpu.h on made-up cameras (four equidistant lenses, no calibration file): each eye's picture must show every point
// where that eye sees it. Runs on any Vulkan device (Mesa's software one will do); without one it says so and passes.
//   test_roomview_gpu [frames]   with a number: so many frames more, timed (on the headset)
#include <stdio.h>
#if !defined(__linux__) || !__has_include(<vulkan/vulkan.h>)
int main() { return printf("no Vulkan headers here: skipped\n"), 0; }
#else
#include "roomview_gpu.h"

#include <stdlib.h>
#include <time.h>

static const double kF = 191;
static const float kPos[4][3] = {{-0.06f, -0.04f, -0.07f}, {-0.07f, 0.03f, -0.07f}, {0.06f, -0.04f, -0.07f}, {0.07f, 0.03f, -0.07f}};
static const float kCentre[4][2] = {{320, 240}, {320, 240}, {320, 240}, {320, 240}};
static const double kDown[4] = {-0.6, 0.3, -0.6, 0.3}; // pitch of each camera, radians

static bool Ray(int c, double px, double py, double d[3])
{
	const double u = (px - 320) / kF, v = (240 - py) / kF, th = sqrt(u * u + v * v), s = th > 1e-9 ? sin(th) / th : 1;
	if (th > 1.5)
		return false;
	const double x = u * s, y = v * s, z = -cos(th), a = kDown[c];
	d[0] = x, d[1] = y * cos(a) - z * sin(a), d[2] = y * sin(a) + z * cos(a);
	return true;
}

//! The room: a ball of 2 m around the head, and (near) a plate 45 cm in front of it, 24 x 24 cm, brighter. The distance along
//! a ray, and its brightness there (0..1).
static bool finger = false; //!< and above the plate a finger, 1.6 cm wide
static double Cast(const double o[3], const double d[3], bool plate, double &light)
{
	if (plate && d[2] < 0) {
		const double s = (-0.45 - o[2]) / d[2], x = o[0] + s * d[0], y = o[1] + s * d[1];
		if (s > 0 && fabs(x) < 0.12 && fabs(y) < 0.12)
			return light = 0.85 + 0.1 * sin(x * 80) * sin(y * 80), s;
		if (finger && s > 0 && fabs(x) < 0.008 && y >= 0.12 && y < 0.18)
			return light = 0.85, s;
	}
	const double b = o[0] * d[0] + o[1] * d[1] + o[2] * d[2], c = o[0] * o[0] + o[1] * o[1] + o[2] * o[2] - 4, s = -b + sqrt(b * b - c);
	const double x = o[0] + s * d[0], y = o[1] + s * d[1], z = o[2] + s * d[2];
	light = 0.35 + 0.1 * sin(atan2(x, -z) * 20) + 0.1 * sin(y * 12);
	return s;
}

int main(int argc, char **argv)
{
	RoomviewGpu gpu;
	if (!gpu.Init(Ray, kPos, kCentre, (float)kF)) {
		printf("no Vulkan device (%s): skipped\n", gpu.Why());
		return 0;
	}
	const int target[2] = {gpu.AddTarget(-1, 0), gpu.AddTarget(-1, 0)};
	if (target[0] < 0 || target[1] < 0) {
		printf("FAILED: no target: %s\n", gpu.Why());
		return 1;
	}
	RoomviewGpu::Eye eye[2];
	for (int e = 0; e < 2; e++) {
		eye[e].pos[0] = e ? 0.032f : -0.032f;
		for (int i = 0; i < 4; i++)
			eye[e].order[i] = (e * 2 + i) % 4;
	}
	int bad = 0;
	std::vector<uint8_t> img[4];
	std::vector<uint16_t> inv[4];
	const uint8_t *im[4];
	const uint16_t *in[4];
	for (int plate = 0; plate < 2; plate++) {
		for (int c = 0; c < 4; c++) {
			const double o[3] = {kPos[c][0], kPos[c][1], kPos[c][2]};
			img[c].assign(640 * 480, 0), inv[c].assign(RoomviewGpu::kVerts, 0);
			double d[3], light;
			for (int i = 0; i < 640 * 480; i++)
				if (Ray(c, i % 640 + 0.5, i / 640 + 0.5, d))
					Cast(o, d, plate, light), img[c][i] = (uint8_t)(light * 255 + 0.5);
			for (int i = 0; i < RoomviewGpu::kVerts; i++)
				if (Ray(c, i % RoomviewGpu::kCols * 8, i / RoomviewGpu::kCols * 8, d))
					inv[c][i] = (uint16_t)(Q1CAM_VIEW_SCALE / Cast(o, d, plate, light));
			im[c] = img[c].data(), in[c] = inv[c].data();
		}
		for (int i = 0; i < 12; i++) // the surface follows the depth in a few pictures (camera_surface.h)
			if (!gpu.Draw(im, in, eye, target)) {
				printf("FAILED: %s\n", gpu.Why());
				return 1;
			}
		for (int e = 0; e < 2; e++) {
			// against what the eye sees: the whole view, and within the plate (its rim left out, and the 20 degrees around it where the
			// surface goes over from its distance to the room's)
			const double o[3] = {eye[e].pos[0], 0, 0};
			double all = 0, on = 0;
			int nAll = 0, nOn = 0, black = 0;
			for (int y = 0; y < 480; y += 3)
				for (int x = 0; x < 640; x += 3) {
					const double u = (x + 0.5 - 320) / kF, v = (240 - y - 0.5) / kF, th = sqrt(u * u + v * v), s = th > 1e-9 ? sin(th) / th : 1;
					if (fabs(u) > 0.9 || fabs(v) > 0.9)
						continue;
					const double d[3] = {u * s, v * s, -cos(th)};
					double light;
					Cast(o, d, plate, light);
					const uint8_t *q = gpu.Pixels(target[e]) + y * gpu.Pitch(target[e]) + x * 4;
					const double g = q[1] / 255.0, got = g <= 0.04045 ? g / 12.92 : pow((g + 0.055) / 1.055, 2.4);
					if (q[0] != 128 || q[2] != 128)
						bad++;
					black += q[1] == 0;
					const double px = -0.45 * d[0] / d[2] + o[0], py = -0.45 * d[1] / d[2];
					if (plate && fabs(px) < 0.10 && fabs(py) < 0.10)
						on += fabs(got - light), nOn++;
					else if (!plate || fabs(px) > 0.34 || fabs(py) > 0.34)
						all += fabs(got - light), nAll++;
				}
			printf("%s, eye %d: the room %.1f gray levels off, the plate %.1f, %d pixels black\n", plate ? "with a plate" : "a bare room", e,
			       255 * all / nAll, nOn ? 255 * on / nOn : 0, black);
			if (255 * all / nAll > 3 || (nOn && 255 * on / nOn > 4) || black)
				bad++, printf("FAILED\n");
		}
	}
	// The plate's outline, with a depth that only knows it to a vertex or so (every other vertex along it on the wrong side): it must
	// come from the cameras' pictures. A mesh that took the depth as it is had teeth there, a vertex wide (user, worn, 2026-12-17).
	for (int c = 0; c < 4; c++) {
		const double o[3] = {kPos[c][0], kPos[c][1], kPos[c][2]};
		for (int i = 0; i < RoomviewGpu::kVerts; i++) {
			const int x = i % RoomviewGpu::kCols, y = i / RoomviewGpu::kCols;
			const int push = (int)((x * 7919u + y * 104729u) % 3) - 1; // as the next vertex has it, or the one before
			double d[3], light;
			if (Ray(c, std::max(0, std::min(RoomviewGpu::kCols - 1, x + push)) * 8, y * 8, d))
				inv[c][i] = (uint16_t)(Q1CAM_VIEW_SCALE / Cast(o, d, true, light));
		}
	}
	for (int i = 0; i < 12; i++)
		if (!gpu.Draw(im, in, eye, target))
			bad++, printf("FAILED: %s\n", gpu.Why());
	for (int e = 0; e < 2; e++) {
		const double o[3] = {eye[e].pos[0], 0, 0};
		int n = 0, wrong = 0;
		for (int y = 0; y < 480; y++)
			for (int x = 0; x < 640; x++) {
				const double u = (x + 0.5 - 320) / kF, v = (240 - y - 0.5) / kF, th = sqrt(u * u + v * v), s = th > 1e-9 ? sin(th) / th : 1;
				if (th > 1)
					continue;
				const double d[3] = {u * s, v * s, -cos(th)}, px = fabs(-0.45 * d[0] / d[2] + o[0]), py = fabs(-0.45 * d[1] / d[2]);
				if (std::max(px, py) < 0.10 || std::max(px, py) > 0.14 || fabs(std::max(px, py) - 0.12) < 0.003)
					continue;
				const double g = gpu.Pixels(target[e])[y * gpu.Pitch(target[e]) + x * 4 + 1] / 255.0, got = g <= 0.04045 ? g / 12.92 : pow((g + 0.055) / 1.055, 2.4);
				n++, wrong += (got > 0.65) != (std::max(px, py) < 0.12);
			}
		printf("the plate's outline, eye %d: %.1f %% of the pixels within 2.5 degrees of it on the wrong side\n", e, 100.0 * wrong / n);
		if (100.0 * wrong / n > 4)
			bad++, printf("FAILED\n");
	}
	// A finger that the depth does not know, narrower than its steps: the cameras' pictures do. It was drawn on the wall, 5 degrees
	// beside where it is, by each camera at another place (user, worn, 2026-12-17).
	for (int c = 0; c < 4; c++) {
		const double o[3] = {kPos[c][0], kPos[c][1], kPos[c][2]};
		double d[3], light;
		for (int i = 0; i < RoomviewGpu::kVerts; i++)
			if (Ray(c, i % RoomviewGpu::kCols * 8, i / RoomviewGpu::kCols * 8, d))
				inv[c][i] = (uint16_t)(Q1CAM_VIEW_SCALE / Cast(o, d, true, light));
		finger = true;
		for (int i = 0; i < 640 * 480; i++)
			if (Ray(c, i % 640 + 0.5, i / 640 + 0.5, d))
				Cast(o, d, true, light), img[c][i] = (uint8_t)(light * 255 + 0.5);
		finger = false;
	}
	for (int i = 0; i < 12; i++) // the surface follows the depth in a few pictures (camera_surface.h)
		if (!gpu.Draw(im, in, eye, target))
			bad++, printf("FAILED: %s\n", gpu.Why());
	for (int e = 0; e < 2; e++) {
		const double o[3] = {eye[e].pos[0], 0, 0};
		int on = 0, there = 0, off = 0, again = 0;
		for (int y = 0; y < 480; y++)
			for (int x = 0; x < 640; x++) {
				const double u = (x + 0.5 - 320) / kF, v = (240 - y - 0.5) / kF, th = sqrt(u * u + v * v), s = th > 1e-9 ? sin(th) / th : 1;
				if (th > 1)
					continue;
				const double d[3] = {u * s, v * s, -cos(th)}, px = fabs(-0.45 * d[0] / d[2] + o[0]), py = -0.45 * d[1] / d[2];
				const double g = gpu.Pixels(target[e])[y * gpu.Pitch(target[e]) + x * 4 + 1] / 255.0, got = g <= 0.04045 ? g / 12.92 : pow((g + 0.055) / 1.055, 2.4);
				if (px < 0.005 && py > 0.125 && py < 0.175)
					on++, there += got > 0.65;
				else if (px > 0.012 && px < 0.1 && py > 0.125 && py < 0.23)
					off++, again += got > 0.65;
			}
		printf("a finger, eye %d: %.1f %% of it there, %.2f %% of what is around it looks like one\n", e, 100.0 * there / on, 100.0 * again / off);
		if (there < 0.9 * on || again > 0.01 * off)
			bad++, printf("FAILED\n");
	}
	// who is drawn: each camera its own gray, so that the picture says how much each one gave. Its own two cameras first, each fading
	// over 40 pixels, from 4 inside its picture's edge and its lens's, then the other side's, then whatever is left. (On the Adreno only the last
	// camera was there, see roomview_warp_depth.frag, and the pictures above did not show it: there all the cameras say the same.)
	const double level[4] = {0.15, 0.35, 0.6, 0.85};
	for (int c = 0; c < 4; c++) {
		std::fill(img[c].begin(), img[c].end(), (uint8_t)(level[c] * 255 + 0.5));
		const double o[3] = {kPos[c][0], kPos[c][1], kPos[c][2]};
		double d[3], light;
		for (int i = 0; i < RoomviewGpu::kVerts; i++)
			if (Ray(c, i % RoomviewGpu::kCols * 8, i / RoomviewGpu::kCols * 8, d))
				inv[c][i] = (uint16_t)(Q1CAM_VIEW_SCALE / Cast(o, d, false, light));
	}
	for (int i = 0; i < 12; i++)
		if (!gpu.Draw(im, in, eye, target))
			bad++, printf("FAILED: %s\n", gpu.Why());
	// each mesh both times round in both passes for both eyes would be 16 times each; a triangle is drawn only where it can add something
	const double times = (double)gpu.Drawn() / gpu.Triangles();
	printf("each triangle drawn %.1f times for the two eyes\n", times);
	if (times > 9)
		bad++, printf("FAILED\n");
	for (int e = 0; e < 2; e++) {
		const double o[3] = {eye[e].pos[0], 0, 0};
		double off = 0;
		int n = 0, wrong = 0;
		for (int y = 0; y < 480; y += 3)
			for (int x = 0; x < 640; x += 3) {
				const double u = (x + 0.5 - 320) / kF, v = (240 - y - 0.5) / kF, th = sqrt(u * u + v * v), s = th > 1e-9 ? sin(th) / th : 1;
				if (fabs(u) > 0.9 || fabs(v) > 0.9)
					continue;
				const double d[3] = {u * s, v * s, -cos(th)};
				double light, left = 1, want = 0, share[4] = {};
				const double r = Cast(o, d, false, light);
				for (int round = 0; round < 2; round++)
					for (int k = 0; k < 4; k++) {
						const int c = eye[e].order[k];
						const double q[3] = {o[0] + r * d[0] - kPos[c][0], o[1] + r * d[1] - kPos[c][1], o[2] + r * d[2] - kPos[c][2]}, a = -kDown[c];
						const double yc = q[1] * cos(a) - q[2] * sin(a), zc = q[1] * sin(a) + q[2] * cos(a), side = sqrt(q[0] * q[0] + yc * yc), t = atan2(side, -zc);
						const double px = 320 + q[0] / side * t * kF, py = 240 - yc / side * t * kF, rim = std::min(std::min(std::min(px, 640 - px), std::min(py, 480 - py)), 320 - t * kF);
						if (rim <= 0 || t > 1.5)
							continue;
						const double w = left * (round ? 1 : std::max(0.0, std::min(1.0, (rim - 4) / 40)));
						want += w * level[c], left -= w, share[c] += w;
					}
				const double g = gpu.Pixels(target[e])[y * gpu.Pitch(target[e]) + x * 4 + 1] / 255.0, got = g <= 0.04045 ? g / 12.92 : pow((g + 0.055) / 1.055, 2.4);
				off += fabs(got - want), n++, wrong += fabs(got - want) > 0.06;
			}
		printf("each camera's share, eye %d: %.1f gray levels off, %.1f %% of the pixels wrong\n", e, 255 * off / n, 100.0 * wrong / n);
		if (100.0 * wrong / n > 2)
			bad++, printf("FAILED\n");
	}
	{ // two pictures on their way at once, each with its own four and its own targets
		const int more[2] = {gpu.AddTarget(-1, 0), gpu.AddTarget(-1, 0)}, *const to[2] = {target, more};
		const uint8_t gray[2] = {40, 200};
		bool ok = more[0] >= 0 && more[1] >= 0;
		for (int j = 0; j < 2 && ok; j++) {
			for (auto &g : img)
				std::fill(g.begin(), g.end(), gray[j]);
			gpu.Load(im, j);
			ok = gpu.Submit(im, in, eye, to[j], nullptr, nullptr, j);
		}
		ok = ok && gpu.Wait(0) && gpu.Wait(1);
		for (int j = 0; j < 2 && ok; j++)
			for (int e = 0; e < 2; e++) {
				const double g = gpu.Pixels(to[j][e])[240 * gpu.Pitch(to[j][e]) + 320 * 4 + 1] / 255.0, got = 255 * (g <= 0.04045 ? g / 12.92 : pow((g + 0.055) / 1.055, 2.4));
				printf("picture %d of two at once, eye %d: %.0f for %d\n", j, e, got, gray[j]);
				ok = ok && fabs(got - gray[j]) < 3;
			}
		if (!ok)
			bad++, printf("FAILED: two pictures at once %s\n", gpu.Why());
	}
	const int frames = argc > 1 ? atoi(argv[1]) : 0;
	for (int plate = 0; plate < 2 && frames; plate++) {
		for (int c = 0; c < 4; c++) {
			const double o[3] = {kPos[c][0], kPos[c][1], kPos[c][2]};
			double d[3], light;
			for (int i = 0; i < 640 * 480; i++)
				if (Ray(c, i % 640 + 0.5, i / 640 + 0.5, d))
					Cast(o, d, plate, light), img[c][i] = (uint8_t)(light * 255 + 0.5);
			for (int i = 0; i < RoomviewGpu::kVerts; i++)
				if (Ray(c, i % RoomviewGpu::kCols * 8, i / RoomviewGpu::kCols * 8, d))
					inv[c][i] = (uint16_t)(Q1CAM_VIEW_SCALE / Cast(o, d, plate, light));
		}
		timespec a, b, ca, cb;
		clock_gettime(CLOCK_MONOTONIC, &a), clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ca);
		for (int i = 0; i < frames; i++)
			gpu.Draw(im, in, eye, target);
		clock_gettime(CLOCK_MONOTONIC, &b), clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cb);
		printf("%s, %s: %.2f ms a frame, %.2f of CPU\n", gpu.DeviceName(), plate ? "with a plate" : "a bare room",
		       ((b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6) / frames, ((cb.tv_sec - ca.tv_sec) * 1e3 + (cb.tv_nsec - ca.tv_nsec) / 1e6) / frames);
	}
	printf(bad ? "%d problems\n" : "ok\n", bad);
	return bad != 0;
}
#endif
