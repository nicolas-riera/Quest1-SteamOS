// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// comp_window_mdp_tick.c: part of comp_window_mdp.c (included there, not built alone):
// the vsync thread's fences and its per-vsync work for direct frames.

/*!
 * Vsync thread, before it waits: file descriptors of the commits to watch: the retire fence signals
 * when the commit is on the panels (frame displayed), the release fence when it was replaced
 * (image free). Returns how many were put in p.
 */
static int
direct_collect_fences(struct mdp_target *t, struct pollfd *p, int max)
{
	struct mdp_direct *D = &t->direct;
	int n = 0;
	pthread_mutex_lock(&D->lock);
	for (int c = 0; c < DIRECT_COMMITS && n + 2 <= max; c++) {
		if (D->commits[c].retire_fence >= 0) {
			p[n++] = (struct pollfd){D->commits[c].retire_fence, POLLIN, 0};
		}
		if (D->commits[c].release_fence >= 0) {
			p[n++] = (struct pollfd){D->commits[c].release_fence, POLLIN, 0};
		}
	}
	pthread_mutex_unlock(&D->lock);
	return n;
}

//! After the wait: handle the signaled fences of direct_collect_fences.
static void
direct_handle_fences(struct mdp_target *t, const struct pollfd *p, int n)
{
	struct mdp_direct *D = &t->direct;
	pthread_mutex_lock(&D->lock);
	for (int k = 0; k < n; k++) {
		if (p[k].revents == 0) {
			continue;
		}
		for (int c = 0; c < DIRECT_COMMITS; c++) {
			if (D->commits[c].retire_fence == p[k].fd) {
				direct_displayed(D, D->commits[c].frame);
				close_fd(&D->commits[c].retire_fence);
			} else if (D->commits[c].release_fence == p[k].fd) {
				close_fd(&D->commits[c].release_fence);
				D->commits[c].image = -1;
				D->commits[c].out = -1;
			}
		}
	}
	direct_release_unused(D);
	direct_release_pictures(D);
	pthread_mutex_unlock(&D->lock);
}

//! The frame a commit reports as displayed when it retires (0 none). Only the "retire" ack mode uses the retire
//! fence; the others report the frame themselves (`direct_ack_early`: at the commit, or at the next vsync, which
//! is when the commit is latched). Reusing a buffer never depends on this ack: the layer gets a buffer back
//! with Q1D_RELEASE, sent when the commit's release fence has signaled (direct_release_unused).
static uint64_t
direct_ack_frame(struct mdp_direct *D)
{
	return D->fresh && D->knobs.ack_mode == 0 ? D->latest_frame.frame : 0;
}

static void
direct_ack_early(struct mdp_direct *D)
{
	if (!D->fresh || D->knobs.ack_mode == 0) {
		return;
	}
	if (D->knobs.ack_mode == 1) {
		direct_displayed(D, D->latest_frame.frame);
	} else {
		if (D->ack_pending != 0) {
			direct_displayed(D, D->ack_pending); // a newer frame replaced it before its vsync
		}
		D->ack_pending = D->latest_frame.frame;
	}
}

/*!
 * Vsync thread, every wake-up (`vsync` when a vsync event came, else 0): puts the frames on the panels.
 * Called without the vsync thread's mutex.
 *
 * At a vsync, the next one shows what is committed now: a fresh frame of the layer whose render pose
 * is close to the head pose of that time is committed as it is (no copy, no GPU); otherwise the latest
 * frame is warped to that pose (every vsync, so a frame that stays is re-projected again and again).
 */
static void
direct_tick(struct mdp_target *t, int64_t vsync)
{
	struct mdp_direct *D = &t->direct;
	if (D->client_fd < 0) {
		return;
	}
	int64_t entered = os_monotonic_get_ns();
	pthread_mutex_lock(&D->lock);
	if (D->client_fd < 0) {
		pthread_mutex_unlock(&D->lock);
		return;
	}
	int64_t now = os_monotonic_get_ns();
	const int64_t period = mdp_period_ns();
	if (__atomic_exchange_n(&mdp_refresh.changed, 0, __ATOMIC_ACQUIRE)) {
		D->need_refresh = true; // the kernel changes the rate after a commit
	}
	warp_read_knobs(D, now);
	os_thread_helper_lock(&t->vsync_thread);
	const bool lit = t->unblanked;
	os_thread_helper_unlock(&t->vsync_thread);
	if (!lit) {
		warp_prepare(t);
		now = os_monotonic_get_ns();
	}
	os_thread_helper_lock(&t->vsync_thread);
	bool worn = t->worn;
	// just put on: a frame made since, or none for MDP_PUTON_WAIT_NS (the newest one may be from the idle 2 a second)
	bool fresh = t->unblanked || D->latest_frame.time_ns >= t->worn_ns || now - t->worn_ns > MDP_PUTON_WAIT_NS;
	if (worn && D->latest >= 0 && fresh) {
		t->last_present_ns = now; // keeps the panels on (see the vsync thread)
		if (!t->unblanked) {
			set_panels_locked(t, true);
			D->need_refresh = true;
		}
	}
	bool on = t->unblanked && worn;
	os_thread_helper_unlock(&t->vsync_thread);
	if (vsync > 0 && on) {
		if (D->prev_vsync > 0 && vsync - D->prev_vsync > period * 3 / 2) {
			D->stats.gaps += (uint32_t)((vsync - D->prev_vsync + period / 2) / period) - 1;
		}
		double wake = (double)(now - vsync - D->tick_offset_ns) / 1e6;
		D->stats.wake_ms_max = wake > D->stats.wake_ms_max ? wake : D->stats.wake_ms_max;
	}
	if (vsync > 0) {
		D->prev_vsync = on ? vsync : 0;
		D->last_tick_ns = on ? now : 0;
	}
	if (D->ack_pending != 0 && (vsync > 0 || !on)) {
		direct_displayed(D, D->ack_pending);
		D->ack_pending = 0;
	}

	if (!on) {
		// panels off: nothing is displayed, nothing to wait for
		direct_flush_commits(D);
		if (D->fresh) {
			direct_displayed(D, D->latest_frame.frame);
			D->fresh = false;
		}
		D->pend = -1;
		D->keep = -1;
		D->need_refresh = true;
		D->commit_late = false;
	} else if (vsync > 0 && D->latest >= 0 && D->commit_late) {
		D->commit_late = false; // see commit_late: the last commit is latched at the coming vsync
		D->stats.late_skips++;
	} else if (vsync > 0 && D->latest >= 0) {
		direct_check_predictions(t, now);
		// the older of two frames not shown yet goes first (see pend); `latest` gets the newer back below
		int newest = -1;
		struct direct_frame newest_frame;
		if (q1_frame_queue_tick(&D->queue, D->pend >= 0)) {
			D->pend = -1; // the newer frame now, instead of every frame a period late from here on
			D->stats.caught_up++;
			D->stats.superseded++;
		}
		const int64_t shown_at = vsync + (int64_t)(D->knobs.display_delay_ms * 1e6);
		const struct direct_frame *next = D->pend >= 0 ? &D->pend_frame : &D->latest_frame;
		if (D->fresh && D->keep >= 0 && next->pose_valid && !D->need_refresh && q1_hold_early(&D->hold, shown_at, next->time_ns, period)) {
			// made for the vsync after this one: it waits, with the one behind it, and the frame before is turned once more (quest1_frame_hold.h)
			newest = D->latest;
			newest_frame = D->latest_frame;
			D->latest = D->keep;
			D->latest_frame = D->keep_frame;
			D->fresh = false;
			D->stats.waited++;
		} else if (D->pend >= 0) {
			newest = D->latest;
			newest_frame = D->latest_frame;
			D->latest = D->pend;
			D->latest_frame = D->pend_frame;
			D->pend = -1;
			D->stats.queued++;
		}
		D->keep = -1; // (its buffer goes back after this tick)
		if (direct_take_picture(D, &D->latest_frame, now)) {
			D->need_refresh = true; // (a new picture under the frame shown before is a new view, however still the head)
		}
		if (direct_take_ctrls(D, &D->latest_frame, now)) {
			D->need_refresh = true;
		}
		D->alone = D->latest_frame.stream.buf >= 0 && D->latest_frame.stream.empty && D->latest_frame.hud < 0 && !D->ctrls_show;
		D->tick_mesh_ns = D->tick_wait_ns = D->commit_ioctl_ns = D->tick_took_ns = 0;
		memset(D->tick_st, 0, sizeof(D->tick_st));
		D->tick_gpu_ms = 0;
		warp_lens_setup(t);
		// tracking lost or back: the panels change at once, whether a new frame came or not (head_lost)
		D->lost_now = head_lost(t);
		if (D->lost_now != D->lost_shown) {
			D->need_refresh = true;
		}
		// the lift of the darkest levels switched, or the brightness it follows changed: shown at once too, head still or not
		// (brightness_set: what apply_pcc last gave the panels, from this thread)
		D->lift = D->lens ? q1_black_lift(__atomic_load_n(&mdp_files.black_lift, __ATOMIC_RELAXED) != 0, brightness_set) : 0;
		if (D->lift != D->lift_shown && !D->lost_now) {
			D->need_refresh = true;
		}
		bool commit_raw = D->fresh || D->need_refresh;
		bool warped = false;
		bool want_warp = !D->lost_now && (D->lens || !D->knobs.off) && D->buf[D->latest][1].ahb != NULL;
		if (D->fresh && D->latest_frame.pose_valid) {
			// how late each new frame reaches the panels against the time its pose was predicted for (the same
			// display time as the warp's below): what the warp has to make up for
			double age = (double)(shown_at - D->latest_frame.time_ns) / 1e6;
			struct mdp_direct_stats *st = &D->stats;
			st->age_ms_min = st->age_n == 0 || age < st->age_ms_min ? age : st->age_ms_min;
			st->age_ms_max = st->age_n == 0 || age > st->age_ms_max ? age : st->age_ms_max;
			st->age_ms_sum += age;
			st->age_n++;
			st->age_early += age * 1e6 < -(double)period / 2;
			st->age_late += age * 1e6 > (double)period / 2;
			double report;
			const double way = q1_hold_shown(&D->hold, D->latest_frame.frame, shown_at, D->latest_frame.time_ns, period, D->latest_frame.first_ns);
			if (q1_pose_age_add(&D->pose_age, now, way, &report)) {
				pose_age_tell(report);
			}
		}
		if (want_warp && D->lens && (D->knobs.off || !D->latest_frame.pose_valid)) {
			// undistorted images are never shown as they are: warp by the identity
			static const float identity[4] = {0, 0, 0, 1};
			commit_raw = false;
			if ((D->fresh || D->need_refresh) && warp_init(t)) {
				int o = warp_free_set(D);
				double gpu_ms = 0;
				if (o >= 0 && warp_render(t, o, identity, identity, &gpu_ms) &&
				    direct_commit(t, D->out[o], -1, o, direct_ack_frame(D))) {
					warped = true;
					D->held_frame = D->latest_frame.frame;
					memcpy(D->held_delta, identity, sizeof(identity));
					D->stats.warp_commits++;
				}
			}
		} else if (want_warp) {
			// the pose the frame is shown for: the commit is latched at the next vsync, scanned out from then on
			int64_t display_ns = vsync + (int64_t)(D->knobs.display_delay_ms * 1e6);
			float qd[4], qr[4];
			memcpy(qr, D->latest_frame.q, sizeof(qr));
			float qt[4];
			if (head_orientation(t, display_ns, qd) && head_orientation(t, D->latest_frame.time_ns, qt)) {
				// kept to be checked once display_ns has passed (direct_check_predictions)
				uint32_t pi = D->pred_n++ % 16;
				D->pred[pi].at_ns = display_ns;
				memcpy(D->pred[pi].q, qd, sizeof(qd));

				// the head's speed before the frame's pose time, over the two 50 ms before it (the fastest): o is only
				// learnt while the head is still. One 50 ms span at 15 deg/s let through the turn-arounds of a head
				// tilted back and forth (no net motion over the span, but the largest prediction error): o took
				// estimates 0.7 deg off and the image trembled with the tilt (user, 2026-11-07).
				float speed = 0.0f;
				float qa[4];
				memcpy(qa, qt, sizeof(qa));
				for (int s = 1; s <= 2; s++) {
					float qp[4], cp[4], dq[4];
					if (!head_orientation(t, D->latest_frame.time_ns - s * 50 * (int64_t)U_TIME_1MS_IN_NS, qp)) {
						speed = 1e9f;
						break;
					}
					quat_conj(qp, cp);
					quat_mul(cp, qa, dq);
					float ang = quat_angle_deg(dq);
					ang = ang > 180.0f ? 360.0f - ang : ang;
					speed = fmaxf(speed, ang / 0.05f);
					memcpy(qa, qp, sizeof(qa));
				}
				bool still = speed < 5.0f;
				if (D->latest_frame.frame != D->calibrated_frame && (still || !D->o_valid)) {
					// o: Monado's device space = o * LOCAL (a constant). Each frame gives an estimate off by its
					// pose's prediction error, small while the head is still but large and in the same direction
					// for a whole head turn: averaging those dragged o along and the warp put the image off,
					// seen as distortion while turning (user, 2026-11-07). So only frames rendered while the head
					// is still (see above) are used: a plain mean for the first ones, then a slow average;
					// estimates far from it on several such frames in a row mean LOCAL moved: seed again (a stale
					// o made the warped frames sit off and swing slowly into place, 2026-11-03).
					float cr[4], oe[4];
					quat_conj(qr, cr);
					quat_mul(qt, cr, oe);
					float a = 0.0f;
					if (D->o_valid) {
						float co2[4], rl[4];
						quat_conj(D->o, co2);
						quat_mul(co2, oe, rl);
						a = quat_angle_deg(rl);
						a = a > 180.0f ? 360.0f - a : a;
						D->stats.oe_sum += a;
						D->stats.oe_max = a > D->stats.oe_max ? a : D->stats.oe_max;
						D->stats.oe_n++;
						D->o_far = a > 4.0f ? D->o_far + 1 : 0;
					}
					if (!D->o_valid || D->o_far >= 8) {
						if (D->o_valid) {
							U_LOG_W("mdp: direct: LOCAL moved %.1f deg from the device space, o seeded again", a);
						}
						memcpy(D->o, oe, sizeof(oe));
						D->o_valid = true;
						D->o_n = 1;
						D->o_far = 0;
					} else {
						float dot = D->o[0] * oe[0] + D->o[1] * oe[1] + D->o[2] * oe[2] + D->o[3] * oe[3];
						float k = D->o_n < 20 ? 1.0f / (float)(D->o_n + 1) : 0.05f;
						D->o_n++;
						for (int i = 0; i < 4; i++) {
							D->o[i] += k * ((dot < 0 ? -oe[i] : oe[i]) - D->o[i]);
						}
						quat_normalize(D->o);
					}
					D->calibrated_frame = D->latest_frame.frame;
				}
				float delta[4], delta_top[4], delta_bot[4];
				warp_delta(D, qr, qd, delta);
				memcpy(D->spect_delta, delta, sizeof(delta));
				memcpy(delta_top, delta, sizeof(delta));
				memcpy(delta_bot, delta, sizeof(delta));
				if (D->knobs.scan_ms > 0) {
					// the first and the last row's lighting times (MDP_SCAN_MS)
					float qa[4], qb[4];
					int64_t half = (int64_t)(D->knobs.scan_ms * 0.5e6);
					if (head_orientation(t, display_ns - half, qa) && head_orientation(t, display_ns + half, qb)) {
						warp_delta(D, qr, qa, delta_top);
						warp_delta(D, qr, qb, delta_bot);
					}
				}
				D->stats.ax_sum += fabsf(delta[0]) * 2 * (180.0f / (float)M_PI);
				D->stats.ay_sum += fabsf(delta[1]) * 2 * (180.0f / (float)M_PI);
				D->stats.az_sum += fabsf(delta[2]) * 2 * (180.0f / (float)M_PI);
				float angle = quat_angle_deg(delta);
				D->stats.angle_sum += angle;
				D->stats.angle_max = angle > D->stats.angle_max ? angle : D->stats.angle_max;
				D->stats.angle_n++;
				float rel[4], hc[4];
				quat_conj(D->held_delta, hc);
				quat_mul(hc, delta, rel);
				if (!D->fresh && !D->need_refresh && D->held_frame == D->latest_frame.frame &&
				    quat_angle_deg(rel) < WARP_SKIP_DEG) {
					// the panels show this frame warped to a pose within a fraction of a pixel of this one
					D->stats.skipped++;
					commit_raw = false;
				} else if (!D->lens && D->fresh && angle < D->knobs.thr_deg && D->knobs.yaw_deg == 0) {
					commit_raw = true; // close enough: no GPU work
				} else if (!D->lens && q1_warp_jumped(angle)) {
					// not head motion but a jump of the tracking (quest1_warp_jump.h): the raw commit below shows the
					// frame as it was rendered
					D->stats.wild++;
				} else if (warp_init(t)) {
					if (q1_warp_jumped(angle)) {
						// the same in lens mode, where the warp also does the lens distortion: warped by the identity.
						// Turned by the jump, the view sat to a side with its edge stretched (2026-12-18)
						D->stats.wild++;
						q1_warp_turn(delta, angle, delta);
						q1_warp_turn(delta_top, angle, delta_top);
						q1_warp_turn(delta_bot, angle, delta_bot);
					}
					int o = warp_free_set(D);
					double gpu_ms = 0;
					int64_t t0 = os_monotonic_get_ns();
					D->tick_st[0] = t0;
					if (o >= 0 && warp_render(t, o, delta_top, delta_bot, &gpu_ms)) {
						D->pic_read[1] = D->ctrls_read[1] = -1; // (the GPU is done with this warp, so with the one before)
						D->tick_st[1] = os_monotonic_get_ns();
						warp_snapshot(D, o);
						int64_t tc0 = os_monotonic_get_ns();
						D->tick_st[2] = tc0;
						bool committed = direct_commit(t, D->out[o], -1, o, direct_ack_frame(D));
						D->tick_st[3] = os_monotonic_get_ns();
						spect_tick(t);
						D->stats.commit_ms_sum += (double)(os_monotonic_get_ns() - tc0) / 1e6;
						if (committed) {
							warped = true;
							D->held_frame = D->latest_frame.frame;
							memcpy(D->held_delta, delta, sizeof(delta[0]) * 4);
							D->stats.warp_commits++;
							D->stats.gpu_ms_sum += gpu_ms;
							__atomic_store_n(&mdp_warp_us, (uint32_t)(gpu_ms * 1e3), __ATOMIC_RELAXED);
							D->stats.gpu_ms_max = gpu_ms > D->stats.gpu_ms_max ? gpu_ms : D->stats.gpu_ms_max;
							D->stats.cpu_ms_sum += (double)(os_monotonic_get_ns() - t0) / 1e6;
							if (D->fresh) {
								D->stats.fresh_warped++;
							}
						}
					} else if (o < 0) {
						D->stats.no_set++;
					}
				}
			}
		}
		bool committed = warped;
		if (D->lost_now && commit_raw && direct_commit(t, D->buf[D->latest], D->latest, -1, direct_ack_frame(D))) {
			committed = true;
			if (!D->lost_shown) {
				U_LOG_W("mdp: direct: the head is not tracked: the panels show dark blue");
			}
			D->lost_shown = true;
			D->held_frame = 0; // (shown again, warped, once the head is tracked)
			direct_ack_early(D);
			D->fresh = false;
			D->need_refresh = false;
		} else if (D->lost_now) {
			// (a failed commit is tried again at the next tick)
		} else if (warped) {
			D->lift_shown = D->lift;
			direct_ack_early(D);
			D->fresh = false;
			D->need_refresh = false;
		} else if (commit_raw && !D->lens && direct_commit(t, D->buf[D->latest], D->latest, -1, direct_ack_frame(D))) {
			// (never the eyes as they were rendered, of another size than the panels and without the lens: with no buffer free,
			// or a warp that could not be made, what the panels show stays. 2026-12-24)
			committed = true;
			D->stats.raw_commits++;
			// the panels show this frame as rendered, i.e. warped by the identity: a head that stays still
			// (delta < WARP_SKIP_DEG) needs no warp pass for it (it used to re-warp every raw frame once)
			D->held_frame = D->latest_frame.frame;
			D->held_delta[0] = D->held_delta[1] = D->held_delta[2] = 0;
			D->held_delta[3] = 1;
			direct_ack_early(D);
			D->fresh = false;
			D->need_refresh = false;
		}
		if (committed && !D->lost_now && D->lost_shown) {
			D->lost_shown = false;
			U_LOG_W("mdp: direct: the head is tracked again");
		}
		int64_t done = os_monotonic_get_ns() - vsync;
		if (committed) {
			const int64_t waited = D->commit_ioctl_ns > U_TIME_1MS_IN_NS / 2 ? D->commit_ioctl_ns : 0;
			D->tick_took_ns = done + vsync - entered - waited;
		}
		if (committed && done > period) {
			D->stats.late++;
			__atomic_add_fetch(&mdp_late, 1, __ATOMIC_RELAXED);
			// each one is a frame shown a vsync late (a jump while the head moves): where its time went
			static int64_t log_since;
			static unsigned logged;
			if (now - log_since > 10 * (int64_t)U_TIME_1S_IN_NS) {
				log_since = now;
				logged = 0;
			}
			if (logged++ < 10) {
				U_LOG_W("mdp: direct: late commit, done at vsync + %.2f ms: tick woke %.2f ms late, lock %.2f, mesh %.2f, "
				        "gpu wait %.2f (gpu %.2f), commit ioctl %.2f; at vsync + %.2f warp, %.2f warped, %.2f commit, %.2f committed",
				        (double)done / 1e6, (double)(entered - vsync - D->tick_offset_ns) / 1e6,
				        (double)(now - entered) / 1e6, (double)D->tick_mesh_ns / 1e6, (double)D->tick_wait_ns / 1e6,
				        D->tick_gpu_ms, (double)D->commit_ioctl_ns / 1e6, (double)(D->tick_st[0] - vsync) / 1e6,
				        (double)(D->tick_st[1] - vsync) / 1e6, (double)(D->tick_st[2] - vsync) / 1e6,
				        (double)(D->tick_st[3] - vsync) / 1e6);
			}
		}
		D->commit_late = committed && D->commit_ioctl_ns > U_TIME_1MS_IN_NS && done > period - U_TIME_1MS_IN_NS / 2;
		if (newest >= 0) {
			if (newest_frame.pose_valid && q1_hold_early(&D->hold, shown_at + period, newest_frame.time_ns, period)) {
				D->keep = D->latest; // the one behind it will wait at the next tick
				D->keep_frame = D->latest_frame;
			}
			D->latest = newest;
			D->latest_frame = newest_frame;
			D->fresh = true;
		}
	}
	direct_release_unused(D);
	direct_release_pictures(D);
	if (D->stats.since_ns == 0) {
		D->stats.since_ns = now;
	} else if (now - D->stats.since_ns > 2 * U_TIME_1S_IN_NS) {
		double el = (double)(now - D->stats.since_ns) / 1e9;
		struct mdp_direct_stats *s = &D->stats;
		U_LOG_W("mdp: direct: %.1f/s warped (%.1f/s of them fresh), %.1f/s raw, %.1f/s kept; warp gpu %.2f ms avg (max %.2f), "
		        "cpu %.2f ms (mesh %.2f, gpu wait %.2f, commit %.2f); delta %.2f deg avg (max %.2f), "
		        "per axis x %.2f y %.2f z %.2f; o jitter %.2f deg avg (max %.2f); no free set %u; "
		        "late %u (ticks skipped after one %u), vsyncs missed %u, wake max %.2f ms; shown as rendered (over %.0f deg) %u; pose age %.1f ms avg (%.1f..%.1f, half a period and more early %u, late %u; waited for their vsync %u); tick %.1f ms before the "
		        "vsync, display at vsync + %.1f ms",
		        s->warp_commits / el, s->fresh_warped / el, s->raw_commits / el, s->skipped / el,
		        s->warp_commits ? s->gpu_ms_sum / s->warp_commits : 0.0, s->gpu_ms_max,
		        s->warp_commits ? s->cpu_ms_sum / s->warp_commits : 0.0,
		        s->warp_commits ? s->mesh_ms_sum / s->warp_commits : 0.0,
		        s->warp_commits ? s->wait_ms_sum / s->warp_commits : 0.0,
		        s->warp_commits ? s->commit_ms_sum / s->warp_commits : 0.0, s->angle_n ? s->angle_sum / s->angle_n : 0.0,
		        s->angle_max,
		        s->angle_n ? s->ax_sum / s->angle_n : 0.0, s->angle_n ? s->ay_sum / s->angle_n : 0.0,
		        s->angle_n ? s->az_sum / s->angle_n : 0.0, s->oe_n ? s->oe_sum / s->oe_n : 0.0, s->oe_max,
		        s->no_set, s->late, s->late_skips, s->gaps, s->wake_ms_max, (double)Q1_WARP_MAX_DEG, s->wild, s->age_n ? s->age_ms_sum / s->age_n : 0.0, s->age_ms_min,
		        s->age_ms_max, s->age_early, s->age_late, s->waited, D->tick_offset_ns != 0 ? (double)(period - D->tick_offset_ns) / 1e6 : 0.0,
		        D->knobs.display_delay_ms);
		U_LOG_W("mdp: direct: frames received %.1f/s (%u with head-locked overlays apart, %u over Steam Link VR's picture), shown a period late (queued) %u, "
		        "never shown %u (%u of them to catch up); came after the tick at 0-2 ms %u, 2-4 %u, 4-6 %u, 6-8 %u, 8-10 %u, 10-12 %u, 12+ %u",
		        s->received / el, s->hud, s->composed, s->queued, s->superseded, s->caught_up, s->phase[0], s->phase[1], s->phase[2],
		        s->phase[3], s->phase[4], s->phase[5], s->phase[6]);
		U_LOG_W("mdp: direct: warp prediction error %.3f deg avg (max %.2f), over 0.1 deg %u, 0.25 %u, 0.5 %u of %u",
		        s->perr_n ? s->perr_sum / s->perr_n : 0.0, s->perr_max, s->perr_over[0], s->perr_over[1],
		        s->perr_over[2], s->perr_n);

		if (s->pictures + s->pic_over > 0) {
			U_LOG_W("mdp: direct: the stream's pictures by themselves: %.1f/s shown, %.1f/s replaced before they were, %.2f ms from their coming to the tick, %.1f/s drawn right behind their copy",
			        s->pictures / el, s->pic_over / el, s->pictures ? s->pic_wait_ms_sum / s->pictures : 0.0, s->pic_gpu_waits / el);
		}

		if (s->ctrls + s->ctrls_old > 0) {
			U_LOG_W("mdp: direct: the controllers by themselves: %.1f/s new (%.1f/s with a hand moved), %.1f/s shown again, %.1f/s never shown, %.2f ms from their coming to the tick",
			        s->ctrls / el, s->ctrls_moved / el, s->ctrls_old / el, s->ctrls_over / el, s->ctrls ? s->ctrls_wait_ms_sum / s->ctrls : 0.0);
		}

		double report;
		if (q1_pose_age_slow(&D->pose_age, &report)) {
			pose_age_tell(report);
		}
		*s = (struct mdp_direct_stats){.since_ns = now};
	}
	pthread_mutex_unlock(&D->lock);
}
