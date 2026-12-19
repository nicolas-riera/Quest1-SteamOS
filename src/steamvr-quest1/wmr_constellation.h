// wmr_constellation.h: the WMR controllers tracked by thaytan's constellation tracker (Jan Schmidt's, from OpenHMD's
// Rift tracking, in his Monado branch dev-constellation-controller-tracking; vendored in constellation/, NOTICE.md)
// with the Quest's cameras, head pose and IMU prediction (docs/wmr-controllers.md, "thaytan's constellation tracker").
//
// Per frame set and controller, as his t_constellation_tracking.c does it, camera by camera:
//  1. the prior pose (the position filter's prediction, the IMU's orientation with the heading and tilt the LEDs
//     taught) scored against the blobs (pose_metrics: LEDs within their projected size of a blob);
//  2. the last pose seen, the same way;
//  3. the blobs still labelled with this controller's LEDs: blobwatch follows each blob from frame set to frame set in
//     the image and keeps its LED's label, so a prediction gone wrong does not lose the LEDs; a pose from them by
//     RANSAC over P3P (ransac_pnp_q1.h);
//  4. else a correspondence search (P3P on groups of neighbouring blobs and LEDs, checked against the IMU's gravity),
//     shallow then deep. His runs on another thread; here synchronously, one controller per frame set.
// A pose found has its blobs labelled for the next frame set, and is refined by RANSAC PnP on them.
//
// Pure logic over wmr_optical.h and the vendored C: test_wmr_constellation.cpp and tools/headset-dev/wmr_replay.cpp.
#pragma once

#include <map>
#include <vector>

#include "wmr_track.h"

#include "constellation/constellation_all.h"

namespace q1opt {

//! world <-> Monado pose (quaternion x y z w)
inline struct xrt_pose ToXrt(const M3 &R, const V3 &p)
{
	const double m[9] = {R.m[0][0], R.m[0][1], R.m[0][2], R.m[1][0], R.m[1][1], R.m[1][2], R.m[2][0], R.m[2][1], R.m[2][2]};
	struct xrt_pose P;
	q1_constellation_c::QuatFromRowMajor(m, &P.orientation);
	P.position = {(float)p.x, (float)p.y, (float)p.z};
	return P;
}
inline void FromXrt(const struct xrt_pose &P, M3 &R, V3 &p)
{
	const struct xrt_quat &q = P.orientation;
	const double w = q.w, x = q.x, y = q.y, z = q.z;
	R.m[0][0] = 1 - 2 * (y * y + z * z), R.m[0][1] = 2 * (x * y - w * z), R.m[0][2] = 2 * (x * z + w * y);
	R.m[1][0] = 2 * (x * y + w * z), R.m[1][1] = 1 - 2 * (x * x + z * z), R.m[1][2] = 2 * (y * z - w * x);
	R.m[2][0] = 2 * (x * z - w * y), R.m[2][1] = 2 * (y * z + w * x), R.m[2][2] = 1 - 2 * (x * x + y * y);
	p = V3(P.position.x, P.position.y, P.position.z);
}

namespace constellation_detail {

//! the Quest's fisheye behind t_camera_models.h: any direction in front of the lens projects (outside the image too)
inline bool Project(const void *ctx, float x, float y, float z, float *px, float *py)
{
	const Camera &c = *(const Camera *)ctx;
	const double r = sqrt((double)x * x + (double)y * y), th = atan2(r, (double)z);
	if (th > 1.5) // past the lens' field: far outside the image
		return *px = -1e4f, *py = -1e4f, true;
	double t2 = th * th, poly = 1, tp = 1;
	for (int i = 0; i < 6; i++) {
		tp *= t2;
		poly += c.k[i] * tp;
	}
	const double thd = th * poly, u = r > 1e-12 ? thd * x / r : 0, v = r > 1e-12 ? thd * y / r : 0, r2 = u * u + v * v;
	const double ut = u + 2 * c.p[0] * u * v + c.p[1] * (r2 + 2 * u * u), vt = v + 2 * c.p[1] * u * v + c.p[0] * (r2 + 2 * v * v);
	*px = (float)(c.f * ut + c.cx), *py = (float)(c.f * vt + c.cy);
	return true;
}
inline bool Undistort(const void *ctx, float px, float py, float *nx, float *ny)
{
	const V3 d = ((const Camera *)ctx)->Unproject(px, py);
	if (d.z < 0.05)
		return false;
	*nx = (float)(d.x / d.z), *ny = (float)(d.y / d.z);
	return true;
}

//! thaytan's WMR controller ring (wmr_controller_base.c): a conical frustum, in the controller's WMR axes
const double kRingHeight = 0.02194146618190565, kRingTopRadius = 0.11277887330599087 / 2,
             kRingBottomRadius = 0.09375531956362483 / 2;

inline bool FrustumHit(V3 o, V3 d, V3 base, V3 axis, double h, double r1, double r2)
{
	const double k = (r1 - r2) / h, k2 = k * k, coneH = r1 / k;
	const V3 apex = base - axis * coneH, dp = o - apex;
	const double dv = d.Dot(axis), pv = dp.Dot(axis);
	const double a = d.Dot(d) - (1 + k2) * dv * dv, b = 2 * (d.Dot(dp) - (1 + k2) * dv * pv),
	             c = dp.Dot(dp) - (1 + k2) * pv * pv;
	double disc = b * b - 4 * a * c;
	if (disc < -1e-6)
		return false;
	disc = std::max(0.0, disc);
	const double t0 = (-b - sqrt(disc)) / (2 * a), t1 = (-b + sqrt(disc)) / (2 * a), t = t0 > 0 ? t0 : t1;
	if (t < 0)
		return false;
	const double u = (o + d * t - base).Dot(axis);
	return u >= 0 && u <= h;
}

//! thaytan's wmr_controller_base_check_led_visibility: an LED facing the ring's axis is hidden when the line to the
//! camera crosses the ring. Our LED model is in OpenXR axes (y, z of WMR's negated): turned back first.
inline bool LedVisible(struct t_constellation_led_model *m, size_t i, struct xrt_vec3 T_obj_cam)
{
	const struct t_constellation_led &l = m->leds[i];
	const V3 pos(l.pos.x, -l.pos.y, -l.pos.z), dir(l.dir.x, -l.dir.y, -l.dir.z), cam(T_obj_cam.x, -T_obj_cam.y, -T_obj_cam.z);
	const V3 flat = V3(dir.x, dir.y, 0).Unit(), toAxis = V3(-pos.x, -pos.y, 0).Unit();
	const double away = fabs(acos(std::max(-1.0, std::min(1.0, toAxis.Dot(flat)))));
	if (away < 30 * M_PI / 180 &&
	    FrustumHit(pos, (cam - pos).Unit(), V3(0, 0, kRingHeight / 2), V3(0, 0, -1), kRingHeight, kRingTopRadius,
	               kRingBottomRadius))
		return false;
	return true;
}

inline float Weight(float cosAngle) { return (float)LedVisibility(cosAngle); }

} // namespace constellation_detail

class ConstellationTracker
{
public:
	//! the LED's radius for pose_metrics (a blob within that many projected pixels of an LED matches it): thaytan's 3 mm
	double ledRadiusMm = 3;
	//! but not under this many pixels: at the Quest's ~191 px per radian a 3 mm LED is 0.6-1.2 px at 0.5-1 m, and its
	//! blob 3.5-5 px wide (2026-12-19, tonight's recording: the prior matched under 3 blobs in 10048 of 10659 tries)
	double minMatchPx = 2;
	//! weigh the LEDs a pose's score expects by how likely each shows at its angle (wmr_optical.h, LedVisibility);
	//! thaytan's counts every LED within 82 degrees of facing a camera as one
	bool weighVisibility = true;
	//! the prior's tolerance (his MIN_POS_ERROR, MIN_ROT_ERROR)
	double priorPosM = 0.10, priorRotRad = 30 * M_PI / 180;
	//! tilt taught by the LEDs (Tracker::LearnTilt): this share of each fix's difference from the IMU's tilt
	double tiltLearnRate = 0.1, tiltLearnMax = 0.15;
	int tiltLearnMinInliers = 8;
	//! a fix older than this is not tracked from without the position filter
	int64_t keepNs = 300000000;
	double predMaxSigma = 0.05;
	//! a search's pose this close to the other controller is refused (Tracker::otherM)
	double otherM = 0.08;
	int64_t otherNs = 500000000;
	static const uint8_t kAvoidObject = 0xfe; //!< the label of the Touch controllers' blobs

	~ConstellationTracker()
	{
		for (auto &kv : cams) {
			blobwatch_free(kv.second.bw);
			correspondence_search_free(kv.second.cs);
		}
		for (int h = 0; h < 2; h++)
			FreeModel(h);
	}

	//! A frame set's blobs to blobwatch, camera by camera (each blob keeps the LED label of the one it follows), the
	//! Touch controllers' labelled as another object's. Step does it; HybridTracker calls it before the other tracker.
	void Prepare(std::vector<View> &views, const std::vector<Avoid> &avoid)
	{
		// blobs to blobwatch, camera by camera; the Touch controllers' labelled as another object's
		vc.assign(views.size(), nullptr);
		obs.assign(views.size(), nullptr);
		camWorld.assign(views.size(), xrt_pose());
		worldCam.assign(views.size(), xrt_pose());
		gravity.assign(views.size(), xrt_vec3());
		for (size_t v = 0; v < views.size(); v++) {
			View &vw = views[v];
			vw.owner.assign(vw.rays.size(), -1);
			if (!vw.cam)
				continue;
			Cam &c = CamFor(vw.cam);
			vc[v] = &c;
			std::vector<struct blob> bl(vw.blobs.size());
			for (size_t b = 0; b < vw.blobs.size(); b++) {
				const Blob &s = vw.blobs[b];
				struct blob &d = bl[b];
				memset(&d, 0, sizeof(d));
				d.x = (float)s.x, d.y = (float)s.y;
				const int side = std::max(1, (int)ceil(sqrt((double)s.area)));
				d.width = d.height = (uint16_t)side;
				d.area = (uint32_t)s.area;
				d.brightness = (uint8_t)std::min(255, s.peak);
			}
			if (c.last)
				blobwatch_release_observation(c.bw, c.last);
			blobwatch_process_blobs(c.bw, bl.data(), (int)bl.size(), &obs[v]);
			c.last = obs[v];
			worldCam[v] = ToXrt(vw.worldFromCam, vw.centre);
			math_pose_invert(&worldCam[v], &camWorld[v]);
			const struct xrt_vec3 down = {0, -1, 0};
			math_quat_rotate_vec3(&camWorld[v].orientation, &down, &gravity[v]);
			for (const Avoid &a : avoid)
				for (size_t b = 0; b < vw.rays.size() && b < (size_t)obs[v]->num_blobs; b++) {
					const V3 to = a.p - vw.centre;
					const double along = to.Dot(vw.rays[b]);
					if (along > 0 && (to - vw.rays[b] * along).Norm() < a.radius) {
						obs[v]->blobs[b].led_id = LED_MAKE_ID(kAvoidObject, 0);
						vw.owner[b] = Tracker::kAvoided;
					}
				}
		}
	}

	//! A pose found otherwise (HybridTracker: the other tracker's fix): its blobs labelled with its LEDs, camera by camera,
	//! for the next frame sets, and it is the last pose seen.
	void Label(int h, const std::vector<Led> &leds, const Pose &P, std::vector<View> &views)
	{
		Model(h, leds);
		const struct xrt_pose w = ToXrt(P.R, P.p);
		for (size_t v = 0; v < views.size(); v++) {
			if (!vc[v] || !obs[v] || !obs[v]->num_blobs)
				continue;
			struct xrt_pose camObj;
			math_pose_transform(&camWorld[v], &w, &camObj);
			MarkBlobs(h, (int)v, camObj);
		}
		lastSeen[h] = w;
		haveLastSeen[h] = true;
	}

	//! The blobs of this frame set still labelled with one of this controller's LEDs, in every camera
	void Labelled(int h, std::vector<Match> &out) const
	{
		out.clear();
		for (size_t v = 0; v < obs.size(); v++)
			if (obs[v])
				for (int b = 0; b < obs[v]->num_blobs; b++) {
					const uint16_t id = obs[v]->blobs[b].led_id;
					if (id != LED_INVALID_ID && LED_OBJECT_ID(id) == h)
						out.push_back(Match{(int)v, b, (int)LED_LOCAL_ID(id)});
				}
	}

	//! A controller the other tracker lost: from its blobs still labelled (RANSAC PnP), or the last pose seen.
	//! True with the pose in the world and the LEDs it matched.
	bool Recover(int h, const HandInput &hi, const M3 &priorR, const V3 &priorP, std::vector<View> &views, Pose &out,
	             int &matched, double &rmsPx)
	{
		if (!hi.connected || hi.leds.size() < 4)
			return false;
		Model(h, hi.leds);
		const struct xrt_pose priorW = ToXrt(priorR, priorP);
		const Found f = FastMatch(h, views, vc, obs, camWorld, worldCam, priorW, false);
		if (!f.ok)
			return false;
		FromXrt(f.worldObj, out.R, out.p);
		matched = f.score.matched_blobs;
		rmsPx = matched ? sqrt(f.score.reprojection_error / matched) : 0;
		lastSeen[h] = f.worldObj;
		method[h] = f.method;
		return true;
	}

	int Step(std::vector<View> &views, const HandInput in[2], int64_t captureNs,
	         const std::vector<Avoid> &avoid = std::vector<Avoid>())
	{
		Prepare(views, avoid);
		int found = 0;
		bool searched = false;
		for (int pass = 0; pass < 2; pass++)
			for (int hh = 0; hh < 2; hh++) {
				const int h = (hh + searchTurn) & 1;
				const HandInput &hi = in[h];
				if (!hi.connected || hi.leds.size() < 4) {
					fix[h].valid = false;
					continue;
				}
				const bool tracking = Tracking(h, hi, captureNs);
				if (tracking != (pass == 0))
					continue;
				Model(h, hi.leds);
				const M3 imuC = tiltCorr[h] * hi.imu;
				Pose prior;
				prior.R = RotY(heading[h]) * imuC;
				prior.p = Predicted(h, hi, captureNs);
				const struct xrt_pose priorW = ToXrt(prior.R, prior.p);
				triedTracking[h] = tracking;
				tried[h] = Result();
				Found f;
				if (tracking || haveHeading[h]) {
					f = FastMatch(h, views, vc, obs, camWorld, worldCam, priorW, tracking);
				}
				if (!f.ok && !tracking) {
					if (searched || hi.noSearch)
						continue;
					searched = true;
					f = Search(h, views, vc, obs, camWorld, worldCam, gravity, priorW);
					if (f.ok && hi.havePred && hi.predSigma < 0.15 && (f.p - hi.predP).Norm() > 3 * hi.predSigma + 0.05)
						f.ok = false;
					if (f.ok && NearOther(h, in, f.p, captureNs))
						f.ok = false;
				}
				if (f.ok && tracking && fix[1 - h].valid && fix[1 - h].captureNs == captureNs &&
				    (fix[1 - h].pose.p - f.p).Norm() < otherM)
					f.ok = false;
				tried[h].ok = f.ok;
				if (!f.ok) {
					if (captureNs - fix[h].captureNs >= keepNs && !(hi.havePred && hi.predSigma < predMaxSigma))
						fix[h].valid = false;
					continue;
				}
				Take(h, f, views, obs, imuC, captureNs, tracking);
				found++;
			}
		searchTurn ^= 1;
		return found;
	}

	const HandFix &Fix(int hand) const { return fix[hand]; }
	const Result &LastTry(int hand) const { return tried[hand]; }
	bool LastTryTracked(int hand) const { return triedTracking[hand]; }
	bool Heading(int hand, double &h) const
	{
		h = heading[hand];
		return haveHeading[hand];
	}
	const M3 &TiltCorrection(int hand) const { return tiltCorr[hand]; }
	void Forget(int hand)
	{
		fix[hand] = HandFix();
		haveHeading[hand] = haveLastSeen[hand] = false;
		tiltCorr[hand] = M3();
	}
	//! how the last fix of a hand was found: 0 prior, 1 last seen, 2 labelled blobs, 3 search
	int LastMethod(int hand) const { return method[hand]; }

private:
	struct Cam
	{
		blobwatch *bw = nullptr;
		struct camera_model model;
		struct correspondence_search *cs = nullptr;
		blobservation *last = nullptr;
	};
	struct Found
	{
		bool ok = false;
		int view = -1;
		struct xrt_pose camObj;  //!< in that camera
		struct xrt_pose worldObj;
		V3 p;
		struct pose_metrics score;
		int method = 0;
	};

	Cam &CamFor(const Camera *c)
	{
		auto it = cams.find(c);
		if (it != cams.end())
			return it->second;
		Cam &n = cams[c];
		n.bw = blobwatch_new(64, 64); // the driver's FindBlobs already thresholded at 64
		n.model.width = c->w, n.model.height = c->h;
		n.model.calib.fx = n.model.calib.fy = (float)c->f;
		n.model.calib.ctx = c;
		n.model.calib.project = constellation_detail::Project;
		n.model.calib.undistort = constellation_detail::Undistort;
		n.cs = correspondence_search_new(&n.model);
		return n;
	}

	void FreeModel(int h)
	{
		if (search[h])
			t_constellation_search_model_free(search[h]);
		search[h] = nullptr;
		if (model[h].leds)
			free(model[h].leds), free(model[h].bounding_points);
		model[h].leds = nullptr, model[h].bounding_points = nullptr;
	}

	void Model(int h, const std::vector<Led> &leds)
	{
		if (search[h] && modelLeds[h] == leds.size())
			return;
		FreeModel(h);
		struct t_constellation_led_model &m = model[h];
		t_constellation_led_model_init((uint8_t)h, nullptr, &m, (uint8_t)std::min<size_t>(leds.size(), 64), 8);
		m.check_led_visibility = constellation_detail::LedVisible;
		m.visibility_weight = weighVisibility ? constellation_detail::Weight : nullptr;
		m.min_match_radius_px = (float)minMatchPx;
		for (int i = 0; i < m.num_leds; i++) {
			m.leds[i].id = (uint8_t)i;
			m.leds[i].pos = {(float)leds[i].pos.x, (float)leds[i].pos.y, (float)leds[i].pos.z};
			m.leds[i].dir = {(float)leds[i].normal.x, (float)leds[i].normal.y, (float)leds[i].normal.z};
			m.leds[i].radius_mm = (float)ledRadiusMm;
		}
		// thaytan's bounding box of the controller (WMR axes), y and z negated into ours
		using namespace constellation_detail;
		const double back = -(0.150 - kRingHeight / 2), base = 0.070 / 2, t = kRingTopRadius;
		const double pts[8][3] = {{t, t, kRingHeight / 2},     {-t, t, kRingHeight / 2},  {t, -t, kRingHeight / 2},
		                          {-t, -t, kRingHeight / 2},   {base, base, back},       {-base, base, back},
		                          {base, -base, back},         {-base, -base, back}};
		for (int i = 0; i < 8; i++)
			m.bounding_points[i].pos = {(float)pts[i][0], (float)-pts[i][1], (float)-pts[i][2]};
		search[h] = t_constellation_search_model_new(&m);
		modelLeds[h] = leds.size();
	}

	bool Tracking(int h, const HandInput &in, int64_t captureNs) const
	{
		if (!haveHeading[h])
			return false;
		if (in.havePred && in.predSigma < predMaxSigma)
			return true;
		return fix[h].valid && captureNs - fix[h].captureNs < keepNs;
	}
	V3 Predicted(int h, const HandInput &in, int64_t captureNs) const
	{
		if (in.havePred)
			return in.predP;
		const HandFix &f = fix[h];
		return f.pose.p + f.velocity * ((captureNs - f.captureNs) * 1e-9);
	}
	bool NearOther(int hand, const HandInput in[2], const V3 &p, int64_t captureNs) const
	{
		const int o = 1 - hand;
		if (!in[o].connected)
			return false;
		if (fix[o].valid && captureNs - fix[o].captureNs < otherNs && (fix[o].pose.p - p).Norm() < otherM)
			return true;
		return in[o].havePred && in[o].predSigma < 0.05 && (in[o].predP - p).Norm() < otherM;
	}

	//! thaytan's device_try_global_pose, device_try_recover_pose: the prior, the last pose seen, the labelled blobs
	Found FastMatch(int h, std::vector<View> &views, const std::vector<Cam *> &vc, const std::vector<blobservation *> &obs,
	                const std::vector<struct xrt_pose> &camWorld, const std::vector<struct xrt_pose> &worldCam,
	                const struct xrt_pose &priorW, bool tracking)
	{
		Found f;
		const struct xrt_vec3 posErr = {(float)priorPosM, (float)priorPosM, (float)priorPosM},
		                      rotErr = {(float)priorRotRad, (float)priorRotRad, (float)priorRotRad};
		const struct xrt_pose cands[2] = {priorW, lastSeen[h]};
		for (int c = 0; c < 2 && !f.ok; c++) {
			if (c == 1 && !haveLastSeen[h])
				break;
			if (c == 0 && !tracking)
				continue; // no position for the prior yet
			for (size_t v = 0; v < views.size() && !f.ok; v++) {
				if (!vc[v] || !obs[v] || !obs[v]->num_blobs)
					continue;
				struct xrt_pose camObj, camPrior;
				math_pose_transform(&camWorld[v], &cands[c], &camObj);
				math_pose_transform(&camWorld[v], &priorW, &camPrior);
				struct pose_metrics s;
				pose_metrics_evaluate_pose_with_prior(&s, &camObj, false, &camPrior, &posErr, &rotErr, obs[v]->blobs,
				                                      obs[v]->num_blobs, &model[h], &vc[v]->model, nullptr);
				if (POSE_HAS_FLAGS(&s, POSE_MATCH_GOOD | POSE_MATCH_LED_IDS))
					f = Submit(h, (int)v, camObj, vc, obs, worldCam, c);
			}
		}
		for (size_t v = 0; v < views.size() && !f.ok; v++) {
			if (!vc[v] || !obs[v] || !obs[v]->num_blobs)
				continue;
			int labelled = 0;
			for (int b = 0; b < obs[v]->num_blobs; b++)
				labelled += LED_OBJECT_ID(obs[v]->blobs[b].led_id) == h;
			if (labelled < 4)
				continue;
			struct xrt_pose camPrior, camObj;
			math_pose_transform(&camWorld[v], &priorW, &camPrior);
			camObj = camPrior;
			if (!ransac_pnp_pose(&camObj, obs[v]->blobs, obs[v]->num_blobs, &model[h], &vc[v]->model, nullptr, nullptr))
				continue;
			struct pose_metrics s;
			pose_metrics_evaluate_pose_with_prior(&s, &camObj, true, &camPrior, &posErr, &rotErr, obs[v]->blobs,
			                                      obs[v]->num_blobs, &model[h], &vc[v]->model, nullptr);
			if (POSE_HAS_FLAGS(&s, POSE_MATCH_GOOD))
				f = Submit(h, (int)v, camObj, vc, obs, worldCam, 2);
		}
		return f;
	}

	//! thaytan's long analysis: the correspondence search, shallow then deep, camera by camera
	Found Search(int h, std::vector<View> &views, const std::vector<Cam *> &vc, const std::vector<blobservation *> &obs,
	             const std::vector<struct xrt_pose> &camWorld, const std::vector<struct xrt_pose> &worldCam,
	             std::vector<struct xrt_vec3> &gravity, const struct xrt_pose &priorW)
	{
		Found f;
		struct xrt_vec3 posErr = {(float)priorPosM, (float)priorPosM, (float)priorPosM},
		                rotErr = {(float)priorRotRad, (float)priorRotRad, (float)priorRotRad};
		for (size_t v = 0; v < views.size() && !f.ok; v++) {
			if (!vc[v] || !obs[v] || obs[v]->num_blobs < 4)
				continue;
			correspondence_search_set_blobs(vc[v]->cs, obs[v]->blobs, obs[v]->num_blobs);
			for (int pass = 0; pass < 2 && !f.ok; pass++) {
				int flags = CS_FLAG_STOP_FOR_STRONG_MATCH | CS_FLAG_HAVE_POSE_PRIOR | CS_FLAG_MATCH_GRAVITY |
				            (pass == 0 ? CS_FLAG_SHALLOW_SEARCH : CS_FLAG_DEEP_SEARCH);
				struct xrt_pose camObj;
				math_pose_transform(&camWorld[v], &priorW, &camObj);
				struct pose_metrics s;
				if (correspondence_search_find_one_pose(vc[v]->cs, search[h], (enum correspondence_search_flags)flags,
				                                        &camObj, &posErr, &rotErr, &gravity[v], (float)priorRotRad, &s))
					f = Submit(h, (int)v, camObj, vc, obs, worldCam, 3);
			}
		}
		return f;
	}

	//! thaytan's mark_matching_blobs: this device's labels cleared in a camera's blobs, those the pose matches labelled
	void MarkBlobs(int h, int v, struct xrt_pose camObj)
	{
		struct pose_metrics_blob_match_info mi;
		pose_metrics_match_pose_to_blobs(&camObj, obs[v]->blobs, obs[v]->num_blobs, &model[h], &vc[v]->model, &mi);
		for (int b = 0; b < obs[v]->num_blobs; b++) {
			struct blob &bb = obs[v]->blobs[b];
			if (LED_OBJECT_ID(bb.led_id) != h)
				continue;
			if (bb.led_id != LED_INVALID_ID)
				bb.prev_led_id = bb.led_id;
			bb.led_id = LED_INVALID_ID;
		}
		for (int i = 0; i < mi.num_visible_leds; i++)
			if (mi.visible_leds[i].matched_blob)
				mi.visible_leds[i].matched_blob->led_id = LED_MAKE_ID(h, mi.visible_leds[i].led->id);
		blobwatch_update_labels(vc[v]->bw, obs[v], (uint8_t)h);
	}

	//! thaytan's submit_device_pose: the pose's blobs labelled, the pose refined by RANSAC PnP on them
	Found Submit(int h, int v, struct xrt_pose camObj, const std::vector<Cam *> &vc,
	             const std::vector<blobservation *> &obs, const std::vector<struct xrt_pose> &worldCam, int how)
	{
		Found f;
		MarkBlobs(h, v, camObj);
		struct xrt_pose refined = camObj;
		if (ransac_pnp_pose(&refined, obs[v]->blobs, obs[v]->num_blobs, &model[h], &vc[v]->model, nullptr, nullptr))
			camObj = refined;
		f.ok = true, f.view = v, f.camObj = camObj, f.method = how;
		math_pose_transform(&worldCam[v], &camObj, &f.worldObj);
		f.p = V3(f.worldObj.position.x, f.worldObj.position.y, f.worldObj.position.z);
		pose_metrics_evaluate_pose(&f.score, &camObj, obs[v]->blobs, obs[v]->num_blobs, &model[h], &vc[v]->model, nullptr);
		return f;
	}

	void Take(int h, const Found &fd, std::vector<View> &views, const std::vector<blobservation *> &obs, const M3 &imuC,
	          int64_t captureNs, bool tracking)
	{
		HandFix &f = fix[h];
		Pose P;
		FromXrt(fd.worldObj, P.R, P.p);
		// the blobs this pose matched, for the statistics and the pulse (and View::owner)
		double peak = 0;
		int n = 0;
		const View &vw = views[fd.view];
		for (int b = 0; b < obs[fd.view]->num_blobs && b < (int)vw.blobs.size(); b++)
			if (LED_OBJECT_ID(obs[fd.view]->blobs[b].led_id) == h) {
				views[fd.view].owner[b] = h;
				peak += vw.blobs[b].peak, n++;
			}
		if (tracking && f.valid) {
			const double dt = (captureNs - f.captureNs) * 1e-9;
			if (dt > 1e-3)
				f.velocity = f.velocity + ((P.p - f.pose.p) * (1 / dt) - f.velocity) * 0.5;
		} else {
			f.velocity = V3();
		}
		// the tilt the LEDs teach the IMU (the pose is the LEDs' own: no prior in it)
		const M3 hy = RotY(YawBetween(P.R, imuC));
		if (fd.score.matched_blobs >= tiltLearnMinInliers) {
			const M3 E = hy.T() * P.R * imuC.T();
			const V3 e(0.5 * (E.m[2][1] - E.m[1][2]), 0.5 * (E.m[0][2] - E.m[2][0]), 0.5 * (E.m[1][0] - E.m[0][1]));
			if (e.Norm() < tiltLearnMax)
				tiltCorr[h] = Exp(V3(e.x, 0, e.z) * tiltLearnRate) * tiltCorr[h];
		}
		f.valid = true;
		f.searched = fd.method == 3;
		f.captureNs = captureNs;
		f.pose = P;
		f.heading = YawBetween(P.R, imuC);
		f.inliers = fd.score.matched_blobs;
		f.rmsPx = fd.score.matched_blobs ? sqrt(fd.score.reprojection_error / fd.score.matched_blobs) : 0;
		f.peak = n ? peak / n : 0;
		f.brightness = 0;
		f.distance = (P.p - vw.centre).Norm();
		heading[h] = f.heading;
		haveHeading[h] = true;
		lastSeen[h] = fd.worldObj;
		haveLastSeen[h] = true;
		method[h] = fd.method;
		tried[h].ok = true;
		tried[h].pose = P;
		tried[h].inliers = fd.score.matched_blobs;
		tried[h].expected = fd.score.visible_leds;
		tried[h].likely = fd.score.visible_leds;
		tried[h].rmsPx = f.rmsPx;
	}

	std::map<const Camera *, Cam> cams;
	// the frame set being processed (Prepare)
	std::vector<Cam *> vc;
	std::vector<blobservation *> obs;
	std::vector<struct xrt_pose> camWorld, worldCam;
	std::vector<struct xrt_vec3> gravity;
	struct t_constellation_led_model model[2] = {};
	struct t_constellation_search_model *search[2] = {};
	size_t modelLeds[2] = {};
	HandFix fix[2];
	Result tried[2];
	bool triedTracking[2] = {};
	double heading[2] = {};
	bool haveHeading[2] = {};
	struct xrt_pose lastSeen[2] = {};
	bool haveLastSeen[2] = {};
	M3 tiltCorr[2];
	int method[2] = {};
	int searchTurn = 0;
};

//! The tracker of wmr_track.h first (it holds a controller well while its prediction is right), and for a controller
//! it loses, thaytan's recovery: its blobs, followed by blobwatch from frame set to frame set, still carry the labels
//! of the LEDs the last fixes matched, and a pose comes from them by RANSAC PnP, wherever the prediction went
//! (2026-12-19, recording of the user moving standing: the lost frame sets had the blobs 35-40 px from the prediction,
//! 15-25 px further each frame set). Every fix labels its blobs for the next frame sets.
class HybridTracker
{
public:
	Tracker old;
	ConstellationTracker cst;
	int recovered = 0, fromLabels = 0; //!< fixes recovered (statistics), of which from the labels in every camera
	int minLabels = 3;                 //!< labelled blobs, all cameras, for a position from them
	int overridden = 0;                //!< fixes replaced by the labels' pose (statistics)
	double overrideM = 0.02;           //!< a fix this far from the labels' pose is replaced by it
	//! 1 the pose from the labels, 2 thaytan's own recovery after it (RANSAC PnP in one camera), 4 the labels' check of a
	//! fix. 2 is off: five recordings replayed (frame sets found / fixes over 1 m from the head / refused by the IMU),
	//! 13960 / 200 / 739 with it, 14014 / 81 / 669 without; worn, with the controllers out of view it held a pose that
	//! explained the 1-2 LEDs it expected (725 fixes in 30 s, 2026-12-19) until held to ours' rules.
	int parts = 5;
	std::vector<Match> labels;

	int Step(std::vector<View> &views, const HandInput in[2], int64_t captureNs,
	         const std::vector<Avoid> &avoid = std::vector<Avoid>())
	{
		cst.Prepare(views, avoid);
		HandFix before[2];
		double beforeHd[2] = {};
		for (int h = 0; h < 2; h++)
			before[h] = old.Fix(h), old.Heading(h, beforeHd[h]);
		int n = old.Step(views, in, captureNs, avoid);
		for (int h = 0; h < 2; h++) {
			if (!in[h].connected || in[h].leds.size() < 4)
				continue;
			const HandFix &f = old.Fix(h);
			double hd;
			if (f.valid && f.captureNs == captureNs) {
				// thaytan's LED identity check: a fix that puts the controller elsewhere than its blobs' labels say, the
				// ring fitted a few LEDs along from a wrong prediction (TestHybridRecovers: 5-6 cm off, every frame set),
				// gives way to the pose from the labels when that one explains as many LEDs
				const M3 priorR = RotY(beforeHd[h]) * old.TiltCorrection(h) * in[h].imu;
				const Result rl = before[h].valid && (parts & 4) ? FromLabels(h, in[h], priorR, views) : Result();
				if (rl.ok && old.InReach(views, rl.pose.p) && !OnTouch(avoid, rl.pose.p) && (rl.pose.p - f.pose.p).Norm() > overrideM && rl.inliers >= f.inliers) {
					old.Restore(h, before[h], beforeHd[h]);
					old.Accept(h, rl, views, in[h].imu, captureNs);
					overridden++;
				}
				cst.Label(h, in[h].leds, old.Fix(h).pose, views);
				continue;
			}
			if (!old.Heading(h, hd))
				continue; // never found yet: the search's
			const M3 priorR = RotY(hd) * old.TiltCorrection(h) * in[h].imu;
			const V3 priorP = in[h].havePred ? in[h].predP : f.pose.p;
			Result r = parts & 1 ? FromLabels(h, in[h], priorR, views) : Result();
			if (r.ok)
				fromLabels++;
			else if (parts & 2) { // thaytan's: RANSAC PnP in one camera, or the last pose seen
				Pose P;
				int matched = 0;
				double rms = 0;
				// its pose then held to ours' rules (2026-12-19, worn: with the controllers out of view, 1-2 LEDs
				// showing, thaytan's score passed a pose that explained the few LEDs it expected: 725 fixes in 30 s)
				if (cst.Recover(h, in[h], priorR, priorP, views, P, matched, rms))
					r = Verify(h, in[h], P, views);
			}
			if (!r.ok || !old.InReach(views, r.pose.p) || OnTouch(avoid, r.pose.p))
				continue;
			const HandFix &o = old.Fix(1 - h);
			if (o.valid && o.captureNs == captureNs && (o.pose.p - r.pose.p).Norm() < cst.otherM)
				continue;
			old.Accept(h, r, views, in[h].imu, captureNs);
			cst.Label(h, in[h].leds, r.pose, views);
			recovered++, n++;
		}
		return n;
	}
	//! The labelled blobs of every camera with the IMU's orientation (good to a degree, the tilt taught): the position
	//! by least squares (each LED on its blob's ray), then the other tracker's fit from that pose, with its own
	//! acceptance (wmr_optical.h, Fit: every LED near a blob, not only the labelled ones)
	Result FromLabels(int h, const HandInput &hi, const M3 &R, std::vector<View> &views)
	{
		Result none;
		cst.Labelled(h, labels);
		if ((int)labels.size() < minLabels)
			return none;
		// each LED on its blob's ray: sum (I - d d^T)(p - (c - R l)) = 0, A p = b
		double M[3][4] = {};
		for (const Match &m : labels) {
			if (m.view >= (int)views.size() || m.blob >= (int)views[m.view].rays.size() || m.led >= (int)hi.leds.size())
				continue;
			const View &vw = views[m.view];
			const V3 d = vw.rays[m.blob], q = vw.centre - R * hi.leds[m.led].pos;
			const double D[3] = {d.x, d.y, d.z}, Q[3] = {q.x, q.y, q.z};
			for (int i = 0; i < 3; i++)
				for (int j = 0; j < 3; j++) {
					const double P = (i == j ? 1 : 0) - D[i] * D[j];
					M[i][j] += P, M[i][3] += P * Q[j];
				}
		}
		for (int c = 0; c < 3; c++) { // Gaussian elimination, partial pivoting
			int piv = c;
			for (int r2 = c + 1; r2 < 3; r2++)
				if (fabs(M[r2][c]) > fabs(M[piv][c]))
					piv = r2;
			if (fabs(M[piv][c]) < 1e-9)
				return none;
			for (int j = 0; j < 4; j++)
				std::swap(M[c][j], M[piv][j]);
			for (int r2 = 0; r2 < 3; r2++)
				if (r2 != c) {
					const double k = M[r2][c] / M[c][c];
					for (int j = c; j < 4; j++)
						M[r2][j] -= k * M[c][j];
				}
		}
		Pose P;
		P.R = R, P.p = V3(M[0][3] / M[0][0], M[1][3] / M[1][1], M[2][3] / M[2][2]);
		Params p2 = old.prm;
		p2.yawWeight = p2.trackYawWeight, p2.tiltWeight = p2.trackTiltWeight;
		return Fit(P, hi.leds, views, R, p2, p2.acquirePx, true);
	}

	//! A pose from elsewhere fitted again and accepted by wmr_track.h's tracking rules (wmr_optical.h, Fit)
	Result Verify(int h, const HandInput &hi, const Pose &P, std::vector<View> &views)
	{
		(void)h;
		Params p2 = old.prm;
		p2.yawWeight = p2.trackYawWeight, p2.tiltWeight = p2.trackTiltWeight;
		return Fit(P, hi.leds, views, P.R, p2, p2.acquirePx, true);
	}
	//! within the other tracker's otherM of a Touch controller Meta's tracking has (wmr_track.h, Step)
	bool OnTouch(const std::vector<Avoid> &avoid, const V3 &p) const
	{
		for (const Avoid &a : avoid)
			if ((p - a.p).Norm() < old.otherM)
				return true;
		return false;
	}
	const HandFix &Fix(int h) const { return old.Fix(h); }
	const Result &LastTry(int h) const { return old.LastTry(h); }
	bool LastTryTracked(int h) const { return old.LastTryTracked(h); }
	bool Heading(int h, double &hd) const { return old.Heading(h, hd); }
	const M3 &TiltCorrection(int h) const { return old.TiltCorrection(h); }
	void Forget(int h)
	{
		old.Forget(h);
		cst.Forget(h);
	}
};

} // namespace q1opt
