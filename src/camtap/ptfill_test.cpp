// Checks the nose-side fill of ptprovider's composite (Run::Dyn, OtherSide) on a synthetic scene rendered through the
// real calibration: numbers only, no camera image. The scene is a sphere of radius R around the head with a texture
// that depends on the direction from the head; the four camera images are rendered from it, the depth grid says R
// everywhere, and each eye's composite is compared with what its virtual camera should see. With R well inside the 3 m
// sphere the old fixed mapping is off by the other side's ~11 cm of parallax; the depth must take that out.
// Build: like composite_bench (build_probe.sh). Run on the headset: ptfill_test [R=0.8]
#define main ptprovider_main
#include "ptprovider.cpp"
#undef main

static double Texture(const double d[3]) // a direction from the head -> 0..255, features a few degrees wide
{
	const double az = atan2(d[0], -d[2]), el = asin(std::max(-1.0, std::min(1.0, d[1])));
	return 128 + 60 * sin(az * 23) * cos(el * 19) + 40 * sin(az * 7 + el * 11);
}

//! where a sphere of radius R around the head meets the ray o + s d (d unit): s
static double HitSphere(const double o[3], const double d[3], double R)
{
	double b = o[0] * d[0] + o[1] * d[1] + o[2] * d[2], c = o[0] * o[0] + o[1] * o[1] + o[2] * o[2] - R * R;
	return -b + sqrt(std::max(0.0, b * b - c));
}

//! the raw image of camera k: each pixel's ray (Project62 inverted by Gauss-Newton) meets the sphere
static std::vector<uint8_t> Render(const Calib &k, double R)
{
	std::vector<uint8_t> img((size_t)kW * kH, 0);
	for (int y = 0; y < kH; y++)
		for (int x = 0; x < kW; x++) {
			const double tx = x + 0.5, ty = y + 0.5;
			double u = (tx - k.cx) / k.f, v = (ty - k.cy) / k.f; // camera-frame direction (u, v, 1), refined
			bool ok = false;
			for (int it = 0; it < 12; it++) {
				double px, py, pxu, pyu, pxv, pyv;
				const double d0[3] = {u, v, 1}, du[3] = {u + 1e-5, v, 1}, dv[3] = {u, v + 1e-5, 1};
				if (!Project62(k, d0, px, py) || !Project62(k, du, pxu, pyu) || !Project62(k, dv, pxv, pyv))
					break;
				const double a = (pxu - px) / 1e-5, b = (pxv - px) / 1e-5, c = (pyu - py) / 1e-5, e = (pyv - py) / 1e-5;
				const double det = a * e - b * c, ex = tx - px, ey = ty - py;
				if (fabs(det) < 1e-12)
					break;
				u += (e * ex - b * ey) / det, v += (-c * ex + a * ey) / det;
				if (fabs(ex) + fabs(ey) < 1e-4) {
					ok = true;
					break;
				}
			}
			if (!ok)
				continue;
			const double n = sqrt(u * u + v * v + 1), dc[3] = {u / n, v / n, 1 / n};
			double d[3], o[3] = {k.m[3], k.m[7], k.m[11]};
			for (int r = 0; r < 3; r++)
				d[r] = k.m[r * 4] * dc[0] + k.m[r * 4 + 1] * dc[1] + k.m[r * 4 + 2] * dc[2];
			const double s = HitSphere(o, d, R), P[3] = {o[0] + s * d[0], o[1] + s * d[1], o[2] + s * d[2]};
			const double pn = sqrt(P[0] * P[0] + P[1] * P[1] + P[2] * P[2]), pd[3] = {P[0] / pn, P[1] / pn, P[2] / pn};
			img[(size_t)y * kW + x] = (uint8_t)std::lround(std::max(0.0, std::min(255.0, Texture(pd))));
		}
	return img;
}

int main(int argc, char **argv)
{
	const double R = argc > 1 ? atof(argv[1]) : 0.8;
	Calib cam[4] = {LoadCalib(0), LoadCalib(1), LoadCalib(2), LoadCalib(3)};
	for (const Calib &c : cam)
		if (!c.ok) {
			fprintf(stderr, "no calibration\n");
			return 1;
		}
	std::vector<uint8_t> img[4];
	for (int i = 0; i < 4; i++)
		img[i] = Render(cam[i], R);
	uint8_t lin[256];
	for (int v = 0; v < 256; v++)
		lin[v] = (uint8_t)v;
	HmdMatrix34_t head = {{{1, 0, 0, 0}, {0, 1, 0, 1.6f}, {0, 0, 1, 0}}};
	for (int eye = 0; eye < 2; eye++) {
		const int b = eye ? 2 : 0, t = eye ? 3 : 1, ob = eye ? 0 : 2, ot = eye ? 1 : 3;
		const Calib v = VirtualCamera(cam[b]), pair[2] = {cam[b], cam[t]}, other[2] = {cam[ob], cam[ot]};
		const Composite cp = BuildComposite(v, pair, other, eye == 0);
		for (int withDepth = 0; withDepth < 2; withDepth++) {
			DepthView dv; // a grid that says R everywhere, in the same head pose as the frame set's
			dv.ok = withDepth;
			memset(&dv.g, 0, sizeof(dv.g));
			dv.g.magic = Q1CAM_DEPTH_MAGIC, dv.g.valid = 1, dv.g.cols = 64, dv.g.rows = 48;
			dv.g.az_min_deg = -70, dv.g.az_max_deg = 70, dv.g.el_min_deg = -85, dv.g.el_max_deg = 60, dv.g.default_m = 3,
			dv.g.fade_deg = 10;
			for (int r = 0; r < 3; r++)
				for (int c = 0; c < 4; c++)
					dv.g.raw_from_head[r * 4 + c] = head.m[r][c];
			for (int i = 0; i < 64 * 48; i++)
				dv.g.depth_m[i] = (float)R;
			std::vector<float> lat, dist;
			OtherSide(cp.dyn, v, other, dv, head, lat, dist); // the provider starts from the last frame set's distances
			const double t0 = NowNs();
			OtherSide(cp.dyn, v, other, dv, head, lat, dist);
			const double t1 = NowNs();
			DynFrame df;
			df.bottom = img[ob].data(), df.top = img[ot].data(), df.lat = lat.data();
			std::vector<uint32_t> out((size_t)kW * kH);
			FillBlack(out.data(), lin);
			double sb, st;
			int n;
			RenderComposite(cp, img[b].data(), img[t].data(), 256, lin, out.data(), sb, st, n, &df);
			// timing: the median of 40 renders, with the nose side and with it rendered from the own cameras only
			std::vector<double> ms, ms0;
			for (int k = 0; k < 40; k++) {
				const double a0 = NowNs();
				RenderComposite(cp, img[b].data(), img[t].data(), 256, lin, out.data(), sb, st, n, &df);
				const double a1 = NowNs();
				RenderComposite(cp, img[b].data(), img[t].data(), 256, lin, out.data(), sb, st, n, nullptr);
				ms.push_back((a1 - a0) / 1e6), ms0.push_back((NowNs() - a1) / 1e6);
			}
			std::sort(ms.begin(), ms.end()), std::sort(ms0.begin(), ms0.end());
			RenderComposite(cp, img[b].data(), img[t].data(), 256, lin, out.data(), sb, st, n, &df);
			const double t2 = t1 + ms[20] * 1e6;
			printf("render: %.2f ms with the other side, %.2f ms without\n", ms[20], ms0[20]);
			// error against the truth, over the Dyn pixels where the own cameras do not count (wOwn 0) and over all of them;
			// the own-only pixels as the reference of what the sampling itself costs
			double e0 = 0, eAll = 0, eOwn = 0;
			int n0 = 0, nAll = 0, nOwn = 0;
			const double deg = 180 / M_PI;
			for (int y = 0; y < kH; y++)
				for (int x = 0; x < kW; x++) {
					const double uu = (x - v.cx) / v.f, ww = (y - v.cy) / v.f, th = sqrt(uu * uu + ww * ww);
					if (th > M_PI / 2)
						continue;
					const double dc[3] = {th > 1e-9 ? sin(th) * uu / th : 0, th > 1e-9 ? sin(th) * ww / th : 0, cos(th)};
					double d[3], o[3] = {v.m[3], v.m[7], v.m[11]};
					for (int r = 0; r < 3; r++)
						d[r] = v.m[r * 4] * dc[0] + v.m[r * 4 + 1] * dc[1] + v.m[r * 4 + 2] * dc[2];
					if (fabs(atan2(d[0], -d[2])) * deg > kMaxAzDeg || fabs(asin(d[1])) * deg > kMaxElDeg - 2)
						continue;
					const double s = HitSphere(o, d, R), P[3] = {o[0] + s * d[0], o[1] + s * d[1], o[2] + s * d[2]};
					const double pn = sqrt(P[0] * P[0] + P[1] * P[1] + P[2] * P[2]), pd[3] = {P[0] / pn, P[1] / pn, P[2] / pn};
					const double truth = std::max(0.0, std::min(255.0, Texture(pd)));
					const double got = (out[(size_t)y * kW + x] >> 8) & 255;
					const double az = atan2(d[0], -d[2]) * deg;
					const bool nose = eye == 0 ? az > 25 : az < -25;
					if (!nose && (out[(size_t)y * kW + x] >> 8 & 255) != 0)
						eOwn += fabs(got - truth), nOwn++;
				}
			size_t kd = 0;
			for (const Run &run : cp.runs) {
				if (run.kind != Run::Dyn && run.kind != Run::Far)
					continue;
				for (uint32_t q = 0; q < run.n; q++) {
					const uint32_t p = run.first + q;
					const bool far = run.kind == Run::Far || cp.dyn.wOwn[kd + q] == 0;
					const int x = (int)(p % kW), y = (int)(p / kW);
					const double uu = (x - v.cx) / v.f, ww = (y - v.cy) / v.f, th = sqrt(uu * uu + ww * ww);
					const double dc[3] = {th > 1e-9 ? sin(th) * uu / th : 0, th > 1e-9 ? sin(th) * ww / th : 0, cos(th)};
					double d[3], o[3] = {v.m[3], v.m[7], v.m[11]};
					for (int r = 0; r < 3; r++)
						d[r] = v.m[r * 4] * dc[0] + v.m[r * 4 + 1] * dc[1] + v.m[r * 4 + 2] * dc[2];
					const double s = HitSphere(o, d, R), P[3] = {o[0] + s * d[0], o[1] + s * d[1], o[2] + s * d[2]};
					const double pn = sqrt(P[0] * P[0] + P[1] * P[1] + P[2] * P[2]), pd[3] = {P[0] / pn, P[1] / pn, P[2] / pn};
					const double truth = std::max(0.0, std::min(255.0, Texture(pd)));
					const double got = (out[p] >> 8) & 255;
					eAll += fabs(got - truth), nAll++;
					if (far)
						e0 += fabs(got - truth), n0++;
				}
				if (run.kind == Run::Dyn)
					kd += run.n;
			}
			printf("eye %d R %.2f %s: nose side %d px, mean |error| %.1f (%d px seen only by the other side: %.1f); own pixels %.1f; "
			       "lattice %.2f ms, render %.2f ms\n",
			       eye, R, withDepth ? "with depth   " : "fixed 3 m    ", nAll, nAll ? eAll / nAll : 0, n0, n0 ? e0 / n0 : 0,
			       nOwn ? eOwn / nOwn : 0, (t1 - t0) / 1e6, (t2 - t1) / 1e6);
		}
	}
	return 0;
}
