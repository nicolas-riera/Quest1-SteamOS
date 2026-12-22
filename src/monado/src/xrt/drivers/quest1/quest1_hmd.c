// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief  Native Quest 1 HMD: 3DoF from the SyncBoss IMU, display for the 2880x1600 framebuffer.
 *
 * libsyncboss.so is Meta's bionic C library for the SyncBoss MCU; it is loaded
 * with libhybris (the process needs LD_PRELOAD=libbionictls.so). Records come
 * from a 32-entry ring at 1 kHz; layouts are in docs/syncboss-imu.md.
 *
 * QUEST1_TRACKING=meta (or "meta" in /etc/quest1-tracking): 6DoF head pose from Meta's own
 * tracking stack instead (trackingservice + sensors HAL, docs/tracking-6dof.md), read from the
 * shared memory that q1trackd publishes (quest1_track_shm.h). In that mode the driver does not
 * touch SyncBoss at all: Meta's sensors HAL owns it. No controllers yet in that mode.
 *
 * @ingroup drv_quest1
 */

#include "quest1_interface.h"

#include "math/m_api.h"
#include "math/m_imu_3dof.h"
#include "math/m_mathinclude.h"
#include "math/m_relation_history.h"
#include "math/m_vec3.h"
#include "os/os_threading.h"
#include "os/os_time.h"
#include "util/u_debug.h"
#include "util/u_device.h"
#include "util/u_distortion_mesh.h"
#include "../../compositor/main/quest1_lens_decenter.h"
#include "util/u_logging.h"
#include "util/u_misc.h"
#include "util/u_time.h"
#include "util/u_var.h"

#include "quest1_track_shm.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

extern void *
android_dlopen(const char *filename, int flag);
extern void *
android_dlsym(void *handle, const char *symbol);

DEBUG_GET_ONCE_LOG_OPTION(quest1_log, "QUEST1_LOG", U_LOGGING_INFO)
// Head axis i = sign * IMU axis, e.g. "-y,x,z". Head frame: +X right, +Y up, +Z back.
// Calibrated on the device 2026-10-05: up = -x, look-down = +y, turn-left = -x, tilt-left = -z (IMU frame).
DEBUG_GET_ONCE_OPTION(quest1_imu_axes, "QUEST1_IMU_AXES", "-y,-x,-z")
DEBUG_GET_ONCE_BOOL_OPTION(quest1_controllers, "QUEST1_CONTROLLERS", true)
// "imu" (SyncBoss IMU, 3DoF) or "meta" (Meta's tracking through q1trackd, 6DoF)
DEBUG_GET_ONCE_OPTION(quest1_tracking, "QUEST1_TRACKING", NULL)
// meta mode: use the angular/linear velocities q1trackd reports (prediction to display time)
DEBUG_GET_ONCE_BOOL_OPTION(quest1_meta_velocity, "QUEST1_META_VELOCITY", true)

#define Q1_TRACE(h, ...) U_LOG_XDEV_IFL_T(&h->base, h->log_level, __VA_ARGS__)
#define Q1_DEBUG(h, ...) U_LOG_XDEV_IFL_D(&h->base, h->log_level, __VA_ARGS__)
#define Q1_INFO(h, ...) U_LOG_XDEV_IFL_I(&h->base, h->log_level, __VA_ARGS__)
#define Q1_WARN(h, ...) U_LOG_XDEV_IFL_W(&h->base, h->log_level, __VA_ARGS__)
#define Q1_ERROR(h, ...) U_LOG_XDEV_IFL_E(&h->base, h->log_level, __VA_ARGS__)

#define Q1_PANEL_W 1440
#define Q1_PANEL_H 1600
#define Q1_REFRESH_HZ 72
//! SCHED_FIFO priority of the thread that takes q1trackd's poses (see meta_thread)
#define QUEST1_META_RT_PRIO 52

//! Meta's tracking stopped when its newest head sample is this old (normal: 4 ms, at most 6, 2026-11-20). q1trackd
//! asks libossdk for the head at the present time: with trackingservice frozen or gone, libossdk kept predicting its
//! last sample that far ahead with its velocity, and the view spun round and round (user, 2026-11-20). Such poses
//! are dropped; the head pose then holds still, not marked tracked, and the compositor shows dark blue
//! (comp_window_mdp.c, head_lost) until samples come again.
#define Q1_META_STALE_MS 100


/*
 *
 * libsyncboss.
 *
 */

struct sb_record
{
	uint64_t seq;
	uint32_t type; // 0 = headset IMU
	uint32_t pad;
	uint8_t data[96];
};

struct sb_imu_event
{
	uint64_t zero;
	uint64_t timestamp_us;
	float temperature;
	float accel[3]; // m/s²
	float gyro[3];  // rad/s
	uint32_t pad;
};

//! Record type 3: controller IMU, the headset IMU layout with the controller id first.
struct sb_ctrl_imu
{
	uint64_t id;
	uint64_t timestamp_us; // MCU clock, shared with the headset IMU
	uint32_t aux;
	float accel[3]; // m/s²
	float gyro[3];  // rad/s
	uint32_t pad;
};

//! Record type 8: controller input state (docs/controllers-native.md).
struct sb_ctrl_input
{
	uint64_t id;
	uint64_t timestamp_us;
	uint8_t btn_ax, btn_by, btn_sys, btn_stick;
	uint8_t touch_ax, touch_by, touch_trigger, touch_stick, touch_thumbrest;
	uint8_t prox_ax, prox_by, prox_trigger, prox_stick, prox_thumbrest;
	int16_t cap[5];
	float stick_x, stick_y; // -1..1
	float grip_raw;         // 1.0 = released
	float trigger_raw;      // 1.0 = released
	uint8_t battery_percent;
	uint8_t pad[7];
};

#define SB_RECORD_HEADSET_IMU 0
#define SB_RECORD_CONTROLLER_IMU 3
#define SB_RECORD_CONTROLLER_INPUT 8

//! syncboss_input_device_info_t, 0x148 bytes.
struct sb_input_device_info
{
	uint64_t id;
	uint8_t connected, asleep, fw_up_to_date, pad;
	uint32_t type;
	uint32_t subtype; // 1 left, 2 right
	char desc[64];
	char serial[16];
	char pcb_serial[16];
	char fw_version[64];
	char fw_expected[64];
	char imu_info[64];
	float accel_scale, gyro_scale;
	uint32_t gyro_range;
	double battery_percent;
};

struct sb_api
{
	int (*init)(void **handle, const void *opts);
	int (*deinit)(void *handle);
	int (*imu_enable)(void *handle);
	int (*imu_disable)(void *handle);
	int (*wait)(void *handle, uint32_t timeout_ms, struct sb_record *out);

	// controllers (optional)
	int (*input_start)(void *handle);
	int (*input_stop)(void *handle);
	int (*wait_device_change)(void *handle,
	                          uint32_t *generation,
	                          uint32_t timeout_ms,
	                          struct sb_input_device_info *out,
	                          int *inout_count);
	int (*cancel_device_wait)(void *handle);
	int (*set_haptic)(void *handle, uint64_t id, uint8_t amplitude);
};

static bool
sb_load(struct sb_api *api)
{
	void *lib = android_dlopen("libsyncboss.so", RTLD_NOW);
	if (lib == NULL) {
		return false;
	}
	api->init = android_dlsym(lib, "syncboss_init");
	api->deinit = android_dlsym(lib, "syncboss_deinit");
	api->imu_enable = android_dlsym(lib, "syncboss_imu_enable");
	api->imu_disable = android_dlsym(lib, "syncboss_imu_disable");
	api->wait = android_dlsym(lib, "syncboss_wait_on_stream_data_exclusive");
	api->input_start = android_dlsym(lib, "syncboss_input_start");
	api->input_stop = android_dlsym(lib, "syncboss_input_stop");
	api->wait_device_change = android_dlsym(lib, "syncboss_input_wait_for_device_change_and_enumerate");
	api->cancel_device_wait = android_dlsym(lib, "syncboss_input_cancel_device_wait");
	api->set_haptic = android_dlsym(lib, "syncboss_input_set_haptic");
	return api->init != NULL && api->imu_enable != NULL && api->wait != NULL;
}


/*
 *
 * Device.
 *
 */

struct quest1_hmd
{
	struct xrt_device base;

	struct sb_api sb;
	void *sb_handle;
	struct os_thread_helper oth;

	//! IMU axis remap: head[i] = axis_sign[i] * imu[axis_index[i]].
	int axis_index[3];
	float axis_sign[3];

	//! Only touched by the IMU thread.
	struct
	{
		struct m_imu_3dof fusion;
		struct xrt_vec3 gyro_bias;
		uint64_t still_since_ns;
		bool bias_valid;
		int64_t clock_offset_ns; //!< monotonic - IMU clock
		bool have_offset;
		uint64_t samples;
	} imu;

	struct m_relation_history *history;
	enum u_logging_level log_level;

	//! QUEST1_TRACKING=meta: poses from q1trackd's shared memory, no SyncBoss.
	bool meta;
	struct
	{
		struct os_thread_helper oth;
		const struct q1track_shm *shm; //!< NULL until q1trackd publishes
		struct q1track_shm *wshm;      //!< Same mapping, writable: only the haptic fields are written
		struct os_mutex wshm_mutex;    //!< Held to use wshm on another thread, and to take the mapping away
		int64_t last_change_ns;        //!< Last time q1trackd's update counter moved
		int64_t ctl_last_ts[2];        //!< Last controller pose timestamps pushed
		uint64_t updates;              //!< Last update count read
		int64_t update_ns;             //!< q1trackd's time of that update, 0 none yet
		int64_t period_ns;             //!< Time between its updates, 0 unknown (meta_period)
		int64_t period_new_ns;         //!< A longer period seen once, taken when seen again
		int64_t margin_ns;             //!< How long after an update's due time it is read (meta_wait)
		bool slept_to_due;             //!< The last wait slept to the next update's due time
		uint64_t due_updates;          //!< The update count then
		int64_t last_ts;               //!< Last timestamp pushed to the history
		uint64_t pushed, tracked;      //!< Statistics since the last log
		int64_t last_log_ns;
		bool use_velocity;
		int64_t sample_ns; //!< Newest head sample time seen (CLOCK_MONOTONIC)
		int64_t fresh_ns;  //!< When it came, 0 never
		int64_t gap_ns;    //!< Time without a new head sample before the newest one came
		bool frozen;       //!< (atomic) no new head sample for Q1_META_STALE_MS: the pose holds, not tracked
	} mt;

	//! Touch controllers: [0] left, [1] right. NULL when disabled.
	struct quest1_controller *ctrl[2];
	struct os_thread_helper input_thread;
	struct os_mutex ctrl_mutex;
	uint64_t ctrl_id[2]; //!< Connected controller ids, 0 = none. Protected by ctrl_mutex.
	struct
	{
		uint8_t amplitude;
		int64_t until_ns, last_sent_ns;
	} haptic[2]; //!< Protected by ctrl_mutex.
};

static inline struct quest1_hmd *
q1(struct xrt_device *xdev)
{
	return (struct quest1_hmd *)xdev;
}

static bool
parse_axes(struct quest1_hmd *h, const char *spec)
{
	const char *p = spec;
	for (int i = 0; i < 3; i++) {
		float sign = 1.0f;
		if (*p == '-' || *p == '+') {
			sign = *p == '-' ? -1.0f : 1.0f;
			p++;
		}
		if (*p < 'x' || *p > 'z') {
			return false;
		}
		h->axis_index[i] = *p - 'x';
		h->axis_sign[i] = sign;
		p++;
		if (i < 2 && *p++ != ',') {
			return false;
		}
	}
	return *p == '\0';
}

static struct xrt_vec3
remap(const struct quest1_hmd *h, const float v[3])
{
	return (struct xrt_vec3){
	    h->axis_sign[0] * v[h->axis_index[0]],
	    h->axis_sign[1] * v[h->axis_index[1]],
	    h->axis_sign[2] * v[h->axis_index[2]],
	};
}

/*!
 * The fusion only removes gyro bias on request: estimate it whenever the
 * headset has been still for a second (bias at rest is ~0.01 rad/s).
 */
static void
update_gyro_bias(struct quest1_hmd *h, uint64_t ts_ns, const struct xrt_vec3 *accel, const struct xrt_vec3 *gyro)
{
	struct xrt_vec3 d = m_vec3_sub(*gyro, h->imu.gyro_bias);
	bool still = m_vec3_len(d) < (h->imu.bias_valid ? 0.03f : 0.1f) &&
	             fabsf(m_vec3_len(*accel) - (float)MATH_GRAVITY_M_S2) < 0.5f;
	if (!still) {
		h->imu.still_since_ns = 0;
		return;
	}
	if (h->imu.still_since_ns == 0) {
		h->imu.still_since_ns = ts_ns;
	}
	if (ts_ns - h->imu.still_since_ns < U_TIME_1S_IN_NS) {
		return;
	}
	float alpha = h->imu.bias_valid ? 0.001f : 0.05f;
	h->imu.gyro_bias = m_vec3_add(h->imu.gyro_bias, m_vec3_mul_scalar(d, alpha));
	h->imu.bias_valid = true;
}

static void
handle_imu(struct quest1_hmd *h, const struct sb_imu_event *e)
{
	uint64_t imu_ns = e->timestamp_us * U_TIME_1US_IN_NS;
	int64_t now = os_monotonic_get_ns();

	// The IMU clock is the MCU's: map it to monotonic with the smallest observed
	// delivery delay, letting it creep up slowly to follow drift.
	int64_t offset = now - (int64_t)imu_ns;
	if (!h->imu.have_offset || offset < h->imu.clock_offset_ns) {
		h->imu.clock_offset_ns = offset;
		h->imu.have_offset = true;
	} else {
		h->imu.clock_offset_ns += (offset - h->imu.clock_offset_ns) / 4096;
	}

	struct xrt_vec3 accel = remap(h, e->accel);
	struct xrt_vec3 gyro = remap(h, e->gyro);
	update_gyro_bias(h, imu_ns, &accel, &gyro);
	struct xrt_vec3 gyro_unbiased = m_vec3_sub(gyro, h->imu.gyro_bias);

	m_imu_3dof_update(&h->imu.fusion, imu_ns, &accel, &gyro_unbiased);
	h->imu.samples++;

	struct xrt_space_relation rel = XRT_SPACE_RELATION_ZERO;
	rel.pose.orientation = h->imu.fusion.rot;
	// Angular velocity is in the base space.
	math_quat_rotate_vec3(&rel.pose.orientation, &gyro_unbiased, &rel.angular_velocity);
	rel.relation_flags = (enum xrt_space_relation_flags)(
	    XRT_SPACE_RELATION_ORIENTATION_VALID_BIT | XRT_SPACE_RELATION_ORIENTATION_TRACKED_BIT |
	    XRT_SPACE_RELATION_ANGULAR_VELOCITY_VALID_BIT | XRT_SPACE_RELATION_POSITION_VALID_BIT);
	m_relation_history_push(h->history, &rel, (int64_t)imu_ns + h->imu.clock_offset_ns);

	if (h->imu.samples % 5000 == 0) {
		Q1_DEBUG(h, "imu %llu samples, bias [%.4f %.4f %.4f], %.1f °C",
		         (unsigned long long)h->imu.samples, h->imu.gyro_bias.x, h->imu.gyro_bias.y,
		         h->imu.gyro_bias.z, e->temperature);
	}
}

static int
controller_index(struct quest1_hmd *h, uint64_t id)
{
	os_mutex_lock(&h->ctrl_mutex);
	int i = id == 0 ? -1 : id == h->ctrl_id[0] ? 0 : id == h->ctrl_id[1] ? 1 : -1;
	os_mutex_unlock(&h->ctrl_mutex);
	return i;
}

static void
handle_controller_imu(struct quest1_hmd *h, const struct sb_ctrl_imu *e)
{
	int i = controller_index(h, e->id);
	if (i < 0 || !h->imu.have_offset) {
		return;
	}
	int64_t when = (int64_t)(e->timestamp_us * U_TIME_1US_IN_NS) + h->imu.clock_offset_ns;
	struct xrt_vec3 accel = {e->accel[0], e->accel[1], e->accel[2]};
	struct xrt_vec3 gyro = {e->gyro[0], e->gyro[1], e->gyro[2]};
	quest1_controller_push_imu(h->ctrl[i], when, &accel, &gyro);
}

static void
handle_controller_input(struct quest1_hmd *h, const struct sb_ctrl_input *e)
{
	int i = controller_index(h, e->id);
	if (i < 0) {
		return;
	}
	struct quest1_controller_state s = {0};
	s.buttons = (e->btn_ax ? QUEST1_BUTTON_AX : 0) | (e->btn_by ? QUEST1_BUTTON_BY : 0) |
	            (e->btn_sys ? QUEST1_BUTTON_MENU : 0) | (e->btn_stick ? QUEST1_BUTTON_STICK : 0);
	s.touches = (e->touch_ax ? QUEST1_TOUCH_AX : 0) | (e->touch_by ? QUEST1_TOUCH_BY : 0) |
	            (e->touch_stick ? QUEST1_TOUCH_STICK : 0) | (e->touch_trigger ? QUEST1_TOUCH_TRIGGER : 0) |
	            (e->touch_thumbrest ? QUEST1_TOUCH_THUMBREST : 0);
	// the analog values read 1.0 when released; Meta's sensors HAL inverts them too
	s.trigger = CLAMP(1.0f - e->trigger_raw, 0.0f, 1.0f);
	s.grip = CLAMP(1.0f - e->grip_raw, 0.0f, 1.0f);
	s.stick_x = e->stick_x;
	s.stick_y = e->stick_y;
	quest1_controller_push_state(h->ctrl[i], os_monotonic_get_ns(), &s);
	// 100 until the controller sent its first battery chunk; the enumeration has the real value
	if (e->battery_percent < 100) {
		quest1_controller_set_battery(h->ctrl[i], e->battery_percent / 100.0f);
	}
}

//! Keep haptic pulses alive: the controller expects the amplitude re-sent every <= 50 ms.
static void
refresh_haptics(struct quest1_hmd *h)
{
	int64_t now = os_monotonic_get_ns();
	os_mutex_lock(&h->ctrl_mutex);
	for (int i = 0; i < 2; i++) {
		if (h->ctrl_id[i] == 0 || h->haptic[i].last_sent_ns == 0) {
			continue;
		}
		bool on = h->haptic[i].amplitude > 0 && now < h->haptic[i].until_ns;
		if (!on) {
			h->sb.set_haptic(h->sb_handle, h->ctrl_id[i], 0);
			h->haptic[i].last_sent_ns = 0;
		} else if (now - h->haptic[i].last_sent_ns > 40 * U_TIME_1MS_IN_NS) {
			h->sb.set_haptic(h->sb_handle, h->ctrl_id[i], h->haptic[i].amplitude);
			h->haptic[i].last_sent_ns = now;
		}
	}
	os_mutex_unlock(&h->ctrl_mutex);
}

static void
controller_haptic(void *data, bool left, float amplitude, int64_t duration_ns)
{
	struct quest1_hmd *h = data;
	int i = left ? 0 : 1;
	int64_t now = os_monotonic_get_ns();
	os_mutex_lock(&h->ctrl_mutex);
	h->haptic[i].amplitude = (uint8_t)(CLAMP(amplitude, 0.0f, 1.0f) * 255.0f);
	// XR_MIN_HAPTIC_DURATION (-1 / 0) means "shortest pulse"
	h->haptic[i].until_ns = now + (duration_ns > 0 ? duration_ns : 20 * U_TIME_1MS_IN_NS);
	if (h->ctrl_id[i] != 0) {
		h->sb.set_haptic(h->sb_handle, h->ctrl_id[i], h->haptic[i].amplitude);
		h->haptic[i].last_sent_ns = now;
	}
	os_mutex_unlock(&h->ctrl_mutex);
}

/*!
 * Follows controller connections. Already paired controllers connect when a button wakes them;
 * libsyncboss decodes the radio events inside the stream pump of the IMU thread.
 */
static void *
input_thread(void *ptr)
{
	struct quest1_hmd *h = ptr;
	os_thread_helper_name(&h->input_thread, "Quest1 input");
	uint32_t generation = 0;

	os_thread_helper_lock(&h->input_thread);
	while (os_thread_helper_is_running_locked(&h->input_thread)) {
		os_thread_helper_unlock(&h->input_thread);

		struct sb_input_device_info info[6];
		int count = 6;
		int r = h->sb.wait_device_change(h->sb_handle, &generation, 1000, info, &count);
		if (r == 0) {
			uint64_t ids[2] = {0, 0};
			for (int i = 0; i < count; i++) {
				if (info[i].connected && (info[i].subtype == 1 || info[i].subtype == 2)) {
					ids[info[i].subtype - 1] = info[i].id;
					Q1_INFO(h, "%s controller connected: fw %s (expects %s), battery %.0f%%",
					        info[i].subtype == 1 ? "left" : "right", info[i].fw_version,
					        info[i].fw_expected, info[i].battery_percent);
					if (h->ctrl[info[i].subtype - 1] != NULL && info[i].battery_percent > 0) {
						quest1_controller_set_battery(h->ctrl[info[i].subtype - 1],
						                              (float)(info[i].battery_percent / 100.0));
					}
				}
			}
			os_mutex_lock(&h->ctrl_mutex);
			for (int i = 0; i < 2; i++) {
				if (h->ctrl_id[i] != 0 && ids[i] == 0) {
					quest1_controller_set_disconnected(h->ctrl[i]);
					Q1_INFO(h, "%s controller disconnected", i == 0 ? "left" : "right");
				}
				h->ctrl_id[i] = ids[i];
			}
			os_mutex_unlock(&h->ctrl_mutex);
		} else if (r != -110 && r != -125) { // timeout, cancelled
			Q1_ERROR(h, "syncboss_input_wait_for_device_change_and_enumerate: %d", r);
			os_nanosleep(U_TIME_1S_IN_NS);
		}

		os_thread_helper_lock(&h->input_thread);
	}
	os_thread_helper_unlock(&h->input_thread);
	return NULL;
}

static void *
imu_thread(void *ptr)
{
	struct quest1_hmd *h = ptr;
	os_thread_helper_name(&h->oth, "Quest1 IMU");

	os_thread_helper_lock(&h->oth);
	while (os_thread_helper_is_running_locked(&h->oth)) {
		os_thread_helper_unlock(&h->oth);

		struct sb_record rec;
		int r = h->sb.wait(h->sb_handle, 100, &rec);
		if (r == 0 && rec.type == SB_RECORD_HEADSET_IMU) {
			struct sb_imu_event e;
			memcpy(&e, rec.data, sizeof(e));
			handle_imu(h, &e);
		} else if (r == 0 && rec.type == SB_RECORD_CONTROLLER_IMU && h->ctrl[0] != NULL) {
			struct sb_ctrl_imu e;
			memcpy(&e, rec.data, sizeof(e));
			handle_controller_imu(h, &e);
		} else if (r == 0 && rec.type == SB_RECORD_CONTROLLER_INPUT && h->ctrl[0] != NULL) {
			struct sb_ctrl_input e;
			memcpy(&e, rec.data, sizeof(e));
			handle_controller_input(h, &e);
		} else if (r != 0 && r != -11) {
			Q1_ERROR(h, "syncboss_wait_on_stream_data_exclusive: %d", r);
			os_nanosleep(100 * U_TIME_1MS_IN_NS);
		}
		if (h->ctrl[0] != NULL) {
			refresh_haptics(h);
		}

		os_thread_helper_lock(&h->oth);
	}
	os_thread_helper_unlock(&h->oth);
	return NULL;
}

/*
 *
 * Meta's tracking (QUEST1_TRACKING=meta): q1trackd's shared memory.
 *
 */

static void
meta_map(struct quest1_hmd *h)
{
	int fd = open(Q1TRACK_SHM_PATH, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		return;
	}
	void *m = mmap(NULL, sizeof(struct q1track_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (m == MAP_FAILED) {
		return;
	}
	const struct q1track_shm *shm = m;
	if (shm->magic != Q1TRACK_MAGIC || shm->version != Q1TRACK_VERSION) {
		Q1_ERROR(h, "%s: wrong magic/version", Q1TRACK_SHM_PATH);
		munmap(m, sizeof(struct q1track_shm));
		return;
	}
	h->mt.shm = shm;
	os_mutex_lock(&h->mt.wshm_mutex);
	h->mt.wshm = m;
	os_mutex_unlock(&h->mt.wshm_mutex);
	h->mt.last_change_ns = os_monotonic_get_ns();
	h->mt.updates = 0;
	h->mt.update_ns = h->mt.period_ns = h->mt.period_new_ns = 0;
	h->mt.margin_ns = 300 * U_TIME_1US_IN_NS;
	h->mt.slept_to_due = false;
	Q1_INFO(h, "Meta tracking: reading q1trackd (pid %u)", shm->writer_pid);
}

//! Seqlock read of the head pose; false while the writer is busy or nothing changed.
static bool
meta_read(struct quest1_hmd *h, struct q1track_pose *out, struct q1track_controller out_ctl[2], int64_t *out_update_ns)
{
	const struct q1track_shm *m = h->mt.shm;
	for (int tries = 0; tries < 4; tries++) {
		uint32_t s0 = __atomic_load_n(&m->seq, __ATOMIC_ACQUIRE);
		if (s0 & 1) {
			continue;
		}
		uint64_t updates = m->updates;
		struct q1track_pose p = m->head;
		struct q1track_controller ctl[2];
		memcpy(ctl, (const void *)m->controller, sizeof(ctl));
		int64_t update_ns = m->update_ns;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&m->seq, __ATOMIC_RELAXED) != s0) {
			continue;
		}
		if (updates == h->mt.updates) {
			return false;
		}
		h->mt.updates = updates;
		*out = p;
		memcpy(out_ctl, ctl, sizeof(ctl));
		*out_update_ns = update_ns;
		return true;
	}
	return false;
}

//! q1trackd's update period, from an update read k updates after the last one read. It publishes on a fixed schedule,
//! every 2 ms, or 20 ms while the headset is not worn (q1trackd.c), with up to ~0.5 ms of jitter (2026-12-05: 1.79-2.53
//! ms between updates): rounded to a millisecond. A shorter one (put on) is taken at once, a longer one once seen twice.
static void
meta_period(struct quest1_hmd *h, int64_t update_ns, uint64_t k)
{
	if (h->mt.update_ns != 0 && k >= 1 && k <= 100 && update_ns > h->mt.update_ns) {
		int64_t p = (update_ns - h->mt.update_ns) / (int64_t)k;
		p = (p + U_TIME_1MS_IN_NS / 2) / U_TIME_1MS_IN_NS * U_TIME_1MS_IN_NS;
		p = CLAMP(p, U_TIME_1MS_IN_NS, 25 * U_TIME_1MS_IN_NS);
		if (h->mt.period_ns == 0 || p <= h->mt.period_ns || p == h->mt.period_new_ns) {
			h->mt.period_ns = p;
			h->mt.period_new_ns = 0;
		} else {
			h->mt.period_new_ns = p;
		}
	}
	h->mt.update_ns = update_ns;
}

//! Until q1trackd's next update should be there: its due time (the last one's time and the period) and a margin for
//! q1trackd's own work, then every 0.25 ms. The margin follows how late updates come: it grows when the next update was
//! not there yet at its due time, and shrinks when it was. A poll every 1 ms woke this real-time thread ~920 times a
//! second for 37-39 ms of CPU, nearly all of it the wake-ups (2026-12-05: 34 ms/s with q1trackd at 50 updates a
//! second), and read each pose 0.5 ms after it came on average. (A futex woken by q1trackd cost q1trackd more.)
static void
meta_wait(struct quest1_hmd *h)
{
	if (h->mt.slept_to_due) {
		h->mt.slept_to_due = false;
		if (h->mt.updates != h->mt.due_updates) {
			h->mt.margin_ns = MAX(h->mt.margin_ns - 10 * U_TIME_1US_IN_NS, 100 * U_TIME_1US_IN_NS);
		} else {
			h->mt.margin_ns = MIN(h->mt.margin_ns + 50 * U_TIME_1US_IN_NS, U_TIME_1MS_IN_NS);
		}
	}
	int64_t now = os_monotonic_get_ns();
	int64_t due = h->mt.update_ns + h->mt.period_ns + h->mt.margin_ns;
	if (h->mt.shm == NULL || h->mt.period_ns == 0 || now - due > 5 * U_TIME_1MS_IN_NS) {
		os_nanosleep(U_TIME_1MS_IN_NS); // not mapped, no period yet, or q1trackd late: every 1 ms
	} else if (due > now) {
		h->mt.slept_to_due = true;
		h->mt.due_updates = h->mt.updates;
		os_nanosleep(due - now);
	} else {
		os_nanosleep(250 * U_TIME_1US_IN_NS);
	}
}

//! Test knob: "vel=0" in /tmp/quest1-reproj (read twice a second) stops extrapolating Meta's head poses with the
//! angular/linear velocities of q1trackd.
static bool
meta_velocity_off(void)
{
	static int64_t read_ns;
	static bool off;
	int64_t now = os_monotonic_get_ns();
	if (now - read_ns > 500 * U_TIME_1MS_IN_NS) {
		read_ns = now;
		off = false;
		FILE *f = fopen("/tmp/quest1-reproj", "r");
		if (f != NULL) {
			char buf[160] = {0};
			size_t n = fread(buf, 1, sizeof(buf) - 1, f);
			fclose(f);
			buf[n] = 0;
			off = strstr(buf, "vel=0") != NULL;
		}
	}
	return off;
}

static void
meta_push(struct quest1_hmd *h, const struct q1track_pose *p)
{
	int64_t ts = p->predicted_ns != 0 ? p->predicted_ns : p->sample_ns;
	if (!p->valid || ts <= h->mt.last_ts) {
		return;
	}
	if (p->sample_ns > 0 && ts - p->sample_ns > Q1_META_STALE_MS * (int64_t)U_TIME_1MS_IN_NS) {
		return; // a stale sample predicted forward (Q1_META_STALE_MS)
	}
	struct xrt_space_relation rel = XRT_SPACE_RELATION_ZERO;
	rel.pose.orientation = (struct xrt_quat){p->orientation[0], p->orientation[1], p->orientation[2],
	                                         p->orientation[3]};
	rel.pose.position = (struct xrt_vec3){p->position[0], p->position[1], p->position[2]};
	math_quat_normalize(&rel.pose.orientation);
	int flags = 0;
	// libossdk returned a state: the orientation is usable even while its status bits are 0
	// (SLAM still initialising, IMU-only). A zero quaternion is not.
	float qn = p->orientation[0] * p->orientation[0] + p->orientation[1] * p->orientation[1] +
	           p->orientation[2] * p->orientation[2] + p->orientation[3] * p->orientation[3];
	if (qn < 0.5f) {
		return;
	}
	flags |= XRT_SPACE_RELATION_ORIENTATION_VALID_BIT | XRT_SPACE_RELATION_ORIENTATION_TRACKED_BIT;
	if (p->status & Q1TRACK_POS_VALID) {
		flags |= XRT_SPACE_RELATION_POSITION_VALID_BIT;
	}
	if (p->status & Q1TRACK_POS_TRACKED) {
		flags |= XRT_SPACE_RELATION_POSITION_TRACKED_BIT;
	}
	if (h->mt.use_velocity && !meta_velocity_off()) {
		// libossdk gives the head's angular velocity in the head frame (the gyro's), Monado wants it
		// in the base frame like the linear one: measured against the orientation's derivative
		// (2026-11-03; as base-frame vector it was off by 147 %, which sheared every re-projection)
		struct xrt_vec3 w_head = {p->angular_velocity[0], p->angular_velocity[1], p->angular_velocity[2]};
		math_quat_rotate_vec3(&rel.pose.orientation, &w_head, &rel.angular_velocity);
		rel.linear_velocity =
		    (struct xrt_vec3){p->linear_velocity[0], p->linear_velocity[1], p->linear_velocity[2]};
		if (flags & XRT_SPACE_RELATION_ORIENTATION_VALID_BIT) {
			flags |= XRT_SPACE_RELATION_ANGULAR_VELOCITY_VALID_BIT;
		}
		if (flags & XRT_SPACE_RELATION_POSITION_VALID_BIT) {
			flags |= XRT_SPACE_RELATION_LINEAR_VELOCITY_VALID_BIT;
		}
	}
	rel.relation_flags = (enum xrt_space_relation_flags)flags;
	m_relation_history_push(h->history, &rel, ts);
	h->mt.last_ts = ts;
	h->mt.pushed++;
	h->mt.tracked += (p->status & Q1TRACK_POS_TRACKED) != 0;
}

//! Buttons, touches and analog inputs from libossdk's OSSDK::Input::v1::Button bit numbers.
static void
meta_push_controller(struct quest1_hmd *h, int i, const struct q1track_controller *c)
{
	struct quest1_controller *qc = h->ctrl[i];
	if (qc == NULL) {
		return;
	}
	if (!c->connected) {
		quest1_controller_set_disconnected(qc);
		return;
	}
	const uint32_t b = c->buttons;
	struct quest1_controller_state st = {0};
	st.buttons = ((b >> 8) & 1 ? QUEST1_BUTTON_AX : 0) | ((b >> 10) & 1 ? QUEST1_BUTTON_BY : 0) |
	             ((b >> (i == 0 ? 2 : 1)) & 1 ? QUEST1_BUTTON_MENU : 0) | ((b >> 3) & 1 ? QUEST1_BUTTON_STICK : 0);
	st.touches = ((b >> 9) & 1 ? QUEST1_TOUCH_AX : 0) | ((b >> 11) & 1 ? QUEST1_TOUCH_BY : 0) |
	             ((b >> 12) & 1 ? QUEST1_TOUCH_STICK : 0) | ((b >> 6) & 1 ? QUEST1_TOUCH_TRIGGER : 0) |
	             ((b >> 16) & 1 ? QUEST1_TOUCH_THUMBREST : 0);
	st.trigger = CLAMP(c->trigger, 0.0f, 1.0f);
	st.grip = CLAMP(c->grip, 0.0f, 1.0f);
	st.stick_x = CLAMP(c->stick_x, -1.0f, 1.0f);
	st.stick_y = CLAMP(c->stick_y, -1.0f, 1.0f);
	quest1_controller_push_state(qc, os_monotonic_get_ns(), &st);
	if (c->battery >= 0.0f) {
		quest1_controller_set_battery(qc, c->battery);
	}

	const struct q1track_pose *p = &c->pose;
	int64_t ts = p->predicted_ns != 0 ? p->predicted_ns : p->sample_ns;
	if (!p->valid || ts <= h->mt.ctl_last_ts[i]) {
		return;
	}
	struct xrt_space_relation rel = XRT_SPACE_RELATION_ZERO;
	rel.pose.orientation = (struct xrt_quat){p->orientation[0], p->orientation[1], p->orientation[2], p->orientation[3]};
	rel.pose.position = (struct xrt_vec3){p->position[0], p->position[1], p->position[2]};
	float qn = p->orientation[0] * p->orientation[0] + p->orientation[1] * p->orientation[1] +
	           p->orientation[2] * p->orientation[2] + p->orientation[3] * p->orientation[3];
	if (qn < 0.5f) {
		return;
	}
	math_quat_normalize(&rel.pose.orientation);
	int flags = XRT_SPACE_RELATION_ORIENTATION_VALID_BIT | XRT_SPACE_RELATION_ORIENTATION_TRACKED_BIT |
	            XRT_SPACE_RELATION_POSITION_VALID_BIT;
	if (p->status & Q1TRACK_POS_TRACKED) {
		flags |= XRT_SPACE_RELATION_POSITION_TRACKED_BIT;
	}
	// both already in the base frame for the controllers (measured, 2026-11-03): SteamVR predicts
	// the controllers to the display time with them
	if (h->mt.use_velocity) {
		rel.angular_velocity =
		    (struct xrt_vec3){p->angular_velocity[0], p->angular_velocity[1], p->angular_velocity[2]};
		rel.linear_velocity =
		    (struct xrt_vec3){p->linear_velocity[0], p->linear_velocity[1], p->linear_velocity[2]};
		flags |= XRT_SPACE_RELATION_ANGULAR_VELOCITY_VALID_BIT | XRT_SPACE_RELATION_LINEAR_VELOCITY_VALID_BIT;
	}
	rel.relation_flags = (enum xrt_space_relation_flags)flags;
	quest1_controller_push_meta_pose(qc, ts, &rel);
	h->mt.ctl_last_ts[i] = ts;
}

//! Haptics in Meta mode: q1trackd sends them to libossdk (the shared memory carries the request).
static void
controller_haptic_meta(void *data, bool left, float amplitude, int64_t duration_ns)
{
	struct quest1_hmd *h = data;
	os_mutex_lock(&h->mt.wshm_mutex); // the Meta thread unmaps it when q1trackd stops publishing
	struct q1track_shm *m = h->mt.wshm;
	if (m == NULL) {
		os_mutex_unlock(&h->mt.wshm_mutex);
		return;
	}
	int i = left ? 0 : 1;
	int64_t now = os_monotonic_get_ns();
	m->haptic_amplitude[i] = CLAMP(amplitude, 0.0f, 1.0f);
	m->haptic_until_ns[i] = now + (duration_ns > 0 ? duration_ns : 20 * U_TIME_1MS_IN_NS);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	m->haptic_seq[i]++;
	os_mutex_unlock(&h->mt.wshm_mutex);
}

static void *
meta_thread(void *ptr)
{
	struct quest1_hmd *h = ptr;
	os_thread_helper_name(&h->mt.oth, "Quest1 Meta trk");
	// Real-time, as q1trackd's publishing thread: the warp predicts the head from the newest pose this thread
	// pushed. As normal threads under Steam's load (load average ~10) q1trackd went up to 28 ms between poses
	// (36 gaps over 8 ms a minute, 2026-11-09): the warp extrapolated that much further and the image
	// trembled. Above Meta's own tracking threads (FIFO 48-51) and SteamVR's (50 at most), below the
	// compositor's vsync thread (98). It works ~1 % of a core.
	struct sched_param sp = {.sched_priority = QUEST1_META_RT_PRIO};
	int se = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
	if (se != 0) {
		Q1_ERROR(h, "Meta tracking thread: SCHED_FIFO %d: %s", QUEST1_META_RT_PRIO, strerror(se));
	}

	int64_t next_map = 0;
	os_thread_helper_lock(&h->mt.oth);
	while (os_thread_helper_is_running_locked(&h->mt.oth)) {
		os_thread_helper_unlock(&h->mt.oth);

		int64_t now = os_monotonic_get_ns();
		if (h->mt.shm == NULL) {
			if (now >= next_map) {
				meta_map(h);
				next_map = now + U_TIME_1S_IN_NS;
			}
		} else {
			struct q1track_pose p;
			struct q1track_controller ctl[2];
			int64_t update_ns;
			uint64_t prev_updates = h->mt.updates;
			if (meta_read(h, &p, ctl, &update_ns)) {
				meta_period(h, update_ns, h->mt.updates - prev_updates);
				if (p.valid && p.sample_ns > h->mt.sample_ns) {
					h->mt.gap_ns = h->mt.fresh_ns != 0 ? now - h->mt.fresh_ns : 0;
					h->mt.sample_ns = p.sample_ns;
					h->mt.fresh_ns = now;
				}
				meta_push(h, &p);
				meta_push_controller(h, 0, &ctl[0]);
				meta_push_controller(h, 1, &ctl[1]);
				h->mt.last_change_ns = now;
			} else if (now - h->mt.last_change_ns > 2 * (int64_t)U_TIME_1S_IN_NS) {
				// q1trackd restarted (a new file): map it again
				os_mutex_lock(&h->mt.wshm_mutex);
				munmap((void *)h->mt.shm, sizeof(struct q1track_shm));
				h->mt.shm = NULL;
				h->mt.wshm = NULL;
				os_mutex_unlock(&h->mt.wshm_mutex);
				next_map = now;
				// Its controllers with it: connected, they went on along their last velocity, further at each
				// read. The next update connects them again.
				for (int i = 0; i < 2; i++) {
					if (h->ctrl[i] != NULL) {
						quest1_controller_set_disconnected(h->ctrl[i]);
					}
				}
			}
		}
		// (also when q1trackd stops publishing, or is not running)
		bool frozen = h->mt.fresh_ns == 0 || now - h->mt.fresh_ns > Q1_META_STALE_MS * (int64_t)U_TIME_1MS_IN_NS;
		if (frozen != __atomic_load_n(&h->mt.frozen, __ATOMIC_RELAXED)) {
			__atomic_store_n(&h->mt.frozen, frozen, __ATOMIC_RELEASE);
			if (h->mt.fresh_ns != 0 && frozen) {
				Q1_WARN(h, "Meta tracking stopped: no new head sample for %d ms (trackingservice frozen or gone): "
				           "the head pose holds, not tracked",
				        (int)((now - h->mt.fresh_ns) / U_TIME_1MS_IN_NS));
			} else if (h->mt.fresh_ns != 0) {
				Q1_WARN(h, "Meta tracking is back after %d ms without a head sample",
				        (int)(h->mt.gap_ns / U_TIME_1MS_IN_NS));
			}
		}
		if (now - h->mt.last_log_ns > 10 * (int64_t)U_TIME_1S_IN_NS) {
			Q1_INFO(h, "Meta tracking: %llu poses in 10 s, %llu with position tracked%s",
			        (unsigned long long)h->mt.pushed, (unsigned long long)h->mt.tracked,
			        h->mt.shm == NULL ? " (q1trackd not running)" : "");
			h->mt.pushed = h->mt.tracked = 0;
			h->mt.last_log_ns = now;
		}
		meta_wait(h);

		os_thread_helper_lock(&h->mt.oth);
	}
	os_thread_helper_unlock(&h->mt.oth);
	return NULL;
}

//! QUEST1_TRACKING, else the first word of /etc/quest1-tracking, else "imu".
static bool
want_meta_tracking(void)
{
	const char *env = debug_get_option_quest1_tracking();
	char buf[16] = {0};
	if (env == NULL) {
		FILE *f = fopen("/etc/quest1-tracking", "r");
		if (f != NULL) {
			if (fscanf(f, "%15s", buf) != 1) {
				buf[0] = 0;
			}
			fclose(f);
		}
		env = buf;
	}
	return strcmp(env, "meta") == 0;
}

//! Head orientation predicted past the newest pose with the angular acceleration too (the gyro's change over the last
//! 10 ms, at most 60 rad/s^2; p99 of the user's head 32), for the warp (~20 ms ahead) and Monado's clients. With the
//! angular velocity alone the warp's orientation was off by 0.07-0.28 deg on average while the head moved, over
//! 0.5 deg up to 10 times in 2 s (~7 px, a different error at each vsync: the whole image trembled, user 2026-11-09).
//! Offline on 60 s of the user's head poses: 0.060 deg instead of 0.106, over 0.5 deg 0.26 % of the time instead of
//! 1.2 %; libossdk's own angular acceleration did a little worse, a smoothed velocity worse still. Measured live next
//! to the old one, worn: 2-3 times less error (e.g. 0.111 against 0.283 deg, none over 0.5 deg against 10). The first
//! try integrated the base-frame velocity as a body-frame one (wrong axes: nauseating).
static bool
predict_orientation_accel(struct quest1_hmd *h, int64_t at_ns, struct xrt_quat *out)
{
	int64_t latest_ns;
	struct xrt_space_relation latest, older;
	const int need = XRT_SPACE_RELATION_ORIENTATION_VALID_BIT | XRT_SPACE_RELATION_ANGULAR_VELOCITY_VALID_BIT;
	const int64_t span_ns = 10 * U_TIME_1MS_IN_NS;
	if (!h->mt.use_velocity || !m_relation_history_get_latest(h->history, &latest_ns, &latest) || at_ns <= latest_ns ||
	    (latest.relation_flags & need) != need ||
	    m_relation_history_get(h->history, latest_ns - span_ns, &older) == M_RELATION_HISTORY_RESULT_INVALID ||
	    (older.relation_flags & need) != need) {
		return false;
	}
	float span = (float)span_ns / 1e9f;
	struct xrt_vec3 a = {(latest.angular_velocity.x - older.angular_velocity.x) / span,
	                     (latest.angular_velocity.y - older.angular_velocity.y) / span,
	                     (latest.angular_velocity.z - older.angular_velocity.z) / span};
	float an = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
	if (an > 60.0f) {
		a.x *= 60.0f / an;
		a.y *= 60.0f / an;
		a.z *= 60.0f / an;
	}
	float dt = (float)(at_ns - latest_ns) / 1e9f;
	// constant acceleration: the rotation over dt is the mean velocity w + a*dt/2 for dt (base frame)
	struct xrt_vec3 wm = {latest.angular_velocity.x + 0.5f * a.x * dt, latest.angular_velocity.y + 0.5f * a.y * dt,
	                      latest.angular_velocity.z + 0.5f * a.z * dt};
	// math_quat_integrate_velocity wants it in the body frame (q * exp(w dt)), as m_predict.c does
	struct xrt_quat inv;
	struct xrt_vec3 wb;
	math_quat_invert(&latest.pose.orientation, &inv);
	math_quat_rotate_derivative(&inv, &wm, &wb);
	math_quat_integrate_velocity(&latest.pose.orientation, &wb, dt, out);
	return true;
}

static xrt_result_t
hmd_get_tracked_pose(struct xrt_device *xdev,
                     enum xrt_input_name name,
                     int64_t at_timestamp_ns,
                     struct xrt_space_relation *out_relation)
{
	struct quest1_hmd *h = q1(xdev);
	if (name != XRT_INPUT_GENERIC_HEAD_POSE) {
		U_LOG_XDEV_UNSUPPORTED_INPUT(&h->base, h->log_level, name);
		return XRT_ERROR_INPUT_UNSUPPORTED;
	}
	struct xrt_space_relation rel = XRT_SPACE_RELATION_ZERO;
	int64_t latest_ns;
	if (h->meta && __atomic_load_n(&h->mt.frozen, __ATOMIC_ACQUIRE) &&
	    m_relation_history_get_latest(h->history, &latest_ns, &rel)) {
		// Meta's tracking stopped (Q1_META_STALE_MS): the last pose, still, not tracked (the compositor shows dark blue)
		rel.angular_velocity = (struct xrt_vec3){0, 0, 0};
		rel.linear_velocity = (struct xrt_vec3){0, 0, 0};
		rel.relation_flags = (enum xrt_space_relation_flags)(
		    rel.relation_flags & (XRT_SPACE_RELATION_ORIENTATION_VALID_BIT | XRT_SPACE_RELATION_POSITION_VALID_BIT));
	} else if (m_relation_history_get(h->history, at_timestamp_ns, &rel) == M_RELATION_HISTORY_RESULT_INVALID) {
		rel.pose.orientation.w = 1.0f;
		rel.relation_flags = (enum xrt_space_relation_flags)(XRT_SPACE_RELATION_ORIENTATION_VALID_BIT |
		                                                     XRT_SPACE_RELATION_POSITION_VALID_BIT);
	} else {
		predict_orientation_accel(h, at_timestamp_ns, &rel.pose.orientation); // past the newest pose only
	}
	*out_relation = rel;
	return XRT_SUCCESS;
}

static void
hmd_destroy(struct xrt_device *xdev)
{
	struct quest1_hmd *h = q1(xdev);
	if (h->ctrl[0] != NULL && h->sb_handle != NULL) {
		os_thread_helper_signal_stop(&h->input_thread);
		if (h->sb.cancel_device_wait != NULL) {
			h->sb.cancel_device_wait(h->sb_handle);
		}
		os_thread_helper_destroy(&h->input_thread);
		os_mutex_lock(&h->ctrl_mutex);
		for (int i = 0; i < 2; i++) {
			if (h->ctrl_id[i] != 0) {
				h->sb.set_haptic(h->sb_handle, h->ctrl_id[i], 0);
			}
		}
		os_mutex_unlock(&h->ctrl_mutex);
		h->sb.input_stop(h->sb_handle);
		os_nanosleep(300 * U_TIME_1MS_IN_NS); // the stop goes out while the IMU thread still pumps
	}
	os_thread_helper_destroy(&h->oth);
	os_thread_helper_destroy(&h->mt.oth);
	if (h->mt.shm != NULL) {
		munmap((void *)h->mt.shm, sizeof(struct q1track_shm));
	}
	if (h->sb_handle != NULL) {
		if (h->sb.imu_disable != NULL) {
			h->sb.imu_disable(h->sb_handle);
		}
		if (h->sb.deinit != NULL) {
			h->sb.deinit(h->sb_handle);
		}
	}
	u_var_remove_root(h);
	m_imu_3dof_close(&h->imu.fusion);
	m_relation_history_destroy(&h->history);
	os_mutex_destroy(&h->ctrl_mutex);
	os_mutex_destroy(&h->mt.wshm_mutex);
	// The controller devices are destroyed by the system after the HMD (static_xdevs order).
	u_device_free(&h->base);
}

/*
 *
 * Lens distortion: Meta's runtime defaults for the Quest 1 (Oculus SDK
 * LensConfig, CatmullRom10), see docs/quest1-lens.md.
 *
 */

#define Q1_PANEL_W_M 0.0594f
#define Q1_PANEL_H_M 0.0660f
#define Q1_METERS_PER_TAN_ANGLE 0.0389f
#define Q1_LENS_TO_SCREEN_X 0.002986f // panel centre - lens centre, mirrored per eye
#define Q1_LENS_TO_SCREEN_Y -0.00272f

static const float q1_k[11] = {1.0f,    1.0374f, 1.0810f, 1.1330f, 1.1970f, 1.2754f,
                               1.3771f, 1.5133f, 1.7018f, 1.9732f, 2.3000f};

//! Scale from screen radius² to tan-angle, exactly as the runtime evaluates it (MaxR = 1).
static float
q1_catmull_rom10(float rsq)
{
	const float *K = q1_k;
	float f = 10.0f * rsq;
	int k = (int)floorf(f);
	k = k < 0 ? 0 : (k > 10 ? 10 : k);
	float t = f - (float)k;
	float p0, m0, p1, m1;
	if (k == 0) {
		p0 = 1.0f;
		m0 = K[1] - K[0];
		p1 = K[1];
		m1 = 0.5f * (K[2] - K[0]);
	} else if (k < 9) {
		p0 = K[k];
		m0 = 0.5f * (K[k + 1] - K[k - 1]);
		p1 = K[k + 1];
		m1 = 0.5f * (K[k + 2] - K[k]);
	} else if (k == 9) {
		p0 = K[9];
		m0 = 0.5f * (K[10] - K[8]);
		p1 = K[10];
		m1 = K[10] - K[9];
	} else {
		p0 = K[10];
		m0 = K[10] - K[9];
		p1 = p0 + m0;
		m1 = m0;
	}
	float omt = 1.0f - t;
	return (p0 * (1.0f + 2.0f * t) + m0 * t) * omt * omt + (p1 * (1.0f + 2.0f * omt) - m1 * omt) * t * t;
}

static xrt_result_t
hmd_compute_distortion(struct xrt_device *xdev, uint32_t view, float u, float v, struct xrt_uv_triplet *out)
{
	const struct xrt_fov *fov = &xdev->hmd->distortion.fov[view];

	// Point on this eye's panel relative to the lens centre, y up, in tan units at the centre.
	// The panel's own lens alignment from Meta's calibration moves the image: it is taken off lensToScreen.
	float sx = view == 0 ? -1.0f : 1.0f;
	float shift[2];
	q1_decenter_shift_m((int)view, shift);
	float x = ((u - 0.5f) * Q1_PANEL_W_M + sx * Q1_LENS_TO_SCREEN_X - shift[0]) / Q1_METERS_PER_TAN_ANGLE;
	float y = ((0.5f - v) * Q1_PANEL_H_M + Q1_LENS_TO_SCREEN_Y - shift[1]) / Q1_METERS_PER_TAN_ANGLE;
	float rsq = x * x + y * y;
	float s = q1_catmull_rom10(rsq);

	float tl = tanf(fov->angle_left), tr = tanf(fov->angle_right);
	float tu = tanf(fov->angle_up), td = tanf(fov->angle_down);
	const float chroma[3] = {0.996f - 0.007f * rsq, 1.0f, 1.006f + 0.020f * rsq};
	struct xrt_vec2 *uv[3] = {&out->r, &out->g, &out->b};
	for (int c = 0; c < 3; c++) {
		float tx = x * s * chroma[c], ty = y * s * chroma[c];
		uv[c]->x = (tx - tl) / (tr - tl);
		uv[c]->y = (tu - ty) / (tu - td);
	}
	return XRT_SUCCESS;
}

static void
setup_display(struct quest1_hmd *h)
{
	struct xrt_hmd_parts *hmd = h->base.hmd;

	hmd->screens[0].w_pixels = 2 * Q1_PANEL_W;
	hmd->screens[0].h_pixels = Q1_PANEL_H;
	hmd->screens[0].nominal_frame_interval_ns = U_TIME_1S_IN_NS / Q1_REFRESH_HZ;
	hmd->view_count = 2;

	// Meta's runtime: up 47°, down 53°, outer 52°, inner 42°.
	const struct xrt_fov fov_left = {.angle_left = DEG_TO_RAD(-52.0), .angle_right = DEG_TO_RAD(42.0),
	                                 .angle_up = DEG_TO_RAD(47.0), .angle_down = DEG_TO_RAD(-53.0)};
	for (int e = 0; e < 2; e++) {
		hmd->distortion.fov[e] = fov_left;
		if (e == 1) { // mirror for the right eye
			hmd->distortion.fov[e].angle_left = -fov_left.angle_right;
			hmd->distortion.fov[e].angle_right = -fov_left.angle_left;
		}

		// The panels show the framebuffer rotated by 180°: the left eye sees the
		// right half, upside down.
		hmd->views[e].display.w_pixels = Q1_PANEL_W;
		hmd->views[e].display.h_pixels = Q1_PANEL_H;
		hmd->views[e].viewport.x_pixels = e == 0 ? Q1_PANEL_W : 0;
		hmd->views[e].viewport.y_pixels = 0;
		hmd->views[e].viewport.w_pixels = Q1_PANEL_W;
		hmd->views[e].viewport.h_pixels = Q1_PANEL_H;
		hmd->views[e].rot = u_device_rotation_180;
	}

	size_t idx = 0;
	hmd->blend_modes[idx++] = XRT_BLEND_MODE_OPAQUE;
	hmd->blend_mode_count = idx;

	hmd->distortion.models = XRT_DISTORTION_MODEL_COMPUTE;
	hmd->distortion.preferred = XRT_DISTORTION_MODEL_COMPUTE;
	h->base.compute_distortion = hmd_compute_distortion;
	u_distortion_mesh_fill_in_compute(&h->base);
}

bool
quest1_detect(void)
{
	return access("/dev/syncboss0", F_OK) == 0;
}

struct xrt_device *
quest1_hmd_create(void)
{
	enum u_device_alloc_flags flags = (enum u_device_alloc_flags)(U_DEVICE_ALLOC_HMD | U_DEVICE_ALLOC_TRACKING_NONE);
	struct quest1_hmd *h = U_DEVICE_ALLOCATE(struct quest1_hmd, flags, 1, 0);
	h->log_level = debug_get_log_option_quest1_log();

	h->base.update_inputs = u_device_noop_update_inputs;
	h->base.get_tracked_pose = hmd_get_tracked_pose;
	h->base.get_view_poses = u_device_get_view_poses;
	h->base.get_visibility_mask = u_device_get_visibility_mask;
	h->base.destroy = hmd_destroy;
	h->base.name = XRT_DEVICE_GENERIC_HMD;
	h->base.device_type = XRT_DEVICE_TYPE_HMD;
	h->base.inputs[0].name = XRT_INPUT_GENERIC_HEAD_POSE;
	h->base.supported.orientation_tracking = true;
	h->base.supported.position_tracking = false;
	snprintf(h->base.str, XRT_DEVICE_NAME_LEN, "Oculus Quest (native)");
	snprintf(h->base.serial, XRT_DEVICE_NAME_LEN, "quest1-hmd");
	h->base.tracking_origin->type = XRT_TRACKING_TYPE_OTHER;
	snprintf(h->base.tracking_origin->name, XRT_TRACKING_NAME_LEN, "Quest 1 IMU");

	m_imu_3dof_init(&h->imu.fusion, M_IMU_3DOF_USE_GRAVITY_DUR_20MS);
	m_relation_history_create(&h->history);
	os_thread_helper_init(&h->oth);
	os_thread_helper_init(&h->input_thread);
	os_thread_helper_init(&h->mt.oth);
	os_mutex_init(&h->ctrl_mutex);
	os_mutex_init(&h->mt.wshm_mutex);
	setup_display(h);

	if (want_meta_tracking()) {
		// Meta's sensors HAL owns SyncBoss: no libsyncboss here (proximity still comes from
		// /dev/syncboss_powerstate0 in the compositor target, a multi-reader node).
		h->meta = true;
		h->mt.use_velocity = debug_get_bool_option_quest1_meta_velocity();
		h->base.supported.position_tracking = true;
		snprintf(h->base.tracking_origin->name, XRT_TRACKING_NAME_LEN, "Quest 1 (Meta tracking)");
		if (debug_get_bool_option_quest1_controllers()) {
			for (int i = 0; i < 2; i++) {
				h->ctrl[i] = quest1_controller_create(&h->base, i == 0);
				quest1_controller_set_meta(h->ctrl[i]);
				quest1_controller_set_haptic_fn(h->ctrl[i], controller_haptic_meta, h);
			}
		}
		if (os_thread_helper_start(&h->mt.oth, meta_thread, h) != 0) {
			Q1_ERROR(h, "cannot start the Meta tracking thread");
			goto err;
		}
		u_var_add_root(h, "Quest 1 HMD", true);
		u_var_add_log_level(h, &h->log_level, "log_level");
		Q1_INFO(h, "Meta tracking mode: head and controller poses from q1trackd (%s), no SyncBoss",
		        Q1TRACK_SHM_PATH);
		return &h->base;
	}

	const char *axes = debug_get_option_quest1_imu_axes();
	if (!parse_axes(h, axes)) {
		Q1_ERROR(h, "bad QUEST1_IMU_AXES '%s', expected e.g. '-y,x,z'", axes);
		goto err;
	}

	if (!sb_load(&h->sb)) {
		Q1_ERROR(h, "cannot load libsyncboss.so through libhybris (Android blobs mounted? LD_PRELOAD=libbionictls.so?)");
		goto err;
	}
	// syncboss_init_options_t: [2] interface version (must be 1), [3] disable
	// telemetry (it waits forever for Android's hwservicemanager).
	uint8_t opts[16] = {0, 0, 1, 1};
	int r = h->sb.init(&h->sb_handle, opts);
	if (r != 0) {
		Q1_ERROR(h, "syncboss_init: %d", r);
		h->sb_handle = NULL;
		goto err;
	}
	r = h->sb.imu_enable(h->sb_handle);
	if (r != 0) {
		Q1_ERROR(h, "syncboss_imu_enable: %d", r);
		goto err;
	}
	if (os_thread_helper_start(&h->oth, imu_thread, h) != 0) {
		Q1_ERROR(h, "cannot start the IMU thread");
		goto err;
	}

	bool have_input = h->sb.input_start && h->sb.input_stop && h->sb.wait_device_change && h->sb.set_haptic;
	if (debug_get_bool_option_quest1_controllers() && have_input) {
		for (int i = 0; i < 2; i++) {
			h->ctrl[i] = quest1_controller_create(&h->base, i == 0);
			quest1_controller_set_haptic_fn(h->ctrl[i], controller_haptic, h);
		}
		r = h->sb.input_start(h->sb_handle);
		if (r != 0 || os_thread_helper_start(&h->input_thread, input_thread, h) != 0) {
			Q1_ERROR(h, "syncboss_input_start: %d, no controllers", r);
		} else {
			Q1_INFO(h, "controller radio started: press a button to wake the controllers");
		}
	}

	u_var_add_root(h, "Quest 1 HMD", true);
	u_var_add_log_level(h, &h->log_level, "log_level");
	u_var_add_ro_vec3_f32(h, &h->imu.gyro_bias, "gyro_bias");
	m_imu_3dof_add_vars(&h->imu.fusion, h, "fusion.");

	Q1_INFO(h, "IMU running (axes %s)", axes);
	return &h->base;

err:
	hmd_destroy(&h->base);
	return NULL;
}

bool
quest1_hmd_get_controllers(struct xrt_device *hmd, struct xrt_device **out_left, struct xrt_device **out_right)
{
	struct quest1_hmd *h = q1(hmd);
	if (h->ctrl[0] == NULL) {
		return false;
	}
	*out_left = quest1_controller_xdev(h->ctrl[0]);
	*out_right = quest1_controller_xdev(h->ctrl[1]);
	return true;
}
