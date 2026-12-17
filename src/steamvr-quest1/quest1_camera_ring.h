// Shared-memory ring of tracking-camera framesets, written by one producer process and read by any
// number of consumers (driver_quest1's camera component, debugging tools). See docs/passthrough.md.
//
// Producers: `qcam --ring` today (owns SyncBoss, so only while Monado and Meta's sensors HAL are
// stopped); later a helper that is a second client of Meta's sensors HAL camera stream
// (ICameraProvider::getStream(HEADSET)) so frames come from the same source as Meta's tracking.
//
// Layout: one file (default /dev/shm/quest1-cameras), a q1cam_ring_header followed by slot_count
// pixel areas of slot_bytes each. Each slot holds up to Q1CAM_MAX_CAMS 8-bit grayscale images,
// raw sensor orientation, no metadata line, one after the other at q1cam_ring_slot.cam[i].offset
// (relative to the start of the slot's pixel area).
//
// Protocol (single writer):
//   writer: pick slot (write_count % slot_count); slot.seq++ (odd = writing); fill pixels and
//           metadata; slot.seq++ (even = stable); write_count++ (release); FUTEX_WAKE(&write_count).
//   reader: n = write_count (acquire); if n == last seen: FUTEX_WAIT(&write_count, n, timeout);
//           slot = (n - 1) % slot_count; s0 = slot.seq; copy; s1 = slot.seq; valid if s0 == s1, even.
// With 4 slots and a reader that copies within one frame period (33 ms) torn reads cannot happen in
// practice; the sequence check catches them anyway.
#pragma once

#include <stdint.h>

#define Q1CAM_RING_MAGIC 0x52433151u /* "Q1CR" */
#define Q1CAM_RING_VERSION 1u
#define Q1CAM_RING_DEFAULT_PATH "/dev/shm/quest1-cameras"
#define Q1CAM_MAX_CAMS 4
#define Q1CAM_RING_SLOTS 4

/* frame types, as Meta's sensors HAL FrameType (vendor.oculus.hardware.sensors@1.0) */
#define Q1CAM_FRAME_HEADSET 2u    /* SLAM exposure (the one passthrough uses) */
#define Q1CAM_FRAME_CONTROLLER 3u /* ~40 us exposure for the controller LEDs: useless for viewing */
#define Q1CAM_FRAME_HAND 4u

struct q1cam_ring_cam
{
	uint32_t present; /* 1 if this camera has an image in the slot */
	uint32_t cam_id;  /* calibration Id (camera_calibration_v2.json): 0/2 bottom L/R, 1/3 top L/R */
	uint32_t width;   /* 640 */
	uint32_t height;  /* 480 */
	uint32_t stride;  /* bytes per row */
	uint32_t offset;  /* from the start of the slot's pixel area */
	float exposure_s; /* as reported by the sensor metadata (0 = unknown) */
	float gain;       /* analog gain (0 = unknown) */
};

struct q1cam_ring_slot
{
	volatile uint32_t seq;    /* odd while the writer fills the slot */
	uint32_t frame_type;      /* Q1CAM_FRAME_* */
	uint64_t frameset;        /* producer's frameset counter */
	int64_t capture_mono_ns;  /* mid-exposure, CLOCK_MONOTONIC (0 = unknown, use arrival) */
	int64_t arrival_mono_ns;  /* when the producer got the frameset, CLOCK_MONOTONIC */
	uint32_t ncams;           /* number of cam[] entries filled (present or not) */
	uint32_t _pad;
	struct q1cam_ring_cam cam[Q1CAM_MAX_CAMS];
};

struct q1cam_ring_header
{
	uint32_t magic;       /* Q1CAM_RING_MAGIC, written last at creation */
	uint32_t version;     /* Q1CAM_RING_VERSION */
	uint32_t header_size; /* sizeof(struct q1cam_ring_header): the pixel areas start here */
	uint32_t slot_count;  /* Q1CAM_RING_SLOTS */
	uint32_t slot_bytes;  /* size of each slot's pixel area */
	int32_t producer_pid; /* 0 when the producer exited cleanly */
	volatile uint32_t write_count; /* completed slots since creation (futex word) */
	uint32_t _pad;
	struct q1cam_ring_slot slot[Q1CAM_RING_SLOTS];
};

/* The head pose at each frame set's capture, published by driver_quest1 (it asks Monado for the pose at capture_mono_ns)
 * for the passthrough provider: SteamVR's own poses are predicted to the display time. */
#define Q1CAM_POSES_PATH "/dev/shm/quest1-capture-poses"
#define Q1CAM_POSES_MAGIC 0x50433151u /* "Q1CP" */
#define Q1CAM_POSES_COUNT 16

struct q1cam_pose_entry
{
	volatile uint32_t seq;   /* odd while the writer fills the entry */
	uint32_t _pad;
	int64_t capture_mono_ns; /* the frame set's capture_mono_ns */
	float raw_from_head[12]; /* row-major 3x4, SteamVR's raw tracking space (TrackingUniverseRawAndUncalibrated) */
};

struct q1cam_poses
{
	uint32_t magic;
	volatile uint32_t count; /* entries written since creation: the latest is entry[(count - 1) % COUNT] */
	struct q1cam_pose_entry entry[Q1CAM_POSES_COUNT];
};

/* The passthrough's depth as driver_quest1 meshes it (camera.cpp, the dense stereo grid), for the passthrough provider:
 * each eye's image is filled from the other side's cameras where its own cameras do not see (the nose side, beyond ~47
 * degrees), and those are ~11 cm away, so their pixels must be found through the same depth the roomview mesh has.
 * depth_m[row * cols + col] is metres along the cell's direction from the head (device frame: x right, y up, -z
 * forward; azimuth atan2(x, -z) from az_min to az_max over the columns, elevation asin(y) from el_max down to el_min
 * over the rows), in the head frame at capture_mono_ns, whose raw pose is raw_from_head. valid 0: no depth (the fixed
 * sphere of default_m). */
#define Q1CAM_DEPTH_PATH "/dev/shm/quest1-depth-grid"
#define Q1CAM_DEPTH_MAGIC 0x44433151u /* "Q1CD" */
#define Q1CAM_DEPTH_MAX_CELLS 4096

struct q1cam_depth_grid
{
	uint32_t magic;
	volatile uint32_t seq; /* odd while the writer fills it */
	uint32_t cols, rows, valid, _pad;
	float az_min_deg, az_max_deg, el_min_deg, el_max_deg;
	float default_m;
	float fade_deg;          /* the mesh fades from the grid to default_m over this many degrees inside the grid's edge */
	int64_t capture_mono_ns;
	float raw_from_head[12]; /* row-major 3x4 */
	float depth_m[Q1CAM_DEPTH_MAX_CELLS];
};

/* The depth the mesh takes at grid coordinates (gx, gy) (cell centres at integers, clamped to the grid): bilinear in
 * inverse depth (what a flat surface is linear in), except across a depth edge inside the 2x2 cells, where it goes to
 * one side or the other: blending the near and the far side puts the point in mid-air and stretches the triangles over
 * the edge. The near side wins from 30 % of the weight, since the eye sees a bent hand before a bent wall (Meta's
 * mesh.favor_foreground). Both transitions are ramps, as a hard switch makes a vertex hop when a cell's depth wavers.
 * Until 2026-12-17 the near side won at any weight: a cell-wide rim of the room moved with every near object
 * (docs/passthrough.md, "Semi-global matching"). Used by the mesh (camera.cpp) and by the provider, so both place a point
 * at the same depth. */
static inline float q1cam_depth_at(const float *depth, int cols, int rows, float gx, float gy)
{
	gx = gx < 0 ? 0 : gx > cols - 1 ? (float)(cols - 1) : gx;
	gy = gy < 0 ? 0 : gy > rows - 1 ? (float)(rows - 1) : gy;
	int x0 = (int)gx, y0 = (int)gy, x1 = x0 + 1 < cols ? x0 + 1 : x0, y1 = y0 + 1 < rows ? y0 + 1 : y0;
	float fx = gx - x0, fy = gy - y0;
	float a = 1 / depth[y0 * cols + x0], b = 1 / depth[y0 * cols + x1], c = 1 / depth[y1 * cols + x0], d = 1 / depth[y1 * cols + x1];
	float v = (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
	float far_ = a < b ? a : b, near_ = a > b ? a : b;
	far_ = c < far_ ? c : far_, far_ = d < far_ ? d : far_, near_ = c > near_ ? c : near_, near_ = d > near_ ? d : near_;
	float edge = (near_ / far_ - 1.15f) / 0.2f; /* how much of a depth step the four cells hold */
	if (edge > 0) {
		float side = ((v - far_) / (near_ - far_) - 0.15f) / 0.3f; /* 0 far .. 1 near, half way at 30 % */
		side = side < 0 ? 0 : side > 1 ? 1 : side;
		v += (far_ + (near_ - far_) * side - v) * (edge > 1 ? 1 : edge);
	}
	return 1 / v;
}

/* The same depth as each camera sees it (driver_quest1's camera_views.h), for the provider's pictures
 * (src/camtap/roomview_gpu.h): for every Q1CAM_VIEW_STEP-th raw pixel of the four cameras, the inverse distance from the
 * camera in 1 / Q1CAM_VIEW_SCALE per metre. From the pictures of capture_mono_ns themselves: the provider waits for it. */
#define Q1CAM_VIEWS_PATH "/dev/shm/quest1-depth-views"
#define Q1CAM_VIEWS_MAGIC 0x56433151u /* "Q1CV" */
#define Q1CAM_VIEW_STEP 8
#define Q1CAM_VIEW_COLS (640 / Q1CAM_VIEW_STEP + 1)
#define Q1CAM_VIEW_ROWS (480 / Q1CAM_VIEW_STEP + 1)
#define Q1CAM_VIEW_SCALE 8191.875f /* 65535 is 8 per metre */

struct q1cam_depth_views
{
	uint32_t magic;
	volatile uint32_t seq; /* odd while the writer fills it; a futex word, woken when done */
	uint32_t valid;        /* 0: no depth (switched off): everything at the room view's fixed distance */
	uint32_t _pad;
	int64_t capture_mono_ns;
	uint16_t inverse[Q1CAM_MAX_CAMS][Q1CAM_VIEW_COLS * Q1CAM_VIEW_ROWS]; /* by camera id */
};

static inline uint64_t q1cam_ring_file_size(uint32_t slot_bytes)
{
	return (uint64_t)sizeof(struct q1cam_ring_header) + (uint64_t)Q1CAM_RING_SLOTS * slot_bytes;
}
