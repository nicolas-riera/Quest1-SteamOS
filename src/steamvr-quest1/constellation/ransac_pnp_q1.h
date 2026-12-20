// Quest1-SteamOS: ransac_pnp_pose (ransac_pnp.h) without OpenCV. thaytan's ransac_pnp.cpp calls OpenCV's
// solvePnPRansac (SQPnP) on the blobs labelled with this device's LEDs; the driver has no OpenCV, so the same is done
// here with the vendored Lambda Twist P3P: hypotheses from 3 labelled blobs (and the pose given in, the prior), the one
// with the most LEDs within 3 px kept, then refined by Gauss-Newton on its inliers (normalised image coordinates).
// Included by constellation_all.h, after the vendored files.
#pragma once

#include <algorithm>
#include <stdint.h>
#include <string.h>

#include "lambdatwist/lambdatwist_p3p.h"

namespace q1_constellation_c {

inline void QuatFromRowMajor(const double R[9], struct xrt_quat *q)
{
	const double tr = R[0] + R[4] + R[8];
	double w, x, y, z;
	if (tr > 0) {
		const double s = sqrt(tr + 1.0) * 2;
		w = 0.25 * s, x = (R[7] - R[5]) / s, y = (R[2] - R[6]) / s, z = (R[3] - R[1]) / s;
	} else if (R[0] > R[4] && R[0] > R[8]) {
		const double s = sqrt(1.0 + R[0] - R[4] - R[8]) * 2;
		w = (R[7] - R[5]) / s, x = 0.25 * s, y = (R[1] + R[3]) / s, z = (R[2] + R[6]) / s;
	} else if (R[4] > R[8]) {
		const double s = sqrt(1.0 + R[4] - R[0] - R[8]) * 2;
		w = (R[2] - R[6]) / s, x = (R[1] + R[3]) / s, y = 0.25 * s, z = (R[5] + R[7]) / s;
	} else {
		const double s = sqrt(1.0 + R[8] - R[0] - R[4]) * 2;
		w = (R[3] - R[1]) / s, x = (R[2] + R[6]) / s, y = (R[5] + R[7]) / s, z = 0.25 * s;
	}
	q->x = (float)x, q->y = (float)y, q->z = (float)z, q->w = (float)w;
	math_quat_normalize(q);
}

struct PnpPoint
{
	double X[3]; //!< the LED in the model
	double u, v; //!< its blob, normalised (x/z, y/z)
};

//! squared reprojection error (normalised units) of one point under a pose; huge when behind the camera
inline double PnpError2(const struct xrt_pose &P, const PnpPoint &p)
{
	struct xrt_vec3 x = {(float)p.X[0], (float)p.X[1], (float)p.X[2]}, c;
	math_pose_transform_point(&P, &x, &c);
	if (c.z <= 1e-4f)
		return 1e9;
	const double du = c.x / c.z - p.u, dv = c.y / c.z - p.v;
	return du * du + dv * dv;
}

//! Gauss-Newton on the points' normalised reprojection (rotation as a left perturbation, then translation)
inline void PnpRefine(struct xrt_pose &P, const PnpPoint *pts, const int *idx, int n)
{
	for (int it = 0; it < 8; it++) {
		double A[6][6] = {}, g[6] = {};
		for (int k = 0; k < n; k++) {
			const PnpPoint &p = pts[idx[k]];
			struct xrt_vec3 x = {(float)p.X[0], (float)p.X[1], (float)p.X[2]}, r;
			math_quat_rotate_vec3(&P.orientation, &x, &r); // R X
			const double cx = r.x + P.position.x, cy = r.y + P.position.y, cz = r.z + P.position.z;
			if (cz <= 1e-4)
				continue;
			const double iz = 1 / cz, ru = cx * iz - p.u, rv = cy * iz - p.v;
			// d(u)/dc = (1/z, 0, -x/z^2), d(v)/dc = (0, 1/z, -y/z^2); dc/dt = I; dc/dw = -[R X]x
			const double du[3] = {iz, 0, -cx * iz * iz}, dv[3] = {0, iz, -cy * iz * iz};
			double Ju[6], Jv[6];
			const double *d[2] = {du, dv};
			double *J[2] = {Ju, Jv};
			for (int a = 0; a < 2; a++) {
				// d/dw (w x RX) . d = (RX x d) . w
				J[a][0] = r.y * d[a][2] - r.z * d[a][1];
				J[a][1] = r.z * d[a][0] - r.x * d[a][2];
				J[a][2] = r.x * d[a][1] - r.y * d[a][0];
				J[a][3] = d[a][0], J[a][4] = d[a][1], J[a][5] = d[a][2];
			}
			for (int i = 0; i < 6; i++) {
				g[i] += Ju[i] * ru + Jv[i] * rv;
				for (int j = 0; j < 6; j++)
					A[i][j] += Ju[i] * Ju[j] + Jv[i] * Jv[j];
			}
		}
		for (int i = 0; i < 6; i++)
			A[i][i] += 1e-9 + 1e-4 * A[i][i];
		// solve A x = -g (Gaussian elimination with partial pivoting)
		double M[6][7];
		for (int i = 0; i < 6; i++) {
			for (int j = 0; j < 6; j++)
				M[i][j] = A[i][j];
			M[i][6] = -g[i];
		}
		bool ok = true;
		for (int c = 0; c < 6 && ok; c++) {
			int piv = c;
			for (int r2 = c + 1; r2 < 6; r2++)
				if (fabs(M[r2][c]) > fabs(M[piv][c]))
					piv = r2;
			if (fabs(M[piv][c]) < 1e-18) {
				ok = false;
				break;
			}
			for (int j = 0; j < 7; j++)
				std::swap(M[c][j], M[piv][j]);
			for (int r2 = 0; r2 < 6; r2++)
				if (r2 != c) {
					const double f = M[r2][c] / M[c][c];
					for (int j = c; j < 7; j++)
						M[r2][j] -= f * M[c][j];
				}
		}
		if (!ok)
			return;
		double x[6];
		for (int i = 0; i < 6; i++)
			x[i] = M[i][6] / M[i][i];
		const double ang = sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
		if (ang > 1e-12) {
			struct xrt_vec3 axis = {(float)(x[0] / ang), (float)(x[1] / ang), (float)(x[2] / ang)};
			struct xrt_quat dq;
			math_quat_from_angle_vector((float)ang, &axis, &dq);
			P.orientation = m_quat_mul(dq, P.orientation);
			math_quat_normalize(&P.orientation);
		}
		P.position.x += (float)x[3], P.position.y += (float)x[4], P.position.z += (float)x[5];
		if (ang + fabs(x[3]) + fabs(x[4]) + fabs(x[5]) < 1e-9)
			break;
	}
}

} // namespace q1_constellation_c

bool
ransac_pnp_pose(struct xrt_pose *pose,
                struct blob *blobs,
                int num_blobs,
                struct t_constellation_led_model *leds_model,
                struct camera_model *calib,
                int *num_leds_out,
                int *num_inliers)
{
	using namespace q1_constellation_c;
	PnpPoint pts[64];
	int n = 0;
	uint64_t taken = 0;
	for (int i = 0; i < num_blobs && n < 64; i++) {
		const int led_id = blobs[i].led_id;
		if (LED_OBJECT_ID(led_id) != leds_model->id)
			continue; // unlabelled, or another device's
		const int l = LED_LOCAL_ID(led_id);
		if (l >= leds_model->num_leds || l >= 64 || (taken & (1ull << l)))
			continue;
		taken |= 1ull << l;
		float u, v;
		if (!t_camera_models_undistort(&calib->calib, blobs[i].x, blobs[i].y, &u, &v))
			continue;
		const struct t_constellation_led &led = leds_model->leds[l];
		pts[n].X[0] = led.pos.x, pts[n].X[1] = led.pos.y, pts[n].X[2] = led.pos.z;
		pts[n].u = u, pts[n].v = v;
		n++;
	}
	if (num_leds_out)
		*num_leds_out = n;
	if (n < 4)
		return false;

	const double thr2 = (3.0 / calib->calib.fx) * (3.0 / calib->calib.fx); // 3 px, as thaytan's
	int bestIdx[64], bestN = 0;
	struct xrt_pose best = *pose;
	auto score = [&](const struct xrt_pose &P, int *idx) {
		int c = 0;
		for (int k = 0; k < n; k++)
			if (PnpError2(P, pts[k]) < thr2)
				idx[c++] = k;
		return c;
	};
	bestN = score(best, bestIdx); // the prior itself
	uint32_t seed = 0x9e3779b9u ^ (uint32_t)n;
	auto rnd = [&](int m) {
		seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
		return (int)(seed % (uint32_t)m);
	};
	int idx[64];
	for (int it = 0; it < 100 && bestN < n; it++) {
		int a = rnd(n), b = rnd(n), c = rnd(n);
		if (a == b || a == c || b == c)
			continue;
		const double ya[3] = {pts[a].u, pts[a].v, 1}, yb[3] = {pts[b].u, pts[b].v, 1}, yc[3] = {pts[c].u, pts[c].v, 1};
		double Rs[4][9], Ts[4][3];
		const int valid = lambdatwist_p3p(ya, yb, yc, pts[a].X, pts[b].X, pts[c].X, Rs, Ts);
		for (int s = 0; s < valid; s++) {
			struct xrt_pose P;
			QuatFromRowMajor(Rs[s], &P.orientation);
			P.position.x = (float)Ts[s][0], P.position.y = (float)Ts[s][1], P.position.z = (float)Ts[s][2];
			if (P.position.z < 0.05f || P.position.z > 15)
				continue;
			const int cnt = score(P, idx);
			if (cnt > bestN) {
				bestN = cnt, best = P;
				memcpy(bestIdx, idx, sizeof(int) * cnt);
			}
		}
	}
	if (bestN < 4)
		return false;
	// refine on the inliers, take the inliers again, refine once more
	PnpRefine(best, pts, bestIdx, bestN);
	const int again = score(best, idx);
	if (again >= bestN) {
		bestN = again;
		PnpRefine(best, pts, idx, bestN);
	}
	if (num_inliers)
		*num_inliers = bestN;
	*pose = best;
	return true;
}
