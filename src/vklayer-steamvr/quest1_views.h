// Steam Link VR's foveated views, from vrlink to vrcompositor: libquest1_v4l2 in vrlink (src/v4l2shim/quest1_vrlink.c)
// writes them as vrlink submits each frame, the layer in vrcompositor (quest1_modifier.c) reads them as it copies it.
//
// vrlink's frame is an atlas of four views: per eye a sharp inset (the fixed foveation's centre), then the wide view
// it sits in. It submits the wide views (the bounds) and, after each eye's VRTextureWithPoseAndDepth_t, the inset's
// place over the wide view in the atlas and a view count of 2. vrcompositor here leaves the inset out (2026-11-12:
// only the wide view showed, its centre coded with few bits, as the inset was to cover it).
// It also says that vrlink runs (alive_ns), for direct scanout's stream mode (quest1_scanout.c: qs_streaming).
#pragma once
#include <stdint.h>

#define Q1_VIEWS_PATH "/dev/shm/quest1-vrlink-views"

struct q1_views
{
	uint32_t seq;      //!< odd while being written
	uint32_t eyes;     //!< 2 once vrlink submitted a frame with its insets
	float wide[2][4];  //!< each eye's wide view in the atlas: u0 v0 u1 v1
	float inset[2][4]; //!< the inset's place over it, in the atlas; the inset itself is the view just above
	uint64_t alive_ns; //!< CLOCK_MONOTONIC, written every second while vrlink runs
	//! The flags of vrlink's last submit with a picture, and its time (CLOCK_MONOTONIC): bit 19 (0x80000, the app's
	//! alpha blend) is set while the PC keys its frames for the room view (quest1_compat_pipelines.c, qd_room_pipeline).
	//! Last, so that a layer built before them reads the rest as before.
	uint32_t submit_flags;
	uint32_t pad_;
	uint64_t submit_ns;
};

// The head pose of each frame vrlink submits, for vrcompositor's distortion (quest1_modifier_pose.c): the layer pairs
// the picture it copies with the pose of its submit, found by its frame buffer. A file of its own, so that an older
// shim or layer on the other side reads the views above as before.
#define Q1_POSES_PATH "/dev/shm/quest1-vrlink-poses"
#define Q1_POSES 16

struct q1_poses
{
	uint32_t n; //!< submits published: the last is p[(n - 1) % Q1_POSES]
	uint32_t pid; //!< vrlink's process, whose fds fd[] are (0 from a shim older than fd[])
	struct
	{
		uint32_t seq;   //!< its submit's number (n after it), 0 while being written
		int32_t frame;  //!< which of vrlink's 16 frame buffers (its texture set's index) the picture is in
		uint64_t t_ns;   //!< CLOCK_MONOTONIC, just before vrlink's submit reaches vrcompositor
		float pose[12];  //!< the submit's head pose (HmdMatrix34_t: row-major 3x4, the position in its last column)
	} p[Q1_POSES];
	//! vrlink's own fd of each of its frame buffers (p[].frame), the dma-buf it decodes into, -1 if not known: the
	//! layer finds which buffer an image it imports is by comparing files (kcmp). After p[] so that a layer built
	//! before it reads the rest as before.
	int32_t fd[Q1_POSES];
	//! Counts the changes of fd[]: vrlink made new frame buffers in the session (the PC's stream width changed), whose
	//! fds may take the old ones' numbers at other indices, so what the layer learnt of each image is learnt again.
	//! After fd[] so that the other side of an older build reads the rest as before.
	uint32_t fd_gen;
	//! Written by the layer: how many new pictures it has copied, and how long after its submit the last one was, us. vrlink takes
	//! its pictures later by it (quest1_late_start.h). After fd_gen, for the same reason.
	uint32_t copied, copied_us;
	//! Written by the layer: not 0 while it gives each picture to Monado by itself (quest1_live.c). vrlink then goes by the panels' vsync instead of
	//! vrcompositor's frames (src/v4l2shim/quest1_own_pace.h).
	uint32_t live;
	//! ... and how long the last picture took from its submit until its copy was done, us, without the time it waited for other work of the GPU's. When Monado
	//! gets it only then: 1.4 ms more
	uint32_t made_us;
};

// Each submit's views (struct q1_views' eyes, wide and inset), at the index of its entry in q1_poses: the layer draws
// the picture it copied with the views it was sent with, not the last ones published (2026-12-08: the PC changes the
// insets as the headset's dashboard opens or closes, and the one frame drawn with the other picture's insets made the
// stream jump). A file of its own, as q1_poses: a file that grew would be cut short under the layer by an older shim.
#define Q1_PICTURE_VIEWS_PATH "/dev/shm/quest1-vrlink-picture-views"

struct q1_picture_views
{
	struct
	{
		uint32_t seq;  //!< the seq of the q1_poses entry at the same index it belongs to, 0 while being written
		uint32_t eyes; //!< 2: the views below are valid
		float wide[2][4];
		float inset[2][4];
	} v[Q1_POSES];
};
