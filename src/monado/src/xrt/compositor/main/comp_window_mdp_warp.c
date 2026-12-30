// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_warp.c: part of comp_window_mdp.c (included there, not built alone):
// the re-projection's maths, the lens inverse and the Vulkan setup.

static void
quat_mul(const float *a, const float *b, float *o)
{
	o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

static void
quat_conj(const float *a, float *o)
{
	o[0] = -a[0];
	o[1] = -a[1];
	o[2] = -a[2];
	o[3] = a[3];
}

static void
quat_normalize(float *q)
{
	float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (n < 1e-6f) {
		q[0] = q[1] = q[2] = 0;
		q[3] = 1;
		return;
	}
	for (int i = 0; i < 4; i++) {
		q[i] /= n;
	}
}

static float
quat_angle_deg(const float *q)
{
	// atan2 of the vector part: acos(w) has no precision left for the tiny angles of a still head
	return 2.0f * atan2f(sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]), fabsf(q[3])) * (180.0f / (float)M_PI);
}

//! Head orientation at `at_ns` (Monado's device space), false when the tracker has none.
static bool
head_orientation(struct mdp_target *t, int64_t at_ns, float *q)
{
	struct xrt_device *xdev = t->base.c->xdev;
	struct xrt_space_relation rel = XRT_SPACE_RELATION_ZERO;
	if (xdev == NULL || xrt_device_get_tracked_pose(xdev, XRT_INPUT_GENERIC_HEAD_POSE, at_ns, &rel) != XRT_SUCCESS ||
	    !(rel.relation_flags & XRT_SPACE_RELATION_ORIENTATION_VALID_BIT)) {
		return false;
	}
	q[0] = rel.pose.orientation.x;
	q[1] = rel.pose.orientation.y;
	q[2] = rel.pose.orientation.z;
	q[3] = rel.pose.orientation.w;
	return true;
}

//! Call with D->lock held: the predictions of past ticks whose time is 40 ms gone (the tracked poses around it are in the
//! history by then) against the orientation tracked at that time. Worst ones logged.
static void
direct_check_predictions(struct mdp_target *t, int64_t now)
{
	struct mdp_direct *D = &t->direct;
	for (uint32_t i = 0; i < 16; i++) {
		if (D->pred[i].at_ns == 0 || now - D->pred[i].at_ns < 40 * (int64_t)U_TIME_1MS_IN_NS) {
			continue;
		}
		float qa[4];
		if (head_orientation(t, D->pred[i].at_ns, qa)) {
			float c[4], d[4];
			quat_conj(qa, c);
			quat_mul(c, D->pred[i].q, d);
			float e = quat_angle_deg(d);
			e = e > 180.0f ? 360.0f - e : e;
			struct mdp_direct_stats *st = &D->stats;
			st->perr_sum += e;
			st->perr_n++;
			st->perr_over[0] += e > 0.1f;
			st->perr_over[1] += e > 0.25f;
			st->perr_over[2] += e > 0.5f;
			if (e > st->perr_max) {
				st->perr_max = e;
			}
			static int64_t log_since;
			static unsigned logged;
			if (now - log_since > 10 * (int64_t)U_TIME_1S_IN_NS) {
				log_since = now;
				logged = 0;
			}
			if (e > 0.5f && logged++ < 5) {
				U_LOG_W("mdp: direct: warp prediction off by %.2f deg for display at %.3f s", e,
				        (double)D->pred[i].at_ns / 1e9);
			}

		}
		D->pred[i].at_ns = 0;
	}
}

//! The warp's rotation for a display pose qd (Monado's device space) of a frame rendered at qr (LOCAL), with the test
//! knobs (yaw=, sign=, rx/ry/rz=) applied.
static void
warp_delta(const struct mdp_direct *D, const float *qr, const float *qd, float *delta)
{
	// delta = conj(q_render) * conj(o) * q_dev(display time) = conj(q_render) * q_local(display time)
	float co[4], cr[4], a[4];
	quat_conj(D->o, co);
	quat_conj(qr, cr);
	quat_mul(co, qd, a);
	if (D->knobs.yaw_deg != 0) {
		float hy = D->knobs.yaw_deg * (float)M_PI / 360.0f;
		float qy[4] = {0, sinf(hy), 0, cosf(hy)}, b[4];
		quat_mul(a, qy, b);
		memcpy(a, b, sizeof(a));
	}
	quat_mul(cr, a, delta);
	if (D->knobs.sign & 1) delta[0] = -delta[0];
	if (D->knobs.sign & 2) delta[1] = -delta[1];
	if (D->knobs.sign & 4) delta[2] = -delta[2];
	quat_normalize(delta);
	if (D->knobs.rx_deg != 0 || D->knobs.ry_deg != 0 || D->knobs.rz_deg != 0) {
		float hx = D->knobs.rx_deg * (float)M_PI / 360.0f, hy = D->knobs.ry_deg * (float)M_PI / 360.0f,
		      hz = D->knobs.rz_deg * (float)M_PI / 360.0f;
		float qx[4] = {sinf(hx), 0, 0, cosf(hx)}, qy[4] = {0, sinf(hy), 0, cosf(hy)},
		      qz[4] = {0, 0, sinf(hz), cosf(hz)}, rq[4], rt[4], rc[4], t1[4], t2[4];
		quat_mul(qx, qy, rt);
		quat_mul(rt, qz, rq);
		quat_conj(rq, rc);
		quat_mul(rc, delta, t1);
		quat_mul(t1, rq, t2);
		memcpy(delta, t2, sizeof(t2));
		quat_normalize(delta);
	}
}

//! Normalised linear interpolation of two close rotations (one scan-out apart).
static void
quat_nlerp(const float *a, const float *b, float s, float *o)
{
	float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3], sb = dot < 0 ? -s : s;
	for (int i = 0; i < 4; i++) {
		o[i] = (1 - s) * a[i] + sb * b[i];
	}
	quat_normalize(o);
}

//! Test and tuning knobs, from the file /tmp/quest1-reproj (read twice a second): "off" shows the layer's frames
//! as they are, "yaw=<deg>" adds a fixed yaw to the re-projection, "thr=<deg>" is the angle under which a fresh
//! frame is shown as it is (default 0.2), "delay=<ms>" the time from the vsync before a commit to the pose it is
//! warped to (default MDP_DISPLAY_DELAY_DEFAULT_MS), "lead=<ms>" the tick lead
//! (MDP_TICK_LEAD_DEFAULT_MS), "sign=<mask>" negates the delta's x/y/z axes (1/2/4),
//! "rx=/ry=/rz=<deg>" a constant rotation R of the head frame against the eye frame (delta' = conj(R) delta R,
//! applied in that order x, y, z), "vel=0" (read by the head tracker, quest1_hmd.c) stops extrapolating Meta's
//! poses with their angular velocity.
static void
warp_read_knobs(struct mdp_direct *D, int64_t now)
{
	const uint32_t hz = __atomic_load_n(&mdp_refresh.hz, __ATOMIC_RELAXED);
	if (now - D->knobs.read_ns < 500 * U_TIME_1MS_IN_NS && D->knobs.hz == hz) {
		return;
	}
	char pb[sizeof(mdp_files.perf)], buf[sizeof(mdp_files.reproj)];
	bool reproj_exists;
	if (pthread_mutex_trylock(&mdp_files.lock) != 0) {
		return; // the files thread is copying them: next tick
	}
	memcpy(pb, mdp_files.perf, sizeof(pb));
	memcpy(buf, mdp_files.reproj, sizeof(buf));
	reproj_exists = mdp_files.reproj_exists;
	pthread_mutex_unlock(&mdp_files.lock);
	D->knobs.read_ns = now;
	D->knobs.hz = hz;
	D->knobs.off = !MDP_WARP_DEFAULT_ON;
	D->knobs.yaw_deg = 0;
	// every fresh frame is warped: shown raw when within 0.2 deg (to save the warp's GPU time), the image jumped
	// between warped and unwarped frames as the head moved a little (user, 2026-11-08: "micro-tremors at each heartbeat";
	// gone with thr=0, A/B worn). Meta's timewarp never shows a frame unwarped either.
	D->knobs.thr_deg = 0.0f;
	D->knobs.scan_ms = mdp_of_period(MDP_SCAN_MS);
	D->knobs.delay_ms = 0;
	D->knobs.lead_ms = MDP_TICK_LEAD_DEFAULT_MS;
	D->knobs.display_delay_ms = mdp_of_period(MDP_DISPLAY_DELAY_DEFAULT_MS);
	D->knobs.sign = 0;
	D->knobs.rx_deg = D->knobs.ry_deg = D->knobs.rz_deg = 0;
	// perf knobs (not the re-projection ones): "early" answers the layer's present wait as soon as the frame is
	// committed instead of when it is on the panels, so vrcompositor starts its next frame one vsync sooner
	// (2026-11-02, head still, panels on: 28 -> 36 fps, present-wait errors 740 -> 40 per 25 s; the default)
	D->knobs.ack_mode = 1;
	if (strstr(pb, "retire") != NULL) {
		D->knobs.ack_mode = 0;
	} else if (strstr(pb, "early") != NULL) {
		D->knobs.ack_mode = 1;
	} else if (strstr(pb, "vsync") != NULL) {
		D->knobs.ack_mode = 2;
	}
	if (!reproj_exists) {
		return;
	}
	if (strstr(buf, "off") != NULL) {
		D->knobs.off = true;
	} else if (strstr(buf, "on") != NULL || buf[0] != 0) {
		D->knobs.off = false;
	}
	const char *p;
	if ((p = strstr(buf, "yaw=")) != NULL) {
		D->knobs.yaw_deg = (float)atof(p + 4);
	}
	if ((p = strstr(buf, "thr=")) != NULL) {
		D->knobs.thr_deg = (float)atof(p + 4);
	}
	if ((p = strstr(buf, "delay=")) != NULL) {
		D->knobs.delay_ms = (float)atof(p + 6);
		D->knobs.display_delay_ms = D->knobs.delay_ms;
	}
	if ((p = strstr(buf, "lead=")) != NULL) {
		D->knobs.lead_ms = (float)atof(p + 5);
	}
	if ((p = strstr(buf, "scan=")) != NULL) {
		D->knobs.scan_ms = (float)atof(p + 5);
	}
	if ((p = strstr(buf, "sign=")) != NULL) {
		D->knobs.sign = (uint32_t)atoi(p + 5);
	}
	if ((p = strstr(buf, "rx=")) != NULL) {
		D->knobs.rx_deg = (float)atof(p + 3);
	}
	if ((p = strstr(buf, "ry=")) != NULL) {
		D->knobs.ry_deg = (float)atof(p + 3);
	}
	if ((p = strstr(buf, "rz=")) != NULL) {
		D->knobs.rz_deg = (float)atof(p + 3);
	}
}

//! Inverse of the lens radial function m(r) = r * CR10(r^2) (screen radius -> tangent radius), tabulated once at
//! even steps of m: the warp needs it for every mesh vertex of every frame, and Newton's method on the spline cost
//! ~14 ms of CPU per frame.
#define LENS_INV_N 4096
#define LENS_INV_RMAX 2.0f
static float lens_inv_tab[LENS_INV_N + 1];
static float lens_inv_mmax;

static void
lens_inverse_init(void)
{
	if (lens_inv_mmax > 0) {
		return;
	}
	lens_inv_mmax = LENS_INV_RMAX * q1_catmull_rom10(LENS_INV_RMAX * LENS_INV_RMAX);
	// m(r) is monotonic: walk r finely and fill the table entries it passes
	const int steps = 64 * LENS_INV_N;
	float r_prev = 0, m_prev = 0;
	int k = 0;
	lens_inv_tab[k++] = 0;
	for (int i = 1; i <= steps && k <= LENS_INV_N; i++) {
		float r = LENS_INV_RMAX * (float)i / steps;
		float m = r * q1_catmull_rom10(r * r);
		while (k <= LENS_INV_N && (float)k / LENS_INV_N * lens_inv_mmax <= m) {
			float target = (float)k / LENS_INV_N * lens_inv_mmax;
			lens_inv_tab[k++] = m > m_prev ? r_prev + (r - r_prev) * (target - m_prev) / (m - m_prev) : r;
		}
		r_prev = r, m_prev = m;
	}
	while (k <= LENS_INV_N) {
		lens_inv_tab[k++] = LENS_INV_RMAX;
	}
}

//! Inverse of the lens: the screen point (x, y) whose tangent direction is (tx, ty).
static void
lens_inverse(float tx, float ty, float *x, float *y)
{
	float m = sqrtf(tx * tx + ty * ty);
	if (m < 1e-6f) {
		*x = *y = 0;
		return;
	}
	float f = m / lens_inv_mmax * LENS_INV_N;
	int k = (int)f;
	float r = k >= LENS_INV_N ? lens_inv_tab[LENS_INV_N] * f / LENS_INV_N
	                          : lens_inv_tab[k] + (lens_inv_tab[k + 1] - lens_inv_tab[k]) * (f - (float)k);
	*x = tx / m * r;
	*y = ty / m * r;
}

//! Meta's chromatic aberration (docs/quest1-lens.md): red and blue tangents scaled against green's
static void
q1_chroma(float rsq, float out[3])
{
	out[0] = 0.996f - 0.007f * rsq;
	out[1] = 1.0f;
	out[2] = 1.006f + 0.020f * rsq;
}

//! Of one vertex of a mesh (v: its WARP_VTX_FLOATS), where each colour channel's place lies in the buffer it reads:
//! bit 4k + e set when channel k is beyond edge e (0 left, 1 right, 2 top, 3 bottom) with a margin for the bilinear
//! taps that still reach in from there (a place behind the eye, -10, is beyond the left edge); bit 12 when all three
//! are 3 texels or more inside it. Computed once per vertex, combined per cell: per cell and corner, the same tests
//! took ~2 ms of the warp thread's CPU a vsync (2026-12-04). Made by warp_build_mesh as it writes the vertex: a pass of
//! its own over the mesh, read back from memory, was ~14 % of the vsync thread's CPU (2026-12-05).
static inline uint16_t
warp_vertex_mask(const float *v)
{
	const float out = 0.004f, in = 0.002f; // ~6 and 3 texels of the eye's render
	uint16_t m = 1u << 12;
	for (int k = 0; k < 3; k++) {
		const float u = v[2 + 2 * k], w = v[3 + 2 * k];
		m |= (uint16_t)(((u < -out) | (u > 1.0f + out) << 1 | (w < -out) << 2 | (w > 1.0f + out) << 3) << (4 * k));
		if (u < in || u > 1.0f - in || w < in || w > 1.0f - in) {
			m &= (uint16_t)~(1u << 12);
		}
	}
	return m;
}

//! Each half's cells, cut at the lens' edge (quest1_warp_split.h), and what they were made for: warp_build_mesh makes them, for its own half
static struct q1_split warp_split[2];
static struct
{
	float tan[4], half[2];
	int lens; //!< 0: nothing made yet, 1: no lens, 2: with it
} warp_split_for[2];
_Static_assert(WARP_GRID == Q1_SPLIT_GRID, "the grid's cells are quest1_warp_split.h's");

//! The mesh of one half buffer (h) of the output: WARP_VTX_FLOATS per vertex, x y (NDC) then u v (texture
//! coordinates) for red, green and blue.
//! D->lens: each vertex's view direction per channel through the lens model, turned by `delta`, projected into
//! the undistorted eye image (its tangent extent). Else the layer's image is already lens-corrected: the
//! direction goes back through the inverse lens model (green only, the same coordinates for the 3 channels).
//! mask: each vertex's warp_vertex_mask. The grid's vertices, then those of warp_split[h]: WARP_NV + warp_split[h].n of both.
static void
warp_build_mesh(const struct mdp_direct *D, int h, const float *delta_top, const float *delta_bot, float *out,
                uint16_t *mask)
{
	const int view = 1 - h; // half 0 (x = 0) is the right eye, view 1
	const float sx = view == 0 ? -1.0f : 1.0f;
	// lens centre to panel centre of this eye, with the panel's own alignment from Meta's calibration (the image
	// shifts by `shift`, see quest1_lens_decenter.h)
	float shift[2];
	q1_decenter_shift_m(view, shift);
	const float lens_x = sx * Q1_LENS_TO_SCREEN_X - shift[0];
	const float lens_y = Q1_LENS_TO_SCREEN_Y - shift[1];
	// each vertex's view direction through the lens does not change: computed once per half. The three channels'
	// directions differ only by a scale of their x and y (q1_chroma): kept as green's and the scales.
	static float dirs[2][(WARP_GRID + 1) * (WARP_GRID + 1)][2], chroma[2][(WARP_GRID + 1) * (WARP_GRID + 1)][3];
	static bool have_dirs[2];
	lens_inverse_init();
	if (!have_dirs[h]) {
		for (int j = 0; j <= WARP_GRID; j++) {
			for (int i = 0; i <= WARP_GRID; i++) {
				float u = 1.0f - (float)i / WARP_GRID, v = 1.0f - (float)j / WARP_GRID;
				float x = ((u - 0.5f) * Q1_PANEL_W_M + lens_x) / Q1_METERS_PER_TAN_ANGLE;
				float y = ((0.5f - v) * Q1_PANEL_H_M + lens_y) / Q1_METERS_PER_TAN_ANGLE;
				float rsq = x * x + y * y, s = q1_catmull_rom10(rsq);
				const int n = j * (WARP_GRID + 1) + i;
				dirs[h][n][0] = x * s;
				dirs[h][n][1] = y * s;
				q1_chroma(rsq, chroma[h][n]);
			}
		}
		have_dirs[h] = true;
	}
	const float tl = D->tan_l[h], tr = D->tan_r[h], tu = D->tan_u[h], td = D->tan_d[h];
	const float sx_tan = 1.0f / (tr - tl), sy_tan = 1.0f / (tu - td);
	const float half[2] = {0.5f / (float)D->in_w, 0.5f / (float)D->in_h}; // (of the buffer that every channel's tap reads)
	struct q1_split *split = &warp_split[h];
	const float tan[4] = {tl, tr, tu, td};
	const int lens = D->lens ? 2 : 1;
	if (warp_split_for[h].lens != lens || memcmp(warp_split_for[h].tan, tan, sizeof(tan)) != 0 ||
	    memcmp(warp_split_for[h].half, half, sizeof(half)) != 0) {
		warp_split_for[h].lens = lens;
		memcpy(warp_split_for[h].tan, tan, sizeof(tan));
		memcpy(warp_split_for[h].half, half, sizeof(half));
		if (!D->lens) {
			q1_split_none(split);
		} else {
			static float still[2][WARP_VTX_FLOATS * (WARP_GRID + 1) * (WARP_GRID + 1)];
			for (int n = 0; n < (WARP_GRID + 1) * (WARP_GRID + 1); n++) {
				float *v = still[h] + WARP_VTX_FLOATS * n;
				v[0] = 2.0f * ((float)(n % (WARP_GRID + 1)) / WARP_GRID) - 1.0f;
				v[1] = 2.0f * ((float)(n / (WARP_GRID + 1)) / WARP_GRID) - 1.0f;
				const float *dv = dirs[h][n], *c = chroma[h][n];
				const bool seen = q1_warp_edge_seen(dv[0], dv[1], tl, tr, td, tu);
				for (int k = 0; k < 3; k++) {
					v[2 + 2 * k] = q1_warp_edge_fill((c[k] * dv[0] - tl) * sx_tan, seen, half[0]);
					v[3 + 2 * k] = q1_warp_edge_fill((tu - c[k] * dv[1]) * sy_tan, seen, half[1]);
				}
			}
			if (!q1_split_make(split, still[h], half)) {
				U_LOG_W("mdp: warp: the lens' edge is not cut: too many pieces");
			}
		}
	}
	float turned[2][9]; // the first row's rotation, and the last one's
	// Per vertex and channel a rotation and a projection: this took ~1 ms of the vsync thread's CPU a vsync, on its
	// way to the commit, with a quaternion rotation and three divisions each (2026-12-05). The row's rotation as a
	// matrix; a channel's direction is (c x, c y, -1), so its rotation is c times that of (x, y, 0) plus the
	// rotation of (0, 0, -1): one rotation a vertex, then three multiply-adds and one division a channel.
	for (int j = 0; j <= WARP_GRID; j++) {
		// this row's rotation: rows are lit one after the other (MDP_SCAN_MS), the buffer's row 0 (NDC y -1) first
		float delta[4];
		quat_nlerp(delta_top, delta_bot, (float)j / WARP_GRID, delta);
		const float qx = delta[0], qy = delta[1], qz = delta[2], qw = delta[3];
		const float m00 = 1 - 2 * (qy * qy + qz * qz), m01 = 2 * (qx * qy - qz * qw), m02 = 2 * (qx * qz + qy * qw);
		const float m10 = 2 * (qx * qy + qz * qw), m11 = 1 - 2 * (qx * qx + qz * qz), m12 = 2 * (qy * qz - qx * qw);
		const float m20 = 2 * (qx * qz - qy * qw), m21 = 2 * (qy * qz + qx * qw), m22 = 1 - 2 * (qx * qx + qy * qy);
		if (j == 0 || j == WARP_GRID) {
			memcpy(turned[j / WARP_GRID], (const float[9]){m00, m01, m02, m10, m11, m12, m20, m21, m22}, sizeof(turned[0]));
		}
		for (int i = 0; i <= WARP_GRID; i++) {
			float fx = (float)i / WARP_GRID, fy = (float)j / WARP_GRID;
			const int n = j * (WARP_GRID + 1) + i;
			float *vtx = out + WARP_VTX_FLOATS * n;
			vtx[0] = 2.0f * fx - 1.0f;
			vtx[1] = 2.0f * fy - 1.0f;
			if (!split->used[n]) { // (the panel never shows it: as if behind the eye, and beyond the render as its row's others are, q1_soa_rows)
				for (int k = 0; k < 3; k++) {
					vtx[2 + 2 * k] = -10.0f;
					vtx[3 + 2 * k] = j > WARP_GRID / 2 ? 10.0f : -10.0f;
				}
				mask[n] = 0;
				continue;
			}
			const float *dv = dirs[h][n];
			const float a[3] = {m00 * dv[0] + m01 * dv[1], m10 * dv[0] + m11 * dv[1], m20 * dv[0] + m21 * dv[1]};
			// shown by the panel when the head does not turn: its turned place stays within the render, whose edge then
			// fills what a fast turn uncovers instead of the border's black (quest1_warp_edge.h)
			const bool seen = D->lens && q1_warp_edge_seen(dv[0], dv[1], tl, tr, td, tu);
			for (int k = 0; k < 3; k++) {
				if (!D->lens && k != 1) {
					continue;
				}
				const float c = chroma[h][n][k];
				const float r[3] = {c * a[0] - m02, c * a[1] - m12, c * a[2] - m22};
				float tu_out = -10.0f, tv_out = -10.0f; // behind the eye: black
				if (r[2] < -0.05f) {
					const float iz = -1.0f / r[2];
					float tx = r[0] * iz, ty = r[1] * iz;
					if (D->lens) {
						// the undistorted image as vrcompositor leaves it in the half: upright, x along
						// the buffer's x, the top of the view (tu) in the first row
						tu_out = (tx - tl) * sx_tan;
						tv_out = (tu - ty) * sy_tan;
					} else {
						float x2, y2;
						lens_inverse(tx, ty, &x2, &y2);
						float su = (x2 * Q1_METERS_PER_TAN_ANGLE - lens_x) / Q1_PANEL_W_M + 0.5f;
						float sv = 0.5f - (y2 * Q1_METERS_PER_TAN_ANGLE - lens_y) / Q1_PANEL_H_M;
						tu_out = 1.0f - su;
						tv_out = 1.0f - sv;
					}
				}
				vtx[2 + 2 * k] = q1_warp_edge_fill(tu_out, seen, half[0]);
				vtx[3 + 2 * k] = q1_warp_edge_fill(tv_out, seen, half[1]);
			}
			if (!D->lens) {
				vtx[2] = vtx[6] = vtx[4];
				vtx[3] = vtx[7] = vtx[5];
			}
			mask[n] = warp_vertex_mask(vtx);
		}
	}
	float *more = out + WARP_VTX_FLOATS * (WARP_GRID + 1) * (WARP_GRID + 1);
	q1_split_turn(split, turned[0], turned[1], tl, tr, tu, td, half, more);
	for (int i = 0; i < split->n; i++) {
		mask[(WARP_GRID + 1) * (WARP_GRID + 1) + i] = warp_vertex_mask(more + WARP_VTX_FLOATS * i);
	}
}

static uint32_t
warp_memory_type(struct vk_bundle *vk, uint32_t bits, VkMemoryPropertyFlags want)
{
	for (uint32_t i = 0; i < vk->device_memory_props.memoryTypeCount; i++) {
		if ((bits & (1u << i)) && (vk->device_memory_props.memoryTypes[i].propertyFlags & want) == want) {
			return i;
		}
	}
	return UINT32_MAX;
}

//! For good: the kernel reset the GPU and gave up this program's context, which need not be the one at fault (kgsl does it when a program
//! that ends has waited 30 s for its turn; docs/performance.md, 2026-12-24). Every submission failed from there on, or the last one's
//! fence, and the panels held one picture until somebody restarted Monado. It starts anew, and SteamVR after it: a picture again within 20 s.
static void
warp_check_lost(VkResult r)
{
	if (r != VK_ERROR_DEVICE_LOST) {
		return;
	}
	U_LOG_E("mdp: the GPU's context is gone: starting anew");
	_exit(EXIT_FAILURE); // (nothing to end in order: the driver would wait for a GPU that no longer answers)
}

//! Call with D->lock held: true once the GPU has finished the last warp, waiting `wait_ns` at most. Until then its command
//! buffer, sets and buffers are still in use: nothing of them may be recorded again, reused or freed.
static bool
warp_settle(struct mdp_target *t, int64_t wait_ns)
{
	struct direct_vk *V = &t->direct.vk;
	struct vk_bundle *vk = &t->base.c->base.vk;
	if (!V->pending) {
		return true;
	}
	const VkResult r = vk->vkWaitForFences(vk->device, 1, &V->fence, VK_TRUE, (uint64_t)wait_ns);
	if (r != VK_SUCCESS) {
		warp_check_lost(r);
		return false;
	}
	vk->vkResetFences(vk->device, 1, &V->fence);
	V->pending = false;
	return true;
}

static void
warp_free_buf_vk(struct vk_bundle *vk, VkDescriptorPool dpool, struct direct_buf *b)
{
	// back to the pool (2026-12-22: they were not, and a stream or a volume shown took 4 to 16 of its 30 each time)
	const VkDescriptorSet sets[2] = {b->set, b->combo};
	if (sets[0] != VK_NULL_HANDLE || sets[1] != VK_NULL_HANDLE) { // (not one of vk_bundle's functions)
		PFN_vkFreeDescriptorSets free_sets =
		    (PFN_vkFreeDescriptorSets)vk->vkGetDeviceProcAddr(vk->device, "vkFreeDescriptorSets");
		free_sets(vk->device, dpool, 2, sets); // null ones are ignored
	}
	if (b->fb != VK_NULL_HANDLE) {
		vk->vkDestroyFramebuffer(vk->device, b->fb, NULL);
	}
	if (b->view != VK_NULL_HANDLE) {
		vk->vkDestroyImageView(vk->device, b->view, NULL);
	}
	if (b->image != VK_NULL_HANDLE) {
		vk->vkDestroyImage(vk->device, b->image, NULL);
	}
	if (b->mem != VK_NULL_HANDLE) {
		vk->vkFreeMemory(vk->device, b->mem, NULL);
	}
	b->fb = VK_NULL_HANDLE;
	b->view = VK_NULL_HANDLE;
	b->image = VK_NULL_HANDLE;
	b->mem = VK_NULL_HANDLE;
	b->set = VK_NULL_HANDLE;
	b->combo = VK_NULL_HANDLE;
}

//! Import the gralloc buffer as a R8G8B8A8_UNORM image: one of ours, 1440 x height, rendered to, or one of the layer's
//! (in_w x in_h), sampled.
static bool
warp_import_usage(struct mdp_target *t, struct direct_buf *b, bool output, VkImageUsageFlags usage);

static bool
warp_import(struct mdp_target *t, struct direct_buf *b, bool output)
{
	if (output) {
		return warp_import_usage(t, b, true, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
	}
	// (the usage they have always been read with; the spectator's thread imports them the same way, spect_import)
	return warp_import_usage(t, b, false, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
	       warp_import_usage(t, b, false, VK_IMAGE_USAGE_SAMPLED_BIT);
}

static bool
warp_import_usage(struct mdp_target *t, struct direct_buf *b, bool output, VkImageUsageFlags usage)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	PFN_vkGetAndroidHardwareBufferPropertiesANDROID get_props =
	    (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vk->vkGetDeviceProcAddr(
	        vk->device, "vkGetAndroidHardwareBufferPropertiesANDROID");
	if (get_props == NULL) {
		return false;
	}
	VkAndroidHardwareBufferFormatPropertiesANDROID fmt = {
	    .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
	VkAndroidHardwareBufferPropertiesANDROID props = {
	    .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, .pNext = &fmt};
	if (get_props(vk->device, b->ahb, &props) != VK_SUCCESS) {
		return false;
	}
	VkExternalMemoryImageCreateInfo ext = {
	    .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
	    .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
	};
	VkImageCreateInfo ici = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
	    .pNext = &ext,
	    .imageType = VK_IMAGE_TYPE_2D,
	    .format = VK_FORMAT_R8G8B8A8_UNORM,
	    .extent = {output ? MDP_HALF : (b->w ? b->w : D->in_w), output ? D->height : (b->w ? b->h : D->in_h), 1},
	    .mipLevels = 1,
	    .arrayLayers = 1,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .tiling = VK_IMAGE_TILING_OPTIMAL,
	    .usage = usage,
	    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	if (vk->vkCreateImage(vk->device, &ici, NULL, &b->image) != VK_SUCCESS) {
		b->image = VK_NULL_HANDLE;
		return false;
	}
	VkImportAndroidHardwareBufferInfoANDROID imp = {
	    .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, .buffer = b->ahb};
	VkMemoryDedicatedAllocateInfo ded = {
	    .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .pNext = &imp, .image = b->image};
	VkMemoryAllocateInfo mai = {
	    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	    .pNext = &ded,
	    .allocationSize = props.allocationSize,
	    .memoryTypeIndex = (uint32_t)__builtin_ctz(props.memoryTypeBits),
	};
	if (vk->vkAllocateMemory(vk->device, &mai, NULL, &b->mem) != VK_SUCCESS ||
	    vk->vkBindImageMemory(vk->device, b->image, b->mem, 0) != VK_SUCCESS) {
		warp_free_buf_vk(vk, D->vk.dpool, b);
		return false;
	}
	VkImageViewCreateInfo vci = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
	    .image = b->image,
	    .viewType = VK_IMAGE_VIEW_TYPE_2D,
	    .format = VK_FORMAT_R8G8B8A8_UNORM,
	    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	// The layer's linear buffers hold BGRA bytes (vrcompositor's B8G8R8A8 views): read through this R8G8B8A8
	// view, red and blue come swapped. A linear output is committed as BGRA again, but a UBWC output only
	// exists as MDP_RGBA_8888_UBWC: the warp then samples such inputs swapped back. The layer's UBWC buffers
	// are RGBA already (tiled surfaces ignore the BGRA swap) and say so (bgra 0).
	if (!output && D->out[0][0].ubwc && D->bgra) {
		vci.components = (VkComponentMapping){VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_G,
		                                      VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_A};
	}
	if (vk->vkCreateImageView(vk->device, &vci, NULL, &b->view) != VK_SUCCESS) {
		warp_free_buf_vk(vk, D->vk.dpool, b);
		return false;
	}
	if (output) {
		VkFramebufferCreateInfo fci = {
		    .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
		    .renderPass = D->vk.rp,
		    .attachmentCount = 1,
		    .pAttachments = &b->view,
		    .width = MDP_HALF,
		    .height = D->height,
		    .layers = 1,
		};
		if (vk->vkCreateFramebuffer(vk->device, &fci, NULL, &b->fb) != VK_SUCCESS) {
			warp_free_buf_vk(vk, D->vk.dpool, b);
			return false;
		}
	} else {
		VkDescriptorSetAllocateInfo dai = {
		    .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		    .descriptorPool = D->vk.dpool,
		    .descriptorSetCount = 1,
		    .pSetLayouts = &D->vk.dsl,
		};
		if (vk->vkAllocateDescriptorSets(vk->device, &dai, &b->set) != VK_SUCCESS) {
			warp_free_buf_vk(vk, D->vk.dpool, b);
			return false;
		}
		VkDescriptorImageInfo ii = {b->hud ? D->vk.hud_sampler : D->vk.sampler, b->view,
		                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		VkWriteDescriptorSet w = {
		    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		    .dstSet = b->set,
		    .descriptorCount = 1,
		    .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		    .pImageInfo = &ii,
		};
		vk->vkUpdateDescriptorSets(vk->device, 1, &w, 0, NULL);
	}
	return true;
}

//! Call with D->lock held: the Vulkan objects of the warp pass and the output buffers. False (once) on failure.
static void
warp_lens_setup(struct mdp_target *t);

//! Call with D->lock held: a panel's texture goes.
static void
warp_free_page(struct mdp_target *t, uint32_t k)
{
	struct direct_page *p = &t->direct.page[k];
	__atomic_store_n(&mdp_pages[k], 0, __ATOMIC_RELAXED);
	if (p->image != VK_NULL_HANDLE || p->mem != VK_NULL_HANDLE) {
		struct vk_bundle *vk = &t->base.c->base.vk;
		warp_settle(t, U_TIME_1S_IN_NS); // (a warp that did not finish in its tick may read it)
		for (int l = 0; l < 2; l++) {
			if (p->view[l] != VK_NULL_HANDLE) {
				vk->vkDestroyImageView(vk->device, p->view[l], NULL);
			}
		}
		if (p->image != VK_NULL_HANDLE) {
			vk->vkDestroyImage(vk->device, p->image, NULL);
		}
		if (p->mem != VK_NULL_HANDLE) {
			vk->vkFreeMemory(vk->device, p->mem, NULL);
		}
	}
	close_fd(&p->fd);
	close_fd(&p->spect_fd);
	*p = (struct direct_page){.fd = -1, .spect_fd = -1};
}

//! The panel's image as vrcompositor made it, over the same memory. Its values are read as they are stored (no sRGB decoding: they are
//! what the panels take): the view's format is the one without it, and so must be the image's, which has none of the flags for another.
static bool
warp_import_page(struct mdp_target *t, struct direct_page *p)
{
	struct vk_bundle *vk = &t->base.c->base.vk;
	const VkFormat format = p->tex.format == VK_FORMAT_R8G8B8A8_SRGB   ? VK_FORMAT_R8G8B8A8_UNORM
	                        : p->tex.format == VK_FORMAT_B8G8R8A8_SRGB ? VK_FORMAT_B8G8R8A8_UNORM
	                                                                   : VK_FORMAT_UNDEFINED;
	if (format == VK_FORMAT_UNDEFINED || p->fd < 0) {
		return false;
	}
	VkExternalMemoryImageCreateInfo ext = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
	                                       .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	VkImageCreateInfo ici = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
	    .pNext = &ext,
	    .flags = p->tex.flags,
	    .imageType = VK_IMAGE_TYPE_2D,
	    .format = format,
	    .extent = {p->w, p->h, 1},
	    .mipLevels = p->tex.mips,
	    .arrayLayers = 1,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .tiling = VK_IMAGE_TILING_OPTIMAL,
	    .usage = p->tex.usage,
	    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	if (vk->vkCreateImage(vk->device, &ici, NULL, &p->image) != VK_SUCCESS) {
		p->image = VK_NULL_HANDLE;
		return false;
	}
	VkMemoryRequirements mr;
	vk->vkGetImageMemoryRequirements(vk->device, p->image, &mr);
	if (mr.size != p->tex.memory_size) { // another layout: it would show noise (docs/steam-gpu.md, 2026-12-15)
		U_LOG_W("mdp: warp: a page's image of %llu bytes over %llu", (unsigned long long)mr.size,
		        (unsigned long long)p->tex.memory_size);
		return false;
	}
	VkImportMemoryFdInfoKHR imp = {.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
	                               .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, .fd = p->fd};
	VkMemoryDedicatedAllocateInfo ded = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .pNext = &imp, .image = p->image};
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &ded, .allocationSize = mr.size,
	                            .memoryTypeIndex = p->tex.memory_type};
	if (vk->vkAllocateMemory(vk->device, &mai, NULL, &p->mem) != VK_SUCCESS) {
		p->mem = VK_NULL_HANDLE;
		return false;
	}
	p->fd = -1; // (the driver's now)
	VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = p->image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
	                             .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	if (vk->vkBindImageMemory(vk->device, p->image, p->mem, 0) != VK_SUCCESS ||
	    vk->vkCreateImageView(vk->device, &vci, NULL, &p->view[0]) != VK_SUCCESS) {
		p->view[0] = VK_NULL_HANDLE;
		return false;
	}
	// its half size, read when the layer says that it holds the same picture (q1d_page::levels)
	vci.subresourceRange.baseMipLevel = 1;
	if (p->tex.mips < 2 || vk->vkCreateImageView(vk->device, &vci, NULL, &p->view[1]) != VK_SUCCESS) {
		p->view[1] = VK_NULL_HANDLE;
	}
	return true;
}

//! Call with D->lock held, before a warp: the panels' textures that came since are made ready, and the layer is told which are
//! (q1d_vsync::pages). None while the spectator's picture is made and cannot show them (its device took one, and could not).
static void
warp_pages(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	const bool on = D->vk.pipes[0].page[0][0] != VK_NULL_HANDLE &&
	                !(__atomic_load_n(&mdp_files.spect, __ATOMIC_RELAXED) && __atomic_load_n(&D->spect.page_failed, __ATOMIC_RELAXED));
	for (uint32_t k = 0; k < Q1D_PAGES; k++) {
		struct direct_page *p = &D->page[k];
		if (on && p->tex.id != 0 && p->view[0] == VK_NULL_HANDLE && !p->failed && !warp_import_page(t, p)) {
			U_LOG_E("mdp: warp: cannot read page %u: vrcompositor goes on drawing it", k);
			p->failed = true;
		}
		__atomic_store_n(&mdp_pages[k], on && !p->failed ? p->tex.id : 0, __ATOMIC_RELAXED);
	}
}

//! quest1_compose_spv.h's push constants (std430: seven vec4)
struct warp_compose_push
{
	float inside[4], place[4], tile[4];
	float key[4];   //!< transparent up to, opaque from, opacity floor, key colour (8 or 16 more: the room view apart, q1d_stream_half's)
	float scale[4]; //!< in linear light; w: 0 linear picture, 1 sRGB, 2 sRGB and no colour work (q1d_stream's trivial)
	float post[4];  //!< after the encoding; w: the floor
	float fsize[4]; //!< the frame's buffer: width, height (an empty frame: where its sampler's border shows); the lift of
	                //!< the darkest levels and 1 / its knee (quest1_black_lift.h)
};

//! quest1_page_spv.h's: those, and the panel's rectangle
struct warp_page_push
{
	struct warp_compose_push c;
	float rect[4];
};

#define WARP_NV ((WARP_GRID + 1) * (WARP_GRID + 1))
#define WARP_ALL Q1_SOA_N //!< a mesh's room: the grid's vertices, and those of warp_split

//! An empty frame's cells (idx, n indices) put in two runs: first those that need nothing but the
//! picture's three taps (drawn with the shader's INNER variant, no per-pixel test), then the others (the frame's edge,
//! the picture's view's, the inset). A cell is convex and its texture coordinates are interpolated linearly, so its
//! corners decide (masks: q1_soa_inner). Returns how many indices the first run has. Tested per pixel, the border,
//! the view and the inset cost ~0.45 ms of the 3.4 a vsync (2026-12-04).
static uint32_t
warp_split_inner(const uint8_t *mask, bool inset, uint16_t *idx, uint32_t n)
{
	uint32_t lo = 0, hi = n;
	while (lo < hi) {
		uint16_t *q = idx + lo;
		const uint8_t a = mask[q[0]] & mask[q[1]] & mask[q[2]] & mask[q[4]];
		if ((a & 1) && (!inset || (a & 0x1e))) {
			lo += 6;
			continue;
		}
		hi -= 6;
		for (int k = 0; k < 6; k++) {
			uint16_t t = q[k];
			q[k] = idx[hi + k];
			idx[hi + k] = t;
		}
	}
	return lo;
}

//! Of the cells (idx, n indices) those wholly in the sharp inset, inside of where it blends into the wide view, put first (q1_soa_inner's mask).
//! Returns how many indices they have.
static uint32_t
warp_split_core(const uint8_t *mask, uint16_t *idx, uint32_t n)
{
	uint32_t lo = 0, hi = n;
	while (lo < hi) {
		uint16_t *q = idx + lo;
		if (mask[q[0]] & mask[q[1]] & mask[q[2]] & mask[q[4]] & 32) {
			lo += 6;
			continue;
		}
		hi -= 6;
		for (int k = 0; k < 6; k++) {
			const uint16_t t = q[k];
			q[k] = idx[hi + k];
			idx[hi + k] = t;
		}
	}
	return lo;
}

//! Call with D->lock held, from warp_init (lens mode): what puts Steam Link VR's picture under the frame
//! (quest1_compose_spv.h) but the pipelines (warp_compose_pipes). False without it.
static bool
warp_compose_init(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;
	VkDescriptorSetLayoutBinding b[4] = {
	    {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	    {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	    {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	};
	VkDescriptorSetLayoutCreateInfo dslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	                                         .bindingCount = 4, .pBindings = b};
	VkPushConstantRange pcr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(struct warp_compose_push)};
	VkSamplerCreateInfo sci = {
	    .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
	    .magFilter = VK_FILTER_LINEAR,
	    .minFilter = VK_FILTER_LINEAR,
	    .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
	    .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	    .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	};
	if (vk->vkCreateDescriptorSetLayout(vk->device, &dslci, NULL, &V->comp_dsl) != VK_SUCCESS ||
	    vk->vkCreateSampler(vk->device, &sci, NULL, &V->comp_sampler) != VK_SUCCESS) {
		return false;
	}
	VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
	                                   .pSetLayouts = &V->comp_dsl, .pushConstantRangeCount = 1,
	                                   .pPushConstantRanges = &pcr};
	const VkPushConstantRange page_pcr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(struct warp_page_push)};
	VkPipelineLayoutCreateInfo page_plci = plci;
	page_plci.pPushConstantRanges = &page_pcr;
	VkDescriptorSetLayout dsls[2] = {V->comp_dsl, V->comp_dsl};
	VkDescriptorSetAllocateInfo dai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
	                                   .descriptorPool = V->dpool, .descriptorSetCount = 2, .pSetLayouts = dsls};
	if (vk->vkAllocateDescriptorSets(vk->device, &dai, V->page_set) != VK_SUCCESS ||
	    vk->vkCreatePipelineLayout(vk->device, &page_plci, NULL, &V->page_pl) != VK_SUCCESS) {
		V->page_pl = VK_NULL_HANDLE;
		U_LOG_E("mdp: warp: panels are not read from their own textures (layout, descriptors)");
	}
	return vk->vkAllocateDescriptorSets(vk->device, &dai, V->comp_set) == VK_SUCCESS &&
	       vk->vkCreatePipelineLayout(vk->device, &plci, NULL, &V->comp_pl) == VK_SUCCESS;
}

//! Call with D->lock held: the pipelines that put Steam Link VR's picture under the frame, made like the warp's (`base`).
//! `lift`: with the darkest levels lifted.
static void
warp_compose_pipes(struct mdp_target *t, const VkGraphicsPipelineCreateInfo *base, bool lift, struct warp_pipes *P)
{
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &t->direct.vk;
	VkShaderModuleCreateInfo vsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_compose_vert_spv), .pCode = q1_compose_vert_spv};
	VkShaderModuleCreateInfo fsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_compose_frag_spv), .pCode = q1_compose_frag_spv};
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	if (vk->vkCreateShaderModule(vk->device, &vsci, NULL, &vs) != VK_SUCCESS ||
	    vk->vkCreateShaderModule(vk->device, &fsci, NULL, &fs) != VK_SUCCESS) {
		if (vs != VK_NULL_HANDLE) {
			vk->vkDestroyShaderModule(vk->device, vs, NULL);
		}
		U_LOG_E("mdp: warp: no composition of Steam Link VR's picture (shaders)");
		return;
	}
	// the frame's mesh (binding 0, as the warp's), the picture's (1) and the head-locked overlays' (2): their three
	// texture coordinates
	VkVertexInputBindingDescription vb[3] = {{0, WARP_VTX_FLOATS * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX},
	                                         {1, WARP_VTX_FLOATS * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX},
	                                         {2, WARP_VTX_FLOATS * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX}};
	VkVertexInputAttributeDescription va[10];
	va[0] = (VkVertexInputAttributeDescription){0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
	for (uint32_t k = 0; k < 9; k++) {
		va[1 + k] = (VkVertexInputAttributeDescription){1 + k, k / 3, VK_FORMAT_R32G32_SFLOAT,
		                                                (uint32_t)((2 + 2 * (k % 3)) * sizeof(float))};
	}
	VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
	                                           .vertexBindingDescriptionCount = 3, .pVertexBindingDescriptions = vb,
	                                           .vertexAttributeDescriptionCount = 10, .pVertexAttributeDescriptions = va};
	VkSpecializationMapEntry me[8] = {{5, 5 * sizeof(VkBool32), sizeof(VkBool32)},
	                                  {0, 0, sizeof(VkBool32)},
	                                  {1, sizeof(VkBool32), sizeof(VkBool32)},
	                                  {2, 2 * sizeof(VkBool32), sizeof(VkBool32)},
	                                  {3, 3 * sizeof(VkBool32), sizeof(VkBool32)},
	                                  {4, 4 * sizeof(VkBool32), sizeof(VkBool32)},
	                                  {6, 6 * sizeof(VkBool32), sizeof(VkBool32)},
	                                  {7, 7 * sizeof(VkBool32), sizeof(VkBool32)}};
	for (int k = 0; k < 16; k++) {
		VkBool32 sv[8] = {k / 4 != WARP_KEY_NONE, (VkBool32)(k % 4 == 1), (VkBool32)(k % 4 >= 2), (VkBool32)(k % 4 == 3), lift,
		                  k / 4 >= WARP_KEY_BAKED, VK_FALSE, k / 4 == WARP_KEY_PLAIN};
		VkSpecializationInfo si = {8, me, sizeof(sv), sv};
		VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &si},
		};
		VkGraphicsPipelineCreateInfo gpci = *base;
		gpci.pStages = st;
		gpci.pVertexInputState = &vi;
		gpci.layout = V->comp_pl;
		if (vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &P->comp[k / 4][k % 4]) !=
		    VK_SUCCESS) {
			P->comp[k / 4][k % 4] = VK_NULL_HANDLE;
		}
	}
	for (int k = 0; k < 8; k++) {
		VkBool32 sv[8] = {k / 2 != WARP_KEY_NONE, (VkBool32)(k % 2), VK_FALSE, VK_TRUE, lift, k / 2 >= WARP_KEY_BAKED, VK_FALSE, k / 2 == WARP_KEY_PLAIN};
		VkSpecializationInfo si = {8, me, sizeof(sv), sv};
		VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &si},
		};
		VkGraphicsPipelineCreateInfo gpci = *base;
		gpci.pStages = st;
		gpci.pVertexInputState = &vi;
		gpci.layout = V->comp_pl;
		if (vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &P->comp_inner[k / 2][k % 2]) !=
		    VK_SUCCESS) {
			P->comp_inner[k / 2][k % 2] = VK_NULL_HANDLE;
		}
	}
	for (int k = 0; k < 8; k++) {
		VkBool32 sv[8] = {k / 2 != WARP_KEY_NONE, VK_FALSE, (VkBool32)(k % 2), VK_TRUE, lift, k / 2 >= WARP_KEY_BAKED, VK_TRUE, k / 2 == WARP_KEY_PLAIN};
		VkSpecializationInfo si = {8, me, sizeof(sv), sv};
		VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &si},
		};
		VkGraphicsPipelineCreateInfo gpci = *base;
		gpci.pStages = st;
		gpci.pVertexInputState = &vi;
		gpci.layout = V->comp_pl;
		if (vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &P->comp_core[k / 2][k % 2]) != VK_SUCCESS) {
			P->comp_core[k / 2][k % 2] = VK_NULL_HANDLE;
		}
	}
	// the cells of a panel read from its own texture
	VkShaderModuleCreateInfo gsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_page_frag_spv), .pCode = q1_page_frag_spv};
	VkShaderModule gs = VK_NULL_HANDLE;
	if (V->page_pl != VK_NULL_HANDLE && vk->vkCreateShaderModule(vk->device, &gsci, NULL, &gs) == VK_SUCCESS) {
		bool all = true;
		VkSpecializationMapEntry pe[6]; // FREE, EDGE, PIC, LIFT, KEYED, BAKED
		for (uint32_t k = 0; k < 6; k++) {
			pe[k] = (VkSpecializationMapEntry){k, k * (uint32_t)sizeof(VkBool32), sizeof(VkBool32)};
		}
		for (int k = 0; k < WARP_PAGE_PIPES; k++) { // (nothing under it, a picture, a keyed one, one with its key taken out)
			const int under = k / 3;
			VkBool32 sv[6] = {k % 3 == WARP_PAGE_FREE, k % 3 == WARP_PAGE_EDGE, under > 0, lift, under > 1, under == 3};
			VkSpecializationInfo si = {6, pe, sizeof(sv), sv};
			VkPipelineShaderStageCreateInfo st[2] = {
			    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
			    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, gs, "main", &si},
			};
			VkGraphicsPipelineCreateInfo gpci = *base;
			gpci.pStages = st;
			gpci.pVertexInputState = &vi;
			gpci.layout = V->page_pl;
			if (vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &P->page[k / 3][k % 3]) != VK_SUCCESS) {
				P->page[k / 3][k % 3] = VK_NULL_HANDLE;
				all = false;
			}
		}
		vk->vkDestroyShaderModule(vk->device, gs, NULL);
		for (int k = 0; k < WARP_PAGE_PIPES && !all; k++) { // (all of them or none: warp_pages looks at the first)
			if (P->page[k / 3][k % 3] != VK_NULL_HANDLE) {
				vk->vkDestroyPipeline(vk->device, P->page[k / 3][k % 3], NULL);
			}
			P->page[k / 3][k % 3] = VK_NULL_HANDLE;
		}
	}
	vk->vkDestroyShaderModule(vk->device, vs, NULL);
	vk->vkDestroyShaderModule(vk->device, fs, NULL);
	if (P->comp[0][0] == VK_NULL_HANDLE) {
		U_LOG_E("mdp: warp: no composition of Steam Link VR's picture (pipelines)");
	}
}

//! Call with D->lock held: the warp's pipelines into V->pipes[lift], `lift`: with the darkest levels lifted
//! (quest1_black_lift.h; lens mode only). False without the frame's own; the others may be missing (null).
//! The controllers' picture over what the panel shows already, in the same pass (quest1_ctrls.h)
static bool
warp_ctrls_pipe(struct mdp_target *t, const VkGraphicsPipelineCreateInfo *base, bool lift, struct warp_pipes *P)
{
	struct vk_bundle *vk = &t->base.c->base.vk;
	const VkShaderModuleCreateInfo ci[2] = {{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(q1_warp_vert_spv), .pCode = q1_warp_vert_spv},
	                                        {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(q1_ctrls_frag_spv), .pCode = q1_ctrls_frag_spv}};
	VkShaderModule m[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
	const VkBool32 lift_value = lift;
	const VkSpecializationMapEntry me = {4, 0, sizeof(VkBool32)}; // LIFT
	const VkSpecializationInfo si = {1, &me, sizeof(lift_value), &lift_value};
	const VkPipelineColorBlendAttachmentState over = {VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
	                                                  VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD, 0xf};
	const VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &over};
	VkResult r = vk->vkCreateShaderModule(vk->device, &ci[0], NULL, &m[0]);
	r = r == VK_SUCCESS ? vk->vkCreateShaderModule(vk->device, &ci[1], NULL, &m[1]) : r;
	if (r == VK_SUCCESS) {
		const VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, m[0], "main", NULL},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, m[1], "main", &si},
		};
		VkGraphicsPipelineCreateInfo gp = *base;
		gp.pStages = st;
		gp.pColorBlendState = &cb;
		gp.layout = t->direct.vk.ctrls_pl;
		r = vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gp, NULL, &P->ctrls);
	}
	P->ctrls = r == VK_SUCCESS ? P->ctrls : VK_NULL_HANDLE;
	for (int k = 0; k < 2; k++) {
		if (m[k] != VK_NULL_HANDLE) {
			vk->vkDestroyShaderModule(vk->device, m[k], NULL);
		}
	}
	return r == VK_SUCCESS;
}

static bool
warp_make_pipes(struct mdp_target *t, bool lift)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;
	struct warp_pipes *P = &V->pipes[lift];
	VkShaderModuleCreateInfo vsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_warp_vert_spv), .pCode = q1_warp_vert_spv};
	// three samples (one per channel) only when the warp does the lens' chromatic aberration
	VkShaderModuleCreateInfo fsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = D->lens ? sizeof(q1_warp_frag_spv) : sizeof(q1_warp_frag1_spv),
	                                 .pCode = D->lens ? q1_warp_frag_spv : q1_warp_frag1_spv};
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	if (vk->vkCreateShaderModule(vk->device, &vsci, NULL, &vs) != VK_SUCCESS ||
	    vk->vkCreateShaderModule(vk->device, &fsci, NULL, &fs) != VK_SUCCESS) {
		if (vs != VK_NULL_HANDLE) {
			vk->vkDestroyShaderModule(vk->device, vs, NULL);
		}
		U_LOG_E("mdp: warp: shaders failed");
		return false;
	}
	const VkBool32 lift_value = lift;
	const VkSpecializationMapEntry lift_entry = {4, 0, sizeof(VkBool32)}; // LIFT
	const VkSpecializationInfo lift_info = {1, &lift_entry, sizeof(lift_value), &lift_value};
	const VkSpecializationInfo *spec = D->lens ? &lift_info : NULL; // (q1_warp_frag1_spv has none)
	VkPipelineShaderStageCreateInfo stages[2] = {
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", spec},
	};
	VkVertexInputBindingDescription vb = {0, WARP_VTX_FLOATS * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
	VkVertexInputAttributeDescription va[4] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
	                                           {1, 0, VK_FORMAT_R32G32_SFLOAT, 2 * sizeof(float)},
	                                           {2, 0, VK_FORMAT_R32G32_SFLOAT, 4 * sizeof(float)},
	                                           {3, 0, VK_FORMAT_R32G32_SFLOAT, 6 * sizeof(float)}};
	VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
	                                           .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
	                                           .vertexAttributeDescriptionCount = 4, .pVertexAttributeDescriptions = va};
	VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
	                                             .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
	                                        .viewportCount = 1, .scissorCount = 1};
	VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
	                                             .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
	                                             .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f};
	VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
	                                           .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
	VkPipelineColorBlendAttachmentState cba = {.colorWriteMask = 0xf};
	VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
	                                          .attachmentCount = 1, .pAttachments = &cba};
	VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
	                                       .dynamicStateCount = 2, .pDynamicStates = dyn};
	VkGraphicsPipelineCreateInfo gpci = {
	    .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
	    .stageCount = 2,
	    .pStages = stages,
	    .pVertexInputState = &vi,
	    .pInputAssemblyState = &ia,
	    .pViewportState = &vp,
	    .pRasterizationState = &rs,
	    .pMultisampleState = &ms,
	    .pColorBlendState = &cb,
	    .pDynamicState = &ds,
	    .layout = V->pl,
	    .renderPass = V->rp,
	};
	VkResult r = vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &P->warp);
	vk->vkDestroyShaderModule(vk->device, vs, NULL);
	vk->vkDestroyShaderModule(vk->device, fs, NULL);
	if (r != VK_SUCCESS) {
		P->warp = VK_NULL_HANDLE;
		U_LOG_E("mdp: warp: vkCreateGraphicsPipelines: %d", r);
		return false;
	}
	if (!D->lens) {
		return true;
	}
	if (V->hud_pl != VK_NULL_HANDLE) {
		VkShaderModuleCreateInfo hvsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		                                  .codeSize = sizeof(q1_warp_hudc_vert_spv), .pCode = q1_warp_hudc_vert_spv};
		VkShaderModuleCreateInfo hfsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		                                  .codeSize = sizeof(q1_warp_hudc_frag_spv), .pCode = q1_warp_hudc_frag_spv};
		VkShaderModule hvs = VK_NULL_HANDLE, hfs = VK_NULL_HANDLE;
		// the frame's mesh (binding 0, as the warp's) and the overlays' (binding 1: its three texture coordinates)
		VkVertexInputBindingDescription hvb[2] = {{0, WARP_VTX_FLOATS * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX},
		                                          {1, WARP_VTX_FLOATS * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX}};
		VkVertexInputAttributeDescription hva[7] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
		                                            {1, 0, VK_FORMAT_R32G32_SFLOAT, 2 * sizeof(float)},
		                                            {2, 0, VK_FORMAT_R32G32_SFLOAT, 4 * sizeof(float)},
		                                            {3, 0, VK_FORMAT_R32G32_SFLOAT, 6 * sizeof(float)},
		                                            {4, 1, VK_FORMAT_R32G32_SFLOAT, 2 * sizeof(float)},
		                                            {5, 1, VK_FORMAT_R32G32_SFLOAT, 4 * sizeof(float)},
		                                            {6, 1, VK_FORMAT_R32G32_SFLOAT, 6 * sizeof(float)}};
		VkPipelineVertexInputStateCreateInfo hvi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
		                                            .vertexBindingDescriptionCount = 2, .pVertexBindingDescriptions = hvb,
		                                            .vertexAttributeDescriptionCount = 7, .pVertexAttributeDescriptions = hva};
		VkPipelineShaderStageCreateInfo hstages[2] = {stages[0], stages[1]};
		VkGraphicsPipelineCreateInfo hgpci = gpci;
		hgpci.pStages = hstages;
		hgpci.pVertexInputState = &hvi;
		hgpci.layout = V->hud_pl;
		if (vk->vkCreateShaderModule(vk->device, &hvsci, NULL, &hvs) == VK_SUCCESS &&
		    vk->vkCreateShaderModule(vk->device, &hfsci, NULL, &hfs) == VK_SUCCESS) {
			hstages[0].module = hvs;
			hstages[1].module = hfs;
			if (vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &hgpci, NULL, &P->hud) != VK_SUCCESS) {
				P->hud = VK_NULL_HANDLE;
			}
		}
		if (hvs != VK_NULL_HANDLE) {
			vk->vkDestroyShaderModule(vk->device, hvs, NULL);
		}
		if (hfs != VK_NULL_HANDLE) {
			vk->vkDestroyShaderModule(vk->device, hfs, NULL);
		}
	}
	if (P->hud == VK_NULL_HANDLE) {
		U_LOG_E("mdp: warp: no pipeline for the head-locked overlays: they stay in the frame");
	}
	if (V->comp_pl != VK_NULL_HANDLE) {
		warp_compose_pipes(t, &gpci, lift, P);
	}
	if (V->ctrls_pl != VK_NULL_HANDLE && !warp_ctrls_pipe(t, &gpci, lift, P)) {
		U_LOG_E("mdp: warp: no pipeline for the controllers' picture");
	}
	return true;
}

static void
warp_free_pipes(struct vk_bundle *vk, struct warp_pipes *P)
{
	_Static_assert(sizeof(*P) % sizeof(VkPipeline) == 0, "nothing but pipelines in it");
	VkPipeline *all = (VkPipeline *)P;
	for (size_t k = 0; k < sizeof(*P) / sizeof(VkPipeline); k++) {
		if (all[k] != VK_NULL_HANDLE) {
			vk->vkDestroyPipeline(vk->device, all[k], NULL);
		}
		all[k] = VK_NULL_HANDLE;
	}
}

//! Call with D->lock held, from warp_render: whether the pipelines that lift the darkest levels are there. Made when first
//! asked for: who leaves the setting off has neither their memory nor their compilation, and switching it on may hold
//! the picture for a moment, once. All of them or none: part of the pictures lifted would be worse than none.
static bool
warp_lift_ready(struct mdp_target *t)
{
	struct direct_vk *V = &t->direct.vk;
	if (V->lift_made || V->lift_failed) {
		return V->lift_made;
	}
	int64_t t0 = os_monotonic_get_ns();
	const struct warp_pipes *off = &V->pipes[0];
	struct warp_pipes *on = &V->pipes[1];
	bool ok = warp_make_pipes(t, true) && (off->hud == VK_NULL_HANDLE || on->hud != VK_NULL_HANDLE);
	for (int k = 0; k < 16; k++) {
		ok = ok && (off->comp[k / 4][k % 4] == VK_NULL_HANDLE || on->comp[k / 4][k % 4] != VK_NULL_HANDLE);
	}
	for (int k = 0; k < WARP_PAGE_PIPES; k++) {
		ok = ok && (off->page[k / 3][k % 3] == VK_NULL_HANDLE || on->page[k / 3][k % 3] != VK_NULL_HANDLE);
	}
	for (int k = 0; k < 8; k++) {
		ok = ok && (off->comp_inner[k / 2][k % 2] == VK_NULL_HANDLE || on->comp_inner[k / 2][k % 2] != VK_NULL_HANDLE);
		ok = ok && (off->comp_core[k / 2][k % 2] == VK_NULL_HANDLE || on->comp_core[k / 2][k % 2] != VK_NULL_HANDLE);
	}
	V->lift_made = ok;
	V->lift_failed = !ok;
	if (!ok) {
		warp_free_pipes(&t->base.c->base.vk, on);
		U_LOG_E("mdp: warp: no pipelines to lift the darkest levels: they stay as they are");
		return false;
	}
	U_LOG_W("mdp: warp: the darkest levels can be lifted (pipelines made in %.0f ms)",
	        (double)(os_monotonic_get_ns() - t0) / 1e6);
	return true;
}

static void
warp_unmake(struct mdp_target *t);
static bool
warp_make(struct mdp_target *t);

//! Call with D->lock held: whether the warp's objects are there. Made when first asked for; when that fails, what was made goes, and it is
//! tried again later (MDP_AGAIN_NS).
static bool
warp_init(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	if (D->vk.ready) {
		return true;
	}
	if (!t->has_init_vulkan || D->height == 0 ||
	    (D->vk.failed_ns != 0 && os_monotonic_get_ns() - D->vk.failed_ns < MDP_AGAIN_NS)) {
		return false;
	}
	if (warp_make(t)) {
		D->vk.failed_ns = 0;
		return true;
	}
	warp_unmake(t);
	D->vk.failed_ns = os_monotonic_get_ns();
	return false;
}

static bool
warp_make(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;

	VkAttachmentDescription att = {
	    .format = VK_FORMAT_R8G8B8A8_UNORM,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, // black where no cell is drawn (warp_split)
	    .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
	    .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	    .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
	    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	    .finalLayout = VK_IMAGE_LAYOUT_GENERAL,
	};
	VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
	                            .pColorAttachments = &ref};
	VkRenderPassCreateInfo rpci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
	                               .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub};
	VkSamplerCreateInfo sci = {
	    .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
	    .magFilter = VK_FILTER_LINEAR,
	    .minFilter = VK_FILTER_LINEAR,
	    .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
	    .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
	    .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
	    .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
	    .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,
	};
	VkDescriptorSetLayoutBinding bind = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
	VkDescriptorSetLayoutCreateInfo dslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	                                         .bindingCount = 1, .pBindings = &bind};
	// a set per source buffer, and per buffer of head-locked overlays one more of two (see warp_render); a set per
	// stream buffer, and the two of the stream's composition and the two of a panel's cells (three images each)
	VkDescriptorPoolSize psz = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	                            2 * (Q1D_MAX_IMAGES + 3 * Q1D_HUD_SETS) + Q1D_STREAM_BUFS + 4 * 4};
	VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
	                                   .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
	                                   .maxSets = 2 * (Q1D_MAX_IMAGES + 2 * Q1D_HUD_SETS) + Q1D_STREAM_BUFS + 4,
	                                   .poolSizeCount = 1,
	                                   .pPoolSizes = &psz};
	VkSamplerCreateInfo hsci = sci;
	hsci.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
	if (vk->vkCreateRenderPass(vk->device, &rpci, NULL, &V->rp) != VK_SUCCESS ||
	    vk->vkCreateSampler(vk->device, &sci, NULL, &V->sampler) != VK_SUCCESS ||
	    vk->vkCreateSampler(vk->device, &hsci, NULL, &V->hud_sampler) != VK_SUCCESS ||
	    vk->vkCreateDescriptorSetLayout(vk->device, &dslci, NULL, &V->dsl) != VK_SUCCESS ||
	    vk->vkCreateDescriptorPool(vk->device, &dpci, NULL, &V->dpool) != VK_SUCCESS) {
		U_LOG_E("mdp: warp: render pass, sampler or descriptors failed");
		return false;
	}
	// the push constant: the lift of the darkest levels (only the lifted pipelines read it, only they are given it)
	const VkPushConstantRange lift_range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 2 * sizeof(float)};
	VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
	                                   .pSetLayouts = &V->dsl, .pushConstantRangeCount = 1,
	                                   .pPushConstantRanges = &lift_range};
	if (vk->vkCreatePipelineLayout(vk->device, &plci, NULL, &V->pl) != VK_SUCCESS) {
		U_LOG_E("mdp: warp: pipeline layout failed");
		return false;
	}
	if (D->lens) {
		// the head-locked overlays (lens mode only: they come with the eye renders), with the frame, per channel
		VkDescriptorSetLayoutBinding hb[2] = {
		    {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
		    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
		};
		VkDescriptorSetLayoutCreateInfo hdslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		                                          .bindingCount = 2, .pBindings = hb};
		if (vk->vkCreateDescriptorSetLayout(vk->device, &hdslci, NULL, &V->hud_dsl) == VK_SUCCESS) {
			plci.pSetLayouts = &V->hud_dsl;
			if (vk->vkCreatePipelineLayout(vk->device, &plci, NULL, &V->hud_pl) != VK_SUCCESS) {
				V->hud_pl = VK_NULL_HANDLE;
			}
		}
		const VkPushConstantRange cr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4 * sizeof(float)};
		VkPipelineLayoutCreateInfo cplci = plci;
		cplci.pSetLayouts = &V->dsl;
		cplci.pPushConstantRanges = &cr;
		if (vk->vkCreatePipelineLayout(vk->device, &cplci, NULL, &V->ctrls_pl) != VK_SUCCESS) {
			V->ctrls_pl = VK_NULL_HANDLE;
		}
		if (!warp_compose_init(t)) {
			U_LOG_E("mdp: warp: no composition of Steam Link VR's picture (layout, descriptors)");
		}
	}
	if (!warp_make_pipes(t, false)) {
		return false;
	}

	// vertices (host visible): the two halves' meshes, rewritten for every warp, then the two of the head-locked
	// overlays (made once), then the two of Steam Link VR's picture (rewritten for every warp that composites it) and
	// the two of a panel read from its own texture (the same) and the two of the controllers' picture; indices
	const uint32_t nverts = 10 * WARP_ALL;
	V->nidx = Q1_SPLIT_CELLS * 6;
	VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = nverts * WARP_VTX_FLOATS * sizeof(float),
	                          .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	VkBufferCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 4 * V->nidx * sizeof(uint16_t),
	                          .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	VkBuffer *bufs[2] = {&V->vbuf, &V->ibuf};
	VkDeviceMemory *mems[2] = {&V->vmem, &V->imem};
	VkBufferCreateInfo *bcis[2] = {&bci, &ici};
	for (int k = 0; k < 2; k++) {
		VkMemoryRequirements mr;
		if (vk->vkCreateBuffer(vk->device, bcis[k], NULL, bufs[k]) != VK_SUCCESS) {
			return false;
		}
		vk->vkGetBufferMemoryRequirements(vk->device, *bufs[k], &mr);
		uint32_t type = warp_memory_type(vk, mr.memoryTypeBits,
		                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
		VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
		                            .memoryTypeIndex = type};
		void *map = NULL;
		if (type == UINT32_MAX || vk->vkAllocateMemory(vk->device, &mai, NULL, mems[k]) != VK_SUCCESS ||
		    vk->vkBindBufferMemory(vk->device, *bufs[k], *mems[k], 0) != VK_SUCCESS ||
		    vk->vkMapMemory(vk->device, *mems[k], 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS) {
			U_LOG_E("mdp: warp: vertex buffers failed");
			return false;
		}
		if (k == 0) {
			V->vptr = map;
		} else {
			V->iptr = map;
		}
	}

	VkCommandPoolCreateInfo cpci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
	                                .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
	                                .queueFamilyIndex = vk->main_queue->family_index};
	VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VkQueryPoolCreateInfo qpci = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
	                              .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2};
	if (vk->vkCreateCommandPool(vk->device, &cpci, NULL, &V->cpool) != VK_SUCCESS ||
	    vk->vkCreateFence(vk->device, &fci, NULL, &V->fence) != VK_SUCCESS ||
	    vk->vkCreateQueryPool(vk->device, &qpci, NULL, &V->qp) != VK_SUCCESS) {
		U_LOG_E("mdp: warp: command pool, fence or queries failed");
		return false;
	}
	const VkSemaphoreCreateInfo seci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
	if (vk->vkImportSemaphoreFdKHR == NULL || vk->vkCreateSemaphore(vk->device, &seci, NULL, &V->pic_done) != VK_SUCCESS) {
		V->pic_done = VK_NULL_HANDLE; // (waited for on the CPU)
	}
	if (vk->vkImportSemaphoreFdKHR == NULL || vk->vkCreateSemaphore(vk->device, &seci, NULL, &V->ctrls_done) != VK_SUCCESS) {
		V->ctrls_done = VK_NULL_HANDLE;
	}
	VkCommandBufferAllocateInfo cbai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
	                                    .commandPool = V->cpool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
	                                    .commandBufferCount = 1};
	if (vk->vkAllocateCommandBuffers(vk->device, &cbai, &V->cmd) != VK_SUCCESS) {
		return false;
	}

	// the output buffers: one per panel, as the layer's
	for (int k = 0; k < WARP_OUT_SETS; k++) {
		for (int h = 0; h < 2; h++) {
			struct direct_buf *b = &D->out[k][h];
			AHardwareBuffer_Desc desc = {
			    .width = MDP_HALF,
			    .height = D->height,
			    .layers = 1,
			    .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
			    .usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
			             AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY,
			};
			// UBWC outputs (gralloc's vendor usage bit, AHARDWAREBUFFER_USAGE_VENDOR_0): the warp pass costs
			// ~2.6 ms of GPU instead of ~3.9 ms into linear buffers (2026-11-02). QUEST1_WARP_USAGE=<hex>
			// replaces the extra usage bits (0: linear outputs).
			const char *ue = getenv("QUEST1_WARP_USAGE");
			desc.usage |= ue != NULL ? strtoull(ue, NULL, 16) : 0x10000000u;
			if (AHardwareBuffer_allocate(&desc, &b->ahb) != 0) {
				U_LOG_E("mdp: warp: AHardwareBuffer_allocate failed");
				return false;
			}
			AHardwareBuffer_describe(b->ahb, &desc);
			const mdp_native_handle *nh = t->get_native_handle(b->ahb);
			b->fd = nh->data[0];
			b->ubwc = ((uint32_t)nh->data[3] & PRIV_FLAGS_UBWC_ALIGNED) != 0;
			b->stride_px = desc.stride;
			if (!warp_import(t, b, true)) {
				U_LOG_E("mdp: warp: output import failed");
				return false;
			}
		}
	}
	U_LOG_W("mdp: warp ready: %d x 2 output buffers %ux%u (%s), %dx%d grid", WARP_OUT_SETS, MDP_HALF, D->height,
	        D->out[0][0].ubwc ? "UBWC" : "linear", WARP_GRID, WARP_GRID);
	__atomic_store_n(&mdp_ctrls, V->pipes[0].ctrls != VK_NULL_HANDLE && D->lens, __ATOMIC_RELAXED);
	V->ready = true;
	return true;
}

//! Call with D->lock held, GPU idle: free everything of warp_init and the imports.
static void
warp_free(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	if (!t->has_init_vulkan) {
		return;
	}
	warp_settle(t, U_TIME_1S_IN_NS); // (a warp that did not finish in its tick)
	for (int i = 0; i < Q1D_MAX_IMAGES; i++) {
		for (int h = 0; h < 2; h++) {
			warp_free_buf_vk(vk, D->vk.dpool, &D->buf[i][h]);
		}
	}
	for (int k = 0; k < Q1D_HUD_SETS; k++) {
		for (int h = 0; h < 2; h++) {
			warp_free_buf_vk(vk, D->vk.dpool, &D->hud[k][h]);
		}
	}
	for (int k = 0; k < Q1D_STREAM_BUFS; k++) {
		warp_free_buf_vk(vk, D->vk.dpool, &D->stream[k]);
	}
	for (uint32_t k = 0; k < Q1D_PAGES; k++) {
		warp_free_page(t, k);
	}
	warp_unmake(t);
}

//! What warp_make made, all of it or the part it came to.
static void
warp_unmake(struct mdp_target *t)
{
	__atomic_store_n(&mdp_ctrls, 0, __ATOMIC_RELAXED);
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;
	for (int k = 0; k < WARP_OUT_SETS; k++) {
		for (int h = 0; h < 2; h++) {
			struct direct_buf *b = &D->out[k][h];
			warp_free_buf_vk(vk, D->vk.dpool, b);
			if (b->ahb != NULL) {
				AHardwareBuffer_release(b->ahb);
			}
			*b = (struct direct_buf){0};
		}
	}
	if (V->vmem != VK_NULL_HANDLE && V->vptr != NULL) {
		vk->vkUnmapMemory(vk->device, V->vmem);
	}
	if (V->imem != VK_NULL_HANDLE && V->iptr != NULL) {
		vk->vkUnmapMemory(vk->device, V->imem);
	}
	if (V->vbuf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, V->vbuf, NULL);
	if (V->ibuf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, V->ibuf, NULL);
	if (V->vmem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, V->vmem, NULL);
	if (V->imem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, V->imem, NULL);
	if (V->qp != VK_NULL_HANDLE) vk->vkDestroyQueryPool(vk->device, V->qp, NULL);
	if (V->fence != VK_NULL_HANDLE) vk->vkDestroyFence(vk->device, V->fence, NULL);
	if (V->pic_done != VK_NULL_HANDLE) vk->vkDestroySemaphore(vk->device, V->pic_done, NULL);
	if (V->cpool != VK_NULL_HANDLE) vk->vkDestroyCommandPool(vk->device, V->cpool, NULL);
	warp_free_pipes(vk, &V->pipes[0]);
	warp_free_pipes(vk, &V->pipes[1]);
	if (V->hud_pl != VK_NULL_HANDLE) vk->vkDestroyPipelineLayout(vk->device, V->hud_pl, NULL);
	if (V->ctrls_pl != VK_NULL_HANDLE) vk->vkDestroyPipelineLayout(vk->device, V->ctrls_pl, NULL);
	if (V->ctrls_done != VK_NULL_HANDLE) vk->vkDestroySemaphore(vk->device, V->ctrls_done, NULL);
	if (V->hud_dsl != VK_NULL_HANDLE) vk->vkDestroyDescriptorSetLayout(vk->device, V->hud_dsl, NULL);
	if (V->hud_sampler != VK_NULL_HANDLE) vk->vkDestroySampler(vk->device, V->hud_sampler, NULL);
	if (V->page_pl != VK_NULL_HANDLE) vk->vkDestroyPipelineLayout(vk->device, V->page_pl, NULL);
	if (V->comp_pl != VK_NULL_HANDLE) vk->vkDestroyPipelineLayout(vk->device, V->comp_pl, NULL);
	if (V->comp_dsl != VK_NULL_HANDLE) vk->vkDestroyDescriptorSetLayout(vk->device, V->comp_dsl, NULL);
	if (V->comp_sampler != VK_NULL_HANDLE) vk->vkDestroySampler(vk->device, V->comp_sampler, NULL);
	if (V->pl != VK_NULL_HANDLE) vk->vkDestroyPipelineLayout(vk->device, V->pl, NULL);
	if (V->dpool != VK_NULL_HANDLE) vk->vkDestroyDescriptorPool(vk->device, V->dpool, NULL);
	if (V->dsl != VK_NULL_HANDLE) vk->vkDestroyDescriptorSetLayout(vk->device, V->dsl, NULL);
	if (V->sampler != VK_NULL_HANDLE) vk->vkDestroySampler(vk->device, V->sampler, NULL);
	if (V->rp != VK_NULL_HANDLE) vk->vkDestroyRenderPass(vk->device, V->rp, NULL);
	free(V->hud_cpu);
	*V = (struct direct_vk){0};
}

//! Call with D->lock held: a free output set (no commit shows it), or -1.
static int
warp_free_set(struct mdp_direct *D)
{
	for (int k = 0; k < WARP_OUT_SETS; k++) {
		bool used = false;
		for (int c = 0; c < DIRECT_COMMITS; c++) {
			used |= D->commits[c].out == k && (D->commits[c].release_fence >= 0 || D->commits[c].retire_fence >= 0);
		}
		if (!used) {
			return k;
		}
	}
	return -1;
}

//! Reads WARP_LENS_FILE and the views' tangent extents once (D->lens).
static void
warp_lens_setup(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	if (D->lens_read) {
		return;
	}
	D->lens_read = true;
	FILE *lf = fopen(WARP_LENS_FILE, "r");
	int mode = lf != NULL ? fgetc(lf) : 0;
	if (lf != NULL) {
		fclose(lf);
	}
	// "1": vrcompositor's distortion pass is an identity copy; "2" (scene mode): the layer hands over the eye renders
	// themselves, whatever their size (in_w x in_h), and drops that pass
	D->lens = mode == '1' || mode == '2' || D->in_w != MDP_HALF;
	struct xrt_device *xdev = t->base.c->xdev;
	if (D->lens && (xdev == NULL || xdev->hmd == NULL)) {
		U_LOG_E("mdp: warp: no HMD views, the lens distortion stays with SteamVR");
		D->lens = false;
	}
	if (!D->lens) {
		return;
	}
	for (int h = 0; h < 2; h++) {
		// driver_quest1 projects the view's angles (its QUEST1_DIRECT_FLIP 16 swaps up and down in its
		// downward-running tangents: the same extent)
		const struct xrt_fov *f = &xdev->hmd->distortion.fov[1 - h];
		D->tan_l[h] = tanf(f->angle_left);
		D->tan_r[h] = tanf(f->angle_right);
		D->tan_u[h] = tanf(f->angle_up);
		D->tan_d[h] = tanf(f->angle_down);
	}
	U_LOG_W("mdp: warp: lens distortion here (%s): view 0 tangents l %.3f r %.3f u %.3f d %.3f", WARP_LENS_FILE,
	        D->tan_l[1], D->tan_r[1], D->tan_u[1], D->tan_d[1]);
}

//! Call with D->lock held, while the panels show nothing of ours: the warp's objects are made as soon as vrcompositor's buffers are there. Made
//! at the first frame shown, they held it for 1.5 to 3.2 s (12 starts on 2026-12-26), so the first time the headset was put on after a start the
//! panels stayed black that long (user: "one or two seconds before anything shows"), and a start with the headset on ended with it.
static void
warp_prepare(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	bool there = false;
	for (int i = 0; i < Q1D_MAX_IMAGES && !D->vk.ready && !there; i++) {
		there = D->buf[i][1].ahb != NULL;
	}
	if (!there) {
		return;
	}
	warp_lens_setup(t);
	if (D->lens || !D->knobs.off) {
		warp_init(t);
	}
}
