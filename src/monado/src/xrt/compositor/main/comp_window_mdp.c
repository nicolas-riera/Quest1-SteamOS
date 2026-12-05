// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief  Compositor target for the Quest 1 panels through the MSM MDSS fbdev atomic commit.
 *
 * Zero copy: the target images are gralloc buffers (AHardwareBuffers through
 * libhybris, needs hwservicemanager + the graphics allocator HAL running) that
 * Vulkan renders into and the display engine scans out directly. Each half of
 * the 2880x1600 buffer goes to its own DMA pipe (one per panel/mixer).
 *
 * Frame pacing follows the vsync events of the video mode panels; commit
 * fences only signal one commit later, so they are kept as release fences for
 * reusing images.
 *
 * The proximity sensor (SyncBoss powerstate events) switches the panels off
 * while the headset is not worn; apps are then paced at a low rate.
 * QUEST1_IGNORE_PROX=1 shows frames regardless (development without wearing it).
 *
 * @ingroup comp_main
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE // CPU_SET, pthread_setaffinity_np
#endif
#include <sched.h>

#include "util/u_logging.h"
#include "util/u_misc.h"
#include "util/u_time.h"
#include "os/os_threading.h"
#include "os/os_time.h"

#include "main/comp_window.h"
#include "main/comp_compositor.h"

#include "quest1_direct_proto.h"
#include "quest1_lens_decenter.h"
#include "quest1_spect_spv.h"
#include "quest1_warp_spv.h"
#include "quest1_compose_spv.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <linux/fb.h>

#define __user
// msm_mdp.h has an enum value GC, also an Xlib type.
#define GC msm_mdp_GC
#include <linux/msm_mdp_ext.h>
#undef GC

#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan_android.h>

extern void *
android_dlopen(const char *filename, int flag);
extern void *
android_dlsym(void *handle, const char *symbol);

#define MDP_IMAGES 3
#define MDP_W 2880
#define MDP_H 1600
#define MDP_HALF (MDP_W / 2)
#define MDP_PERIOD_NS (U_TIME_1S_IN_NS / 72)
//! The head pose a commit is shown for, on Monado's pose clock: the vsync before the commit + this (the commit is
//! latched at the next vsync, 13.9 ms later, and scanned out over the period after that: 21 ms to the middle of
//! the panel on paper). History: worn on 2026-11-07, 21 ms deformed the dashboard while the head turned, 10 was
//! better and 3 "no more deformation", but that was before o (the LOCAL to device rotation) stopped learning
//! from moving frames, and with the warp computed right after the vsync (a 13.9 ms extrapolation on top). With 3
//! the user then found the re-projection laggy (2026-11-07 evening): the pose is not ahead of its stamp (Meta's
//! own log puts IMU samples 7-8 ms after capture; libossdk extrapolates its ~20 ms old samples to the time asked).
//! 18 ms (not a user setting: the user wants it fixed, 2026-11-08); "delay=" in /tmp/quest1-reproj overrides it.
//! 2026-11-08: replaced by the measured scan-out below; this is now the time of the panel's middle row (the pose
//! age the driver's prediction follows, and the stats).
#define MDP_DISPLAY_DELAY_DEFAULT_MS (MDP_SCAN_FIRST_MS + MDP_SCAN_MS / 2)
//! The panels' scan-out, measured 2026-11-08 (fb0's mdp_line against its vsync_event, 3000 samples): 116 lines a
//! millisecond (8.6 us a line), line 0 ~0.1 ms after the vsync, the 1600 rows in 13.75 ms. Both panels scan in step,
//! buffer row 0 first (no flip in the commit). A commit made before vsync N+1 is latched there: its row r is lit at
//! vsync N + 13.9 + 0.1 + r * 0.0086 ms. While the head turns, the bottom of the image is lit 13.75 ms after the top:
//! warped for one time, a 100 deg/s turn sheared and stretched it by 1.4 deg (user: "the dashboard and Aurora stretch
//! when I move"). The warp now takes each mesh row's own lighting time, as Meta's per-slice timewarp does.
//! "scan=<ms>" in /tmp/quest1-reproj overrides MDP_SCAN_MS (0 = one time for the whole image, as before).
#define MDP_SCAN_FIRST_MS 14.0f
#define MDP_SCAN_MS 13.75f
//! The vsync thread ticks (picks the newest frame, warps and commits it) this long before the vsync that latches
//! the commit, instead of right after the vsync before: the warp's pose is ~8 ms fresher (less extrapolation)
//! and a frame finished in the first part of the period reaches the panels a vsync sooner. The warp takes 3-4 ms
//! (mesh 1.1-1.4, GPU wait 1.6-2.2 with vrcompositor's work preempted, commit 0.1). Measured with a warp every
//! vsync, head still, 2026-11-07: commits after the latching vsync per 2 s: lead 3 ms 51-143, 4 ms 60-99, 6 ms
//! 0-9, 7 and 8 ms none; vrcompositor at 70-72 fps in each case. 8 left no room under Steam's load (2026-11-09,
//! panels on, Steam's VR page repainted every frame and switched every 2 s, after the priority fixes): the warp's GPU
//! wait went up to 7-12 ms now and then (2.5-3 ms of work: vrcompositor's and Steam's draws are preempted only at
//! their end), and a commit made in the last ~3.5 ms before the vsync blocks in the kernel until it: 1-4 late commits
//! a minute, each a frame shown twice. 10: none in 6.5 minutes of that load; the warp extrapolates 2 ms further.
//! Worn, with Steam and the desktop in use (2026-11-09), 10 still left ~20 late commits a minute at times, each a jump
//! of the whole image: the warp's GPU work waited up to 8.7 ms behind vrcompositor's and Steam's, and a commit made
//! after ~vsync + 8 blocked in the kernel until the vsync after (up to 6.4 ms in MSMFB_ATOMIC_COMMIT). 12.5 (the tick
//! ~1.4 ms after the vsync): none under the same Steam load; the warp extrapolates 2.5 ms further.
//! "lead=<ms>" in /tmp/quest1-reproj sets it, 0 = right after the vsync (as before).
#define MDP_TICK_LEAD_DEFAULT_MS 12.5f
//! Real-time priorities (SCHED_FIFO): the vsync thread (warp + commit) above everything else of the VR stack, the
//! MDP's display thread ("mdss_fb0", FIFO 16 from the kernel) just below. That kernel thread takes each commit to
//! the hardware before the vsync that latches it; behind vrcompositor's and Meta's real-time threads it took one
//! late now and then, and from then on every commit waited for it and came late as well (see commit_late).
//! The compat layer keeps SteamVR's own real-time threads at 50 or below (quest1_display.c).
#define MDP_VSYNC_RT_PRIO 98
#define MDP_DISPLAY_KTHREAD_RT_PRIO 97
//! The thread that takes vrcompositor's frames from its layer ("Quest1 direct"): just above the layer's own
//! threads (50) and Meta's pose thread (52). As a normal thread under Steam's load (load average ~10) it woke late
//! and a frame vrcompositor had finished in time missed the warp: the panels showed the previous one again.
#define MDP_DIRECT_RT_PRIO 53
//! Exists while the panels are (going) off: an external scanout must not commit then.
#define MDP_PANELS_OFF "/tmp/quest1-panels-off"
//! Exists while the proximity sensor says nobody wears the headset (the sensor alone: not standby, not "nothing
//! presented"). driver_quest1 reports it to SteamVR as the HMD's /proximity: without it SteamVR judged presence by
//! the head's motion and stopped the passthrough after ~10 s of a still head (user, 2026-12-01).
#define MDP_UNWORN "/tmp/quest1-unworn"
//! How long the proximity sensor must stay uncovered before the headset counts as taken off (update_worn_locked)
#define MDP_PROX_OFF_HOLD_NS (1500 * U_TIME_1MS_IN_NS)
//! Exists while the headset sleeps (quest1-standby): panels off as if the headset was removed.
#define MDP_STANDBY "/run/quest1-standby"
//! Exists while the boot animation (src/q1splash) keeps its last frame on the panels: we take them over when
//! SteamVR's layer connects (its first frame replaces that one); our own frames (black, before any app) leave
//! them alone. Whoever unlinks it, under its flock, owns the panels from then on.
#define MDP_SPLASH_HOLD "/run/quest1-splash-hold"
//! Exists while the boot animation holds the panels and the headset is not worn: q1splash powers them down, and
//! up again with its last frame once it is gone.
#define MDP_SPLASH_OFF "/run/quest1-splash-off"
//! Time the compositor gets between waking up and the vsync that shows its frame.
#define MDP_RENDER_BUDGET_NS (15 * U_TIME_1MS_IN_NS)
#define PRIV_FLAGS_UBWC_ALIGNED 0x08000000
//! Frame period while the headset is not worn: apps keep running, slowly.
#define MDP_IDLE_PERIOD_NS (MDP_PERIOD_NS * 8)
//! Panels taken off stay powered, showing black, this long before they are powered down (set_panels_locked). Powering
//! them up takes mdss ~290-320 ms (FBIOBLANK unblank, the panels' power-on sequence; measured 2026-12-05 on every
//! put-on), which the user saw as a delay; black on these OLED panels lights no pixel. In standby: powered down at once.
#define MDP_DARK_HOLD_NS (300LL * U_TIME_1S_IN_NS)
//! Put on: the panels wait for a frame vrcompositor made after that, at most this long (direct_tick). The newest frame
//! it had was from the 2 frames a second it makes while the headset is not worn: up to 0.5 s old, shown for a frame or
//! two before the fresh ones (user, 2026-12-05: "an old picture for one frame").
#define MDP_PUTON_WAIT_NS (250LL * U_TIME_1MS_IN_NS)
//! Refreshed every second by the compat layer in vrcompositor while Steam Link VR streams (quest1_scanout.c,
//! qs_stream_flag). With the panels off (nobody wearing the headset) the vsync thread then wakes every period instead
//! of every 100 ms, so vrcompositors frames are still acknowledged at 72 a second: at ~9 fps the PCs pacing, rate
//! control and prediction followed that rate and had to catch up when the headset was put on (a strong tremble for
//! a moment, user 2026-11-17). Not in standby (MDP_STANDBY): the headset is asleep then.
#define MDP_STREAMING "/tmp/quest1-streaming"

// SyncBoss powerstate messages (drivers/staging/oculus uapi syncboss.h)
#define SYNCBOSS_DRIVER_MESSAGE_POWERSTATE_MSG 2
#define SYNCBOSS_PROX_EVENT_PROX_ON 2
#define SYNCBOSS_PROX_EVENT_PROX_OFF 3
struct syncboss_driver_message
{
	uint8_t header_version;
	uint8_t header_length;
	uint8_t from_driver;
	uint32_t type;
	uint32_t data;
} __attribute__((packed));

typedef struct
{
	int version, numFds, numInts;
	int data[];
} mdp_native_handle;

//! A buffer vrcompositor's layer handed over (one panel's half of one display image).
struct direct_buf
{
	AHardwareBuffer *ahb;
	int fd;
	uint32_t stride_px;
	bool ubwc;
	// Vulkan side (warp), made when needed
	VkImage image;
	VkDeviceMemory mem;
	VkImageView view;
	VkFramebuffer fb;      //!< outputs
	VkDescriptorSet set;   //!< sources
	bool transfer_src;     //!< sources: can be blitted from (spect_tick)
	uint32_t w, h;         //!< stream buffers: their size (the others: the layer's eye size)
	bool hud;              //!< a buffer of head-locked overlays (sampled with a transparent border)
	VkDescriptorSet combo; //!< head-locked overlays: theirs and the frame's (warp_render)
};

//! Re-project when /tmp/quest1-reproj does not say otherwise (it says "on" or "off", and tuning values, see warp_read_knobs)
#define MDP_WARP_DEFAULT_ON 1
#define WARP_GRID 40
//! Floats per warp vertex: position, then a texture coordinate per colour channel (red, green, blue)
#define WARP_VTX_FLOATS 8
//! With this file ("1"), SteamVR hands over its eye images undistorted (driver_quest1's ComputeDistortion is
//! the identity) and the warp does the lens distortion, the chromatic aberration and the re-projection in one
//! pass, like Meta's TimeWarp: no inverse lens model, so nothing to mismatch. Read at start.
#define WARP_LENS_FILE "/etc/quest1-warp-lens"
//! Output buffer sets (one buffer a half, 9.8 MB each). 2026-12-04 (a test build counting them): when the warp asked
//! for one, at most two were held by commits (on the panels, latched next), with and without a stream and with the GPU
//! saturated; a fourth set, never used, was 19.6 MB of memory.
#define WARP_OUT_SETS 3
//! A stale frame is not warped again while its delta moved less than this since the last warp (0.4 px)
#define WARP_SKIP_DEG 0.03f
//! Larger render-to-display rotations are not head motion (see direct_tick): such frames are shown unwarped
#define WARP_MAX_DEG 45.0f

//! Objects of the warp pass (see warp_init).
struct direct_vk
{
	bool ready, failed;
	VkRenderPass rp;
	VkSampler sampler;
	VkDescriptorSetLayout dsl;
	VkPipelineLayout pl;
	VkPipeline pipe;
	VkPipeline hud_pipe;    //!< head-locked overlays over the re-projected frame (warp_render)
	VkDescriptorSetLayout hud_dsl; //!< the frame and its head-locked overlays
	VkPipelineLayout hud_pl;
	VkSampler hud_sampler;  //!< transparent border
	bool hud_mesh;          //!< the head-locked overlays' meshes (no rotation) are in the vertex buffer
	//! The same meshes in plain memory, for warp_hud_scissor: the vertex buffer's mapping is write-combined, and
	//! reading them there took 5-7 ms of CPU a vsync (the warp then missed its vsync about once in four, 2026-11-13)
	float *hud_cpu;
	//! Steam Link VR's picture under the frame (warp_render): pipelines by [chroma key][0, 1 head-locked overlays, 2 an
	//! empty frame, 3 its inner cells (warp_split_inner)], one set per half (the frame, the picture, the head-locked
	//! overlays: written for each warp, which waits for the GPU)
	VkPipeline comp_pipe[2][4];
	//! a frame with something drawn: its inner cells (warp_split_inner: no inset, in the picture's view), without and
	//! with head-locked overlays (no chroma key)
	VkPipeline comp_inner[2];
	VkDescriptorSetLayout comp_dsl;
	VkPipelineLayout comp_pl;
	VkDescriptorSet comp_set[2];
	VkSampler comp_sampler; //!< the picture's: clamped to its edge (the shader blacks out what lies outside its view)
	VkDescriptorPool dpool;
	VkBuffer vbuf, ibuf;
	VkDeviceMemory vmem, imem;
	float *vptr;
	uint32_t nidx;
	//! the index buffer's mapping: all the cells (nidx indices), then each half's cells that show anything (warp_cull,
	//! ncull[h] indices at nidx * (1 + h))
	uint16_t *iptr;
	uint32_t ncull[2];
	uint32_t ninner[2]; //!< the first of those: the inner cells (warp_split_inner), drawn with an INNER variant
	VkCommandPool cpool;
	VkCommandBuffer cmd;
	VkFence fence;
	VkQueryPool qp;
};

//! Remote Play spectator (see spect_tick): its conversion objects and shared file
struct direct_spect
{
	bool ready, failed;
	VkSampler sampler;
	VkDescriptorSetLayout dsl;
	VkDescriptorPool dpool;
	VkDescriptorSet set;
	VkPipelineLayout playout;
	VkPipeline pipeline; //!< quest1_spect_spv.h: crop, scale and NV12 in one compute pass
	VkBuffer gbuf;       //!< the NV12 frame, written by the shader (device memory)
	VkDeviceMemory gbuf_mem;
	VkBuffer buf; //!< gbuf copied here for the CPU: cached memory is not allowed for storage buffers on this blob
	VkDeviceMemory buf_mem;
	uint8_t *map;
	VkDevice device;                               //!< for the thread's invalidate
	PFN_vkInvalidateMappedMemoryRanges invalidate; //!< not in vk_bundle
	bool noncoherent; //!< buf_mem needs an invalidate before the thread reads it
	VkCommandPool cpool;
	VkCommandBuffer cmd;
	VkFence fence;
	bool submitted;   //!< a copy is on the GPU
	int busy;         //!< atomic: from a copy's submit until the thread has published it
	int64_t last_ns;  //!< last copy submitted
	int64_t want_ns;  //!< last tick that wanted copies
	int fd;           //!< the shared file, mapped at shm
	uint8_t *shm;
	size_t shm_size;
	bool thread_running;
	pthread_mutex_t mtx;
	pthread_cond_t cond;
	bool go;
};

struct mdp_direct_stats
{
	int64_t since_ns;
	uint32_t warp_commits, fresh_warped, raw_commits, no_set, angle_n, skipped;
	uint32_t wild; //!< frames not warped: delta above WARP_MAX_DEG
	double gpu_ms_sum, gpu_ms_max, cpu_ms_sum, angle_sum, angle_max;
	double mesh_ms_sum, wait_ms_sum, commit_ms_sum;
	double ax_sum, ay_sum, az_sum; //!< |delta| about the head's x / y / z axes (deg)
	double oe_sum, oe_max;         //!< how far each new o estimate is from the running o (deg)
	uint32_t oe_n;
	double age_ms_sum, age_ms_min, age_ms_max; //!< new frames: display time - the time their pose was predicted for
	uint32_t age_n;
	uint32_t late;      //!< commits that returned after the next vsync: that vsync showed the previous image again
	uint32_t late_skips; //!< ticks without a commit after one that waited in the kernel and came late (commit_late)
	uint32_t gaps;      //!< vsync events never seen (the thread woke more than a period late)
	double wake_ms_max; //!< vsync event -> this thread running
	uint32_t received;   //!< frames of the layer received
	uint32_t hud;        //!< of them, with head-locked overlays apart (Q1D_FRAME's hud)
	uint32_t composed;   //!< of them, with Steam Link VR's picture to put under them (Q1D_FRAME's stream)
	uint32_t superseded; //!< frames replaced by a newer one before a tick took them: never on the panels
	uint32_t queued;     //!< ticks that showed `pend`, a frame a newer one had come after
	//! when the frames came, in 2 ms steps after the last tick (MDP_PERIOD_NS / 2 ms = 7 buckets): a frame that comes
	//! right after a tick waits a whole period, two in the same period lose the first
	uint32_t phase[7];
	//! The warp's head prediction, checked once its time has passed (pred): how far the orientation it warped to was
	//! from the one tracked at that time
	double perr_sum, perr_max;
	uint32_t perr_n, perr_over[3]; //!< over 0.1, 0.25, 0.5 deg
};

#define DIRECT_COMMITS 4

/*!
 * vrcompositor's layer (QUEST1_DIRECT_SCANOUT) hands us its half buffers and announces each finished
 * frame (quest1_direct_proto.h). Everything below is protected by `lock`, except where noted. Lock
 * order: lock, then the vsync thread's mutex.
 */
struct mdp_direct
{
	int listen_fd;
	int client_fd; //!< -1 when no layer is connected; read without the lock by external_scanout_active
	pthread_t thread;
	bool thread_running;
	volatile bool running;
	pthread_mutex_t lock;

	struct direct_buf buf[Q1D_MAX_IMAGES][2];
	//! SteamVR's head-locked overlays (its HUD: volume, IPD), drawn by the layer apart from the frame (Q1D_FRAME's hud).
	//! In the frame, the re-projection turned them with the world by the frame's prediction error, and they trembled
	//! while the head moved (user, 2026-11-13: "exactly like the stream"); apart, they get the lens only.
	struct direct_buf hud[Q1D_HUD_SETS][2];
	//! The layer's copies of Steam Link VR's pictures (Q1D_FRAME's `stream`): put under the frame by the warp
	struct direct_buf stream[Q1D_STREAM_BUFS];
	uint32_t count, height;
	//! the layer's buffers: the panel's size, or (scene mode, /etc/quest1-warp-lens "2") vrcompositor's undistorted eye
	//! renders, of its render size, which only the warp (lens mode) can show
	uint32_t in_w, in_h;
	bool bgra;
	bool held[Q1D_MAX_IMAGES]; //!< the layer gave us this image (Q1D_FRAME) and it has not been released

	int latest; //!< newest frame's image, the source of every re-projection; -1 none
	struct direct_frame
	{
		uint64_t frame;
		int64_t time_ns;
		float q[4];
		bool pose_valid;
		int hud;             //!< the set of `hud` holding its head-locked overlays, -1 when they are in the frame
		uint32_t hud_halves; //!< bit h: half h has some
		float hud_rect[2][4]; //!< where in each half's buffer (u0, v0, u1, v1)
		struct q1d_stream stream; //!< Steam Link VR's picture under the frame (buf -1: none)
	} latest_frame;
	bool fresh;        //!< `latest` was not on the panels yet
	bool need_refresh; //!< the panels came back on: show the latest frame again
	bool lost_now;     //!< the head is not tracked at this tick: commits show MDP_LOST_COLOR (head_lost)
	bool lost_shown;   //!< ... and the panels show it

	//! A frame not on the panels yet when a newer one came (`latest` was still fresh): the next tick shows it, the one
	//! after shows the newer one. vrcompositor needs ~13.2 ms of a 13.9 ms period for a frame: when its frames come
	//! close to our tick, one can land just before it and the next just after the one after, two in a period and none
	//! in the next. Showing only the newest skipped the first and showed the second twice: a jump each time, in bursts
	//! (2026-11-09). A frame of delay instead, until vrcompositor misses a vsync and the queue empties without a
	//! repeat. At most one frame waits (a third one in a period skips the oldest). -1 none.
	int pend;
	struct direct_frame pend_frame;

	//! Commits that may still show an image: until their release fence signals
	struct
	{
		int release_fence, retire_fence; //!< -1 when none
		int image;                       //!< image of the layer shown by it
		uint64_t frame;                  //!< frame to report as displayed when the retire fence signals, 0 none
		uint64_t serial;                 //!< commit order
		int out;                         //!< output set (warped) shown by it, -1 when the layer's image
	} commits[DIRECT_COMMITS];
	uint64_t serial;

	//! Warp: output buffers, Vulkan objects, tuning knobs (warp_read_knobs)
	struct direct_buf out[WARP_OUT_SETS][2];
	struct direct_vk vk;
	struct direct_spect spect;
	float spect_delta[4]; //!< the rotation of the last warp (spect_tick re-projects the spectator's frame with it)
	struct
	{
		bool off;
		float yaw_deg, thr_deg, delay_ms, scan_ms;
		float display_delay_ms; //!< the effective display delay (setting, or the delay= knob)
		float lead_ms;          //!< tick lead before the latching vsync (MDP_TICK_LEAD_DEFAULT_MS)
		float rx_deg, ry_deg, rz_deg; //!< constant frame rotation R: delta' = conj(R) * delta * R
		int ack_mode;                 //!< perf: when a frame is reported displayed: 0 retire, 1 commit (default), 2 next vsync
		uint32_t sign;
		int64_t read_ns;
	} knobs;
	//! The warp on the panels: of frame `held_frame` by `held_delta`; a stale frame whose delta moved less than
	//! SKIP_DEG since is not warped again (the panels keep the commit). held_frame 0 when the panels show
	//! something else.
	uint64_t held_frame;
	uint64_t ack_pending; //!< ack mode vsync: frame committed, reported displayed at the next vsync
	float held_delta[4];
	uint32_t skipped;
	//! Device space = o * LOCAL, estimated from the render poses. A constant per OpenXR session of driver_quest1
	//! (its LOCAL space is created at the head's yaw then), so it starts over with each layer connection.
	float o[4];
	bool o_valid;
	uint32_t o_n;   //!< estimates averaged into o since it was seeded
	uint32_t o_far; //!< consecutive estimates far from o: LOCAL changed (recentred, new session), seed again
	//! The layer's images are undistorted eye renders (WARP_LENS_FILE): the warp does the lens distortion
	bool lens, lens_read;
	//! Their extent in tangents of each half's view (h: half 0 is view 1), as driver_quest1 projects them
	float tan_l[2], tan_r[2], tan_u[2], tan_d[2];
	uint64_t calibrated_frame;
	int64_t left_ns; //!< when the layer went away

	struct mdp_direct_stats stats;
	int64_t prev_vsync; //!< the last vsync direct_tick saw (gap detection)
	int64_t last_tick_ns; //!< when direct_tick last ran for a vsync with the panels on (arrival phase stats)
	//! The orientations the warp predicted, for the time they were for (direct_check_predictions)
	struct
	{
		int64_t at_ns;
		float q[4];
	} pred[16];
	uint32_t pred_n;
	int64_t tick_offset_ns; //!< how long after its vsync the vsync thread meant to tick (the lead's sleep)
	int64_t commit_ioctl_ns; //!< how long the last MSMFB_ATOMIC_COMMIT took
	//! This tick's warp (for the late-commit log): mesh build, submit-to-fence wait, GPU execution
	int64_t tick_mesh_ns, tick_wait_ns;
	int64_t tick_st[4]; //!< warp start, warp done, commit start, commit done (CLOCK_MONOTONIC)
	double tick_gpu_ms;
	//! The last commit waited in the kernel (mdss_fb_pan_idle: the MDP's display thread was still in
	//! mdss_mdp_video_wait4comp for the commit before) and was only taken at the vsync it was meant for: too late to
	//! be latched there, the display thread waits for the vsync after it, and the next tick's commit waits for that
	//! one in turn. Seen worn on 2026-11-08 as soon as Steam worked (its GPU work made one warp late): every commit
	//! of 2-10 s stretches blocked ~5 ms and came late, each frame shown a vsync after the time its warp was made for,
	//! and the view trembled. The tick after such a commit commits nothing (that commit is what the next vsync shows):
	//! one image comes late, the next tick is on time again.
	bool commit_late;

	int (*recv_handle)(int, AHardwareBuffer **);
};

struct mdp_target
{
	struct comp_target base;

	struct mdp_direct direct;

	int fb_fd;
	int vsync_fd;
	int prox_fd; //!< /dev/syncboss_powerstate0, -1 when proximity is ignored.
	struct os_thread_helper vsync_thread;
	int64_t last_vsync_ns;   //!< Protected by vsync_thread's mutex.
	int64_t last_present_ns; //!< Protected by vsync_thread's mutex.

	const mdp_native_handle *(*get_native_handle)(const AHardwareBuffer *);

	struct comp_target_image images[MDP_IMAGES];
	AHardwareBuffer *ahb[MDP_IMAGES];
	VkDeviceMemory memory[MDP_IMAGES];
	int buffer_fd[MDP_IMAGES];
	bool ubwc[MDP_IMAGES];
	uint32_t stride_px[MDP_IMAGES];
	int release_fence[MDP_IMAGES]; //!< Signals when the image is no longer scanned out.
	uint32_t next_image;

	int64_t frame_id;
	int64_t last_display_ns;

	//! Timing statistics, logged every few seconds.
	struct
	{
		int64_t since_ns;
		uint32_t presents;
		int64_t fence_wait_ns, gpu_wait_ns, max_gpu_wait_ns, late_ns;
		uint32_t late;
	} stats;
	bool has_init_vulkan;
	bool unblanked; //!< Protected by vsync_thread's mutex.
	bool dark;      //!< Panels powered, showing black (MDP_DARK_HOLD_NS). Protected by vsync_thread's mutex.
	int64_t dark_since_ns; //!< When they went dark. Protected by vsync_thread's mutex.
	bool worn;      //!< Proximity sensor covered and not in standby. Protected by vsync_thread's mutex.
	int64_t worn_ns; //!< When worn last turned true. Protected by vsync_thread's mutex.
	bool prox_worn; //!< Proximity sensor covered (removals held for MDP_PROX_OFF_HOLD_NS). Protected by vsync_thread's mutex.
	bool prox_covered;   //!< What the sensor said last. Protected by vsync_thread's mutex.
	int64_t prox_off_ns; //!< When it said uncovered. Protected by vsync_thread's mutex.
	bool standby;   //!< MDP_STANDBY exists. Protected by vsync_thread's mutex.
	bool splash_done; //!< MDP_SPLASH_HOLD is gone or was taken. Protected by vsync_thread's mutex.

	bool external;               //!< Another process scans out (external_scanout_active).
	int64_t external_checked_ns; //!< When MDP_EXTERNAL_SCANOUT was last read.
	int64_t external_since_ns;   //!< When external last changed.
};

static inline struct mdp_target *
mdpt(struct comp_target *ct)
{
	return (struct mdp_target *)ct;
}

static void
close_fd(int *fd)
{
	if (*fd >= 0) {
		close(*fd);
		*fd = -1;
	}
}


/*
 *
 * Vsync.
 *
 */

/*
 * Brightness and the panels' factory calibration.
 *
 * The user's brightness is SteamVR's display brightness (steamvr/analogGain: the dashboard's Video settings, Steam's
 * quick menu), which driver_quest1 writes to MDP_BRIGHTNESS_FILE in percent (linear light, 2-100). It used to drive
 * the backlight, but the two OLED panels drift apart at low backlight levels (user, 2026-11-07: the right eye
 * dimmer), while they match at full drive, where Meta calibrated them. So the backlight stays at QUEST1_BRIGHTNESS
 * (default 255) and the brightness is a gain in each panel's display engine colour stage (DSPP PCC, one per
 * DSI/panel, applied by the MDP to every frame at no GPU cost).
 *
 * The same per-panel PCC gains also equalise the two panels' white (colour and luminance) from Meta's factory data,
 * /persist/calibration/display/<left|right>/<panel serial>.uniformity (read only): "UNIF" then 23 floats, of which
 * [0..8] are the panel's RGB -> XYZ matrix (rows X, Y, Z, linear light, full drive) and [9] its white luminance
 * (cd/m2). Both panels are driven to the same white, the mean of their native whites, scaled so no channel exceeds
 * full drive: per-channel gains of 1-2 %. A diagonal gain is exact in linear light and in the panels' gamma-encoded
 * space alike (g^(1/2.2)), which is where PCC works. The rest of the calibration (the per-pixel .mura files) would
 * need a GPU pass on every frame, which frames shown without re-projection don't get.
 */
#define MDP_BRIGHTNESS_FILE "/tmp/quest1-brightness"
#define MDP_CALIB_DIR "/persist/calibration/display"
#define MDP_PCC_ONE 32768.0f //!< PCC coefficient for a gain of 1 (MDSS v1.7)

static float panel_gain[2][3] = {{1, 1, 1}, {1, 1, 1}}; //!< per-channel linear gain, [0] left eye, [1] right eye
static float brightness_set = -1.0f;                    //!< the brightness percent last applied

//! Reads one panel's uniformity file: its RGB -> XYZ matrix scaled by its white luminance.
static bool
read_uniformity(const char *side, double m[9])
{
	char dir[96];
	snprintf(dir, sizeof(dir), MDP_CALIB_DIR "/%s", side);
	DIR *d = opendir(dir);
	if (d == NULL) {
		return false;
	}
	bool ok = false;
	struct dirent *e;
	while (!ok && (e = readdir(d)) != NULL) {
		size_t n = strlen(e->d_name);
		if (n < 12 || strcmp(e->d_name + n - 11, ".uniformity") != 0) {
			continue;
		}
		char path[384];
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		unsigned char b[96];
		FILE *f = fopen(path, "rb");
		if (f == NULL) {
			continue;
		}
		size_t got = fread(b, 1, sizeof(b), f);
		fclose(f);
		if (got != sizeof(b) || memcmp(b, "UNIF", 4) != 0) {
			continue;
		}
		float v[23];
		memcpy(v, b + 4, sizeof(v));
		if (!(v[9] > 10.0f && v[9] < 1000.0f)) {
			continue;
		}
		for (int i = 0; i < 9; i++) {
			m[i] = (double)v[i] * v[9];
		}
		ok = true;
	}
	closedir(d);
	return ok;
}

static bool
invert3(const double m[9], double r[9])
{
	double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
	             m[2] * (m[3] * m[7] - m[4] * m[6]);
	if (fabs(det) < 1e-9) {
		return false;
	}
	r[0] = (m[4] * m[8] - m[5] * m[7]) / det;
	r[1] = (m[2] * m[7] - m[1] * m[8]) / det;
	r[2] = (m[1] * m[5] - m[2] * m[4]) / det;
	r[3] = (m[5] * m[6] - m[3] * m[8]) / det;
	r[4] = (m[0] * m[8] - m[2] * m[6]) / det;
	r[5] = (m[2] * m[3] - m[0] * m[5]) / det;
	r[6] = (m[3] * m[7] - m[4] * m[6]) / det;
	r[7] = (m[1] * m[6] - m[0] * m[7]) / det;
	r[8] = (m[0] * m[4] - m[1] * m[3]) / det;
	return true;
}

//! panel_gain from the factory calibration (left at 1 when it is missing or looks wrong).
static void
load_panel_calibration(void)
{
	static const char *sides[2] = {"left", "right"};
	double m[2][9], inv[2][9], w[3] = {0, 0, 0}, g[2][3], top = 0;
	for (int p = 0; p < 2; p++) {
		if (!read_uniformity(sides[p], m[p]) || !invert3(m[p], inv[p])) {
			U_LOG_W("mdp: no panel calibration for the %s eye: panels not equalised", sides[p]);
			return;
		}
		for (int r = 0; r < 3; r++) {
			w[r] += 0.5 * (m[p][r * 3] + m[p][r * 3 + 1] + m[p][r * 3 + 2]);
		}
	}
	for (int p = 0; p < 2; p++) {
		for (int c = 0; c < 3; c++) {
			g[p][c] = inv[p][c * 3] * w[0] + inv[p][c * 3 + 1] * w[1] + inv[p][c * 3 + 2] * w[2];
			top = fmax(top, g[p][c]);
		}
	}
	for (int p = 0; p < 2; p++) {
		for (int c = 0; c < 3; c++) {
			if (!(g[p][c] / top > 0.8 && g[p][c] / top <= 1.0)) {
				U_LOG_W("mdp: panel calibration out of range (%s %d: %.3f): panels not equalised", sides[p], c,
				        g[p][c] / top);
				return;
			}
		}
	}
	for (int p = 0; p < 2; p++) {
		for (int c = 0; c < 3; c++) {
			panel_gain[p][c] = (float)(g[p][c] / top);
		}
	}
	U_LOG_W("mdp: panel calibration: left eye gains %.4f %.4f %.4f, right eye %.4f %.4f %.4f", panel_gain[0][0],
	        panel_gain[0][1], panel_gain[0][2], panel_gain[1][0], panel_gain[1][1], panel_gain[1][2]);
}

/*
 * Files the vsync thread used to read or write itself (the brightness and standby flags, the test knobs, the
 * snapshot trigger, the pose age for driver_quest1), now read and written by a normal thread of their own: under
 * Steam's load a plain unlink() of the snapshot trigger in /tmp took 4-5 ms now and then in the middle of a tick,
 * and the commit came after the vsync (2026-11-09, late-commit log). The vsync thread only reads this memory.
 */
#define MDP_FILES_PERIOD_MS 100
#define MDP_SNAP_TRIGGER "/tmp/quest1-snap-monado"
//! Remote Play spectator: q1apps asks for the copies with this file (see spect_tick)
#define SPECT_TRIGGER "/tmp/quest1-spectator"
static struct
{
	pthread_mutex_t lock; //!< perf and reproj; the vsync thread only try-locks it
	char perf[64], reproj[160];
	bool reproj_exists;
	int standby;           //!< MDP_STANDBY exists (atomic)
	int brightness_x100;   //!< the brightness setting * 100 (atomic)
	int snap;              //!< the snapshot trigger exists (atomic)
	int spect;             //!< SPECT_TRIGGER exists (atomic)
	unsigned long age_seq; //!< pose age for driver_quest1: the vsync thread sets age_ms, then bumps this
	double age_ms;
} mdp_files = {.lock = PTHREAD_MUTEX_INITIALIZER, .brightness_x100 = 10000};

static float
brightness_from_file(void);

static void
read_text(const char *path, char *buf, size_t size, bool *exists)
{
	buf[0] = 0;
	FILE *f = fopen(path, "r");
	if (exists != NULL) {
		*exists = f != NULL;
	}
	if (f != NULL) {
		size_t n = fread(buf, 1, size - 1, f);
		fclose(f);
		buf[n] = 0;
	}
}

static void
mdp_files_poll(void)
{
	char perf[sizeof(mdp_files.perf)], reproj[sizeof(mdp_files.reproj)];
	bool reproj_exists;
	read_text("/tmp/quest1-perf", perf, sizeof(perf), NULL);
	read_text("/tmp/quest1-reproj", reproj, sizeof(reproj), &reproj_exists);
	pthread_mutex_lock(&mdp_files.lock);
	memcpy(mdp_files.perf, perf, sizeof(perf));
	memcpy(mdp_files.reproj, reproj, sizeof(reproj));
	mdp_files.reproj_exists = reproj_exists;
	pthread_mutex_unlock(&mdp_files.lock);
	__atomic_store_n(&mdp_files.standby, access(MDP_STANDBY, F_OK) == 0, __ATOMIC_RELAXED);
	__atomic_store_n(&mdp_files.brightness_x100, (int)(brightness_from_file() * 100.0f + 0.5f), __ATOMIC_RELAXED);
	__atomic_store_n(&mdp_files.snap, access(MDP_SNAP_TRIGGER, F_OK) == 0, __ATOMIC_RELAXED);
	__atomic_store_n(&mdp_files.spect, access(SPECT_TRIGGER, F_OK) == 0, __ATOMIC_RELAXED);
	static unsigned long written;
	unsigned long seq = __atomic_load_n(&mdp_files.age_seq, __ATOMIC_ACQUIRE);
	if (seq != written) {
		// for driver_quest1's pose prediction (ReadPoseAge): "<sequence> <ms>", replaced atomically
		written = seq;
		FILE *af = fopen("/run/monado/quest1-pose-age.tmp", "w");
		if (af != NULL) {
			fprintf(af, "%lu %.2f\n", seq, mdp_files.age_ms);
			fclose(af);
			chmod("/run/monado/quest1-pose-age.tmp", 0644);
			rename("/run/monado/quest1-pose-age.tmp", "/run/monado/quest1-pose-age");
		}
	}
}

static void *
mdp_files_thread(void *arg)
{
	(void)arg;
	struct sched_param sp = {0};
	pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
	pthread_setname_np(pthread_self(), "Quest1 files");
	for (;;) {
		os_nanosleep(MDP_FILES_PERIOD_MS * U_TIME_1MS_IN_NS);
		mdp_files_poll();
	}
	return NULL;
}

static void
mdp_files_start(void)
{
	mdp_files_poll();
	pthread_t th;
	if (pthread_create(&th, NULL, mdp_files_thread, NULL) == 0) {
		pthread_detach(th);
	} else {
		U_LOG_E("mdp: cannot start the files thread");
	}
}

//! The brightness setting in percent (1-100), 100 without one (mdp_files' copy).
static float
brightness_wanted(void)
{
	return (float)__atomic_load_n(&mdp_files.brightness_x100, __ATOMIC_RELAXED) / 100.0f;
}

static float
brightness_from_file(void)
{
	FILE *f = fopen(MDP_BRIGHTNESS_FILE, "r");
	if (f != NULL) {
		float pct = 0;
		int n = fscanf(f, "%f", &pct);
		fclose(f);
		if (n == 1 && pct >= 1.0f && pct <= 100.0f) {
			return pct;
		}
	}
	return 100.0f;
}

static void
write_backlight(int level)
{
	int fd = open("/sys/class/leds/lcd-backlight/brightness", O_WRONLY | O_CLOEXEC);
	if (fd < 0) {
		return;
	}
	char buf[8];
	int n = snprintf(buf, sizeof(buf), "%d", level);
	if (write(fd, buf, n) < 0) {
		U_LOG_W("mdp: cannot set the backlight: %s", strerror(errno));
	}
	close(fd);
}

//! Programs both panels' PCC: their calibration gains times the brightness (taken at the next commit).
static void
apply_pcc(struct mdp_target *t, float pct)
{
	float k = powf(pct / 100.0f, 1.0f / 2.2f); // PCC works on gamma-encoded values
	// The left DSPP drives the framebuffer's left half, which is the right eye's panel (the fb is turned by 180
	// degrees).
	static const uint32_t split[2] = {MDSS_PP_SPLIT_RIGHT_ONLY, MDSS_PP_SPLIT_LEFT_ONLY};
	for (int eye = 0; eye < 2; eye++) {
		struct mdp_pcc_data_v1_7 d;
		struct msmfb_mdp_pp pp;
		memset(&d, 0, sizeof(d));
		memset(&pp, 0, sizeof(pp));
		d.r.r = (uint32_t)lroundf(MDP_PCC_ONE * k * powf(panel_gain[eye][0], 1.0f / 2.2f));
		d.g.g = (uint32_t)lroundf(MDP_PCC_ONE * k * powf(panel_gain[eye][1], 1.0f / 2.2f));
		d.b.b = (uint32_t)lroundf(MDP_PCC_ONE * k * powf(panel_gain[eye][2], 1.0f / 2.2f));
		pp.op = mdp_op_pcc_cfg;
		pp.data.pcc_cfg_data.version = mdp_pcc_v1_7;
		pp.data.pcc_cfg_data.block = MDP_LOGICAL_BLOCK_DISP_0;
		pp.data.pcc_cfg_data.ops = MDP_PP_OPS_WRITE | MDP_PP_OPS_ENABLE | split[eye];
		pp.data.pcc_cfg_data.cfg_payload = &d;
		if (ioctl(t->fb_fd, MSMFB_MDP_PP, &pp) < 0) {
			U_LOG_W("mdp: cannot set the panels' colour gains: %s", strerror(errno));
			return;
		}
	}
	brightness_set = pct;
}

/*!
 * mdss brings the panels back at its default backlight (127 of 255) on every unblank, while the
 * LED class keeps showing the last value written: rewriting that same value does nothing. Write
 * a different level first, then QUEST1_BRIGHTNESS (default 255). One level drives both panels
 * (the dual-DSI panel's backlight DCS command is broadcast). Then the PCC gains (brightness).
 */
static void
set_brightness(struct mdp_target *t)
{
	const char *e = getenv("QUEST1_BRIGHTNESS");
	int level = e ? atoi(e) : 255;
	if (level <= 0 || level > 255) {
		level = 255;
	}
	write_backlight(level > 1 ? level - 1 : 2);
	write_backlight(level);
	apply_pcc(t, brightness_wanted());
}

//! Follows the setting while the panels are on (twice a second). Call with vsync_thread's mutex held.
static void
poll_brightness_locked(struct mdp_target *t)
{
	static int64_t last_ns;
	int64_t now = os_monotonic_get_ns();
	if (!t->unblanked || now - last_ns < 500 * U_TIME_1MS_IN_NS) {
		return;
	}
	last_ns = now;
	float pct = brightness_wanted();
	if (pct != brightness_set) {
		apply_pcc(t, pct);
		U_LOG_W("mdp: brightness %.0f %%", pct);
	}
}

//! The MDP's display kernel thread ("mdss_fb0") to MDP_DISPLAY_KTHREAD_RT_PRIO. The kernel starts it when the panels
//! are powered on, at FIFO 16, so this runs after each unblank.
static void
boost_display_kthread(void)
{
	DIR *d = opendir("/proc");
	if (d == NULL) {
		return;
	}
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] < '1' || e->d_name[0] > '9') {
			continue;
		}
		char path[300], comm[32] = {0};
		snprintf(path, sizeof(path), "/proc/%s/comm", e->d_name);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			continue;
		}
		ssize_t n = read(fd, comm, sizeof(comm) - 1);
		close(fd);
		if (n > 0 && strcmp(comm, "mdss_fb0\n") == 0) {
			struct sched_param sp = {.sched_priority = MDP_DISPLAY_KTHREAD_RT_PRIO};
			int r = sched_setscheduler(atoi(e->d_name), SCHED_FIFO, &sp);
			U_LOG_W("mdp: display kernel thread %s: SCHED_FIFO %d %s", e->d_name, MDP_DISPLAY_KTHREAD_RT_PRIO,
			        r == 0 ? "ok" : strerror(errno));
		}
	}
	closedir(d);
}

/*!
 * Panels on while frames come in, off otherwise: when the last app goes away
 * the compositor stops presenting and the display engine would keep scanning
 * out the last frame (OLED burn-in). The GPU runs at full clock only while
 * showing frames; msm-adreno-tz never ramps up without Android's services.
 * Call with vsync_thread's mutex held.
 */
static void
set_panels_locked(struct mdp_target *t, bool on);

static bool
commit_black_locked(struct mdp_target *t);

/*!
 * Take the panels over from the boot animation's held frame (MDP_SPLASH_HOLD), if it still holds them: they stay
 * lit for our first frame, or are blanked here (@p blank: the headset is not worn).
 * Call with vsync_thread's mutex held.
 */
static void
take_splash_locked(struct mdp_target *t, bool blank)
{
	if (t->splash_done) {
		return;
	}
	t->splash_done = true;
	int fd = open(MDP_SPLASH_HOLD, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		return;
	}
	struct stat st;
	// q1splash holds the lock only while it blanks the panels itself (its timeout)
	if (flock(fd, LOCK_EX) == 0 && fstat(fd, &st) == 0 && st.st_nlink > 0) {
		unlink(MDP_SPLASH_HOLD);
		unlink(MDP_SPLASH_OFF);
		U_LOG_W("mdp: panels taken over from the boot animation%s", blank ? ", headset not worn: off" : "");
		if (blank) {
			t->unblanked = true; // lit by q1splash
			set_panels_locked(t, false);
		}
	}
	close(fd);
}

//! The boot animation still holds the panels (MDP_SPLASH_HOLD exists). Call with vsync_thread's mutex held.
static bool
splash_held_locked(struct mdp_target *t)
{
	if (t->splash_done) {
		return false;
	}
	if (access(MDP_SPLASH_HOLD, F_OK) == 0) {
		return true;
	}
	t->splash_done = true;
	return false;
}

static void
set_panels_locked(struct mdp_target *t, bool on)
{
	if (on && !t->unblanked) {
		take_splash_locked(t, false);
	}
	if (on == t->unblanked) {
		// Off already, never lit by us: q1splash blanks the panels itself when SteamVR shows nothing in time (a boot
		// with nobody wearing the headset). MDP_PANELS_OFF was then never made, and vrcompositor's layer rendered 72
		// frames a second for nobody until the first put-on (2026-11-30).
		if (!on && access(MDP_PANELS_OFF, F_OK) != 0) {
			int flag = open(MDP_PANELS_OFF, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
			if (flag >= 0) {
				close(flag);
			}
		}
		return;
	}
	int gov = open("/sys/class/kgsl/kgsl-3d0/devfreq/governor", O_WRONLY | O_CLOEXEC);
	if (gov >= 0) {
		const char *g = on ? "performance" : "msm-adreno-tz";
		if (write(gov, g, strlen(g)) < 0) {
			U_LOG_W("mdp: cannot set the GPU governor: %s", strerror(errno));
		}
		close(gov);
	}
	// An external scanout (MDP_EXTERNAL_SCANOUT) must not commit while the panels power down: a
	// commit queued then never completes and wedges mdss (every later FBIOBLANK times out). So
	// MDP_PANELS_OFF tells it to stop first, and gives its last commit time to complete.
	if (!on) {
		int flag = open(MDP_PANELS_OFF, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (flag >= 0) {
			close(flag);
		}
		os_nanosleep(60 * U_TIME_1MS_IN_NS);
	}
	// Off: dark first (black on powered panels, MDP_DARK_HOLD_NS), powered down later by the vsync thread
	// (panels_power_down_locked), at once in standby. Back on from dark is a commit away; from powered down it is mdss's
	// ~300 ms power-on sequence.
	bool was_dark = t->dark;
	if (!on && !t->standby && commit_black_locked(t)) {
		unsigned int vsync_off = 0; // (no vsync events while nothing is shown)
		ioctl(t->fb_fd, MSMFB_OVERLAY_VSYNC_CTRL, &vsync_off);
		t->dark = true;
		t->dark_since_ns = os_monotonic_get_ns();
	} else if (!(on && was_dark)) {
		// Off with HSYNC_SUSPEND: mdss powers the panels off as for POWERDOWN, but the fan driver
		// (drivers/platform/oculus/vs1-board.c) only stops the fan on POWERDOWN or VSYNC_SUSPEND,
		// so it keeps cooling the SoC, which may still be busy, while the headset is off the head.
		if (ioctl(t->fb_fd, FBIOBLANK, on ? FB_BLANK_UNBLANK : FB_BLANK_HSYNC_SUSPEND) < 0) {
			U_LOG_E("mdp: FBIOBLANK %s: %s", on ? "unblank" : "powerdown", strerror(errno));
		}
		t->dark = false;
	}
	if (on) {
		t->dark = false;
		unlink(MDP_PANELS_OFF);
		unsigned int vsync_on = 1;
		ioctl(t->fb_fd, MSMFB_OVERLAY_VSYNC_CTRL, &vsync_on);
		set_brightness(t);
		boost_display_kthread();
	}
	t->unblanked = on;
	U_LOG_W("mdp: panels %s", on ? (was_dark ? "on (were dark)" : "on") : t->dark ? "dark" : "off");
}

//! The panels went dark MDP_DARK_HOLD_NS ago, or the headset sleeps: powered down. Call with vsync_thread's mutex held.
static void
panels_power_down_locked(struct mdp_target *t)
{
	if (ioctl(t->fb_fd, FBIOBLANK, FB_BLANK_HSYNC_SUSPEND) < 0) {
		U_LOG_E("mdp: FBIOBLANK powerdown: %s", strerror(errno));
	}
	U_LOG_W("mdp: panels off (dark for %.0f s)", (double)(os_monotonic_get_ns() - t->dark_since_ns) / 1e9);
	t->dark = false;
}

static void
update_worn_locked(struct mdp_target *t);

/*!
 * Read the pending powerstate messages and track whether the headset is worn.
 * Call with vsync_thread's mutex held.
 */
static void
read_prox_locked(struct mdp_target *t)
{
	uint8_t buf[256];
	ssize_t n;
	while ((n = read(t->prox_fd, buf, sizeof(buf))) > 0) {
		for (ssize_t off = 0; off + (ssize_t)sizeof(struct syncboss_driver_message) <= n;) {
			struct syncboss_driver_message m;
			memcpy(&m, buf + off, sizeof(m));
			off += m.header_length ? m.header_length : sizeof(m);
			if (m.type != SYNCBOSS_DRIVER_MESSAGE_POWERSTATE_MSG ||
			    (m.data != SYNCBOSS_PROX_EVENT_PROX_ON && m.data != SYNCBOSS_PROX_EVENT_PROX_OFF)) {
				continue;
			}
			bool covered = m.data == SYNCBOSS_PROX_EVENT_PROX_ON;
			if (covered && !t->prox_covered && t->prox_worn) {
				U_LOG_W("mdp: proximity uncovered for %.0f ms while worn: ignored",
				        (double)(os_monotonic_get_ns() - t->prox_off_ns) / 1e6);
			}
			if (!covered && t->prox_covered) {
				t->prox_off_ns = os_monotonic_get_ns();
			}
			t->prox_covered = covered;
			if (covered && !t->prox_worn) { // put on: at once
				U_LOG_W("mdp: headset worn");
				t->prox_worn = true;
				unlink(MDP_UNWORN);
			}
		}
	}
	update_worn_locked(t);
}

/*!
 * worn = proximity covered and not in standby; panels off when it turns false.
 * Call with vsync_thread's mutex held.
 */
static void
update_worn_locked(struct mdp_target *t)
{
	bool standby = __atomic_load_n(&mdp_files.standby, __ATOMIC_RELAXED) != 0;
	if (standby != t->standby) {
		U_LOG_W("mdp: standby %s", standby ? "on" : "off");
		t->standby = standby;
	}
	// Taken off: only once the sensor has stayed uncovered MDP_PROX_OFF_HOLD_NS (2026-12-04). Worn, it reported the
	// headset removed for 0.3 s at a time, and each time the panels went off: a black flash, then a few frames shown
	// late as they came back (Monado's late commits). Put on: at once (read_prox_locked).
	if (t->prox_worn && !t->prox_covered && os_monotonic_get_ns() - t->prox_off_ns >= MDP_PROX_OFF_HOLD_NS) {
		U_LOG_W("mdp: headset removed");
		t->prox_worn = false;
		int flag = open(MDP_UNWORN, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (flag >= 0) {
			close(flag);
		}
	}
	bool was_worn = t->worn;
	t->worn = t->prox_worn && !standby;
	if (t->worn && !was_worn) {
		t->worn_ns = os_monotonic_get_ns();
		// vrcompositor's layer goes back to every frame as soon as MDP_PANELS_OFF is gone (it looks every 50 ms): its
		// first fresh frame is the first the panels show (direct_tick, MDP_PUTON_WAIT_NS). Only with the layer's direct
		// connection (Monado commits its frames; an external scanout must not commit to panels powered down).
		if (!t->unblanked && t->direct.client_fd >= 0) {
			unlink(MDP_PANELS_OFF);
		}
	}
	// While the boot animation holds the panels (SteamVR has not shown anything yet), q1splash powers them down
	// and up itself, so the Steam logo comes back when the headset is put on again: taken over here, they would
	// light up black until SteamVR's first frame (2026-11-11).
	if (splash_held_locked(t)) {
		if (!t->worn) {
			int fd = open(MDP_SPLASH_OFF, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
			if (fd >= 0) {
				close(fd);
			}
		} else {
			unlink(MDP_SPLASH_OFF);
		}
		return;
	}
	if (!t->worn) {
		take_splash_locked(t, true);
		set_panels_locked(t, false);
	}
}

/*
 *
 * Frames from vrcompositor's layer (see struct mdp_direct).
 *
 */

//! Call with D->lock held.
static void
direct_send(struct mdp_direct *D, const struct q1d_msg *m)
{
	if (D->client_fd >= 0) {
		(void)send(D->client_fd, m, sizeof(*m), MSG_NOSIGNAL | MSG_DONTWAIT);
	}
}

//! Call with D->lock held.
static void
direct_displayed(struct mdp_direct *D, uint64_t frame)
{
	if (frame == 0) {
		return;
	}
	struct q1d_msg m = {.type = Q1D_DISPLAYED, .frame = frame, .time_ns = os_monotonic_get_ns()};
	direct_send(D, &m);
}

//! Call with D->lock held: images the layer gave us that nothing shows or will show any more.
static void
direct_release_unused(struct mdp_direct *D)
{
	for (uint32_t i = 0; i < D->count; i++) {
		if (!D->held[i] || (int)i == D->latest || (int)i == D->pend) {
			continue;
		}
		bool used = false;
		for (int c = 0; c < DIRECT_COMMITS; c++) {
			used |= D->commits[c].release_fence >= 0 && D->commits[c].image == (int)i;
		}
		if (!used) {
			D->held[i] = false;
			struct q1d_msg m = {.type = Q1D_RELEASE, .index = i};
			direct_send(D, &m);
		}
	}
}

//! Call with D->lock held. The panels no longer show (or are about to stop showing) what these commits did.
static void
direct_flush_commits(struct mdp_direct *D)
{
	for (int c = 0; c < DIRECT_COMMITS; c++) {
		if (D->commits[c].retire_fence >= 0) {
			direct_displayed(D, D->commits[c].frame);
		}
		close_fd(&D->commits[c].release_fence);
		close_fd(&D->commits[c].retire_fence);
		D->commits[c].image = -1;
		D->commits[c].out = -1;
		D->commits[c].frame = 0;
	}
}

static void
warp_free(struct mdp_target *t);
static void
warp_free_buf_vk(struct vk_bundle *vk, struct direct_buf *b);

static void
spect_stop(struct mdp_target *t);

//! Call with D->lock held.
static void
direct_reset(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	direct_flush_commits(D);
	warp_free(t);
	for (uint32_t i = 0; i < Q1D_MAX_IMAGES; i++) {
		for (int h = 0; h < 2; h++) {
			if (D->buf[i][h].ahb != NULL) {
				AHardwareBuffer_release(D->buf[i][h].ahb);
			}
			D->buf[i][h] = (struct direct_buf){0};
		}
		D->held[i] = false;
	}
	for (int k = 0; k < Q1D_HUD_SETS; k++) {
		for (int h = 0; h < 2; h++) {
			if (D->hud[k][h].ahb != NULL) {
				AHardwareBuffer_release(D->hud[k][h].ahb);
			}
			D->hud[k][h] = (struct direct_buf){0};
		}
	}
	for (int k = 0; k < Q1D_STREAM_BUFS; k++) {
		if (D->stream[k].ahb != NULL) {
			AHardwareBuffer_release(D->stream[k].ahb);
		}
		D->stream[k] = (struct direct_buf){0};
	}
	D->latest_frame.stream.buf = -1;
	D->pend_frame.stream.buf = -1;
	D->count = 0;
	D->latest = -1;
	D->pend = -1;
	D->fresh = false;
	D->o_valid = false;
}

static void
direct_disconnect(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	pthread_mutex_lock(&D->lock);
	close_fd(&D->client_fd);
	direct_reset(t);
	D->left_ns = os_monotonic_get_ns();
	pthread_mutex_unlock(&D->lock);
	U_LOG_W("mdp: the layer of vrcompositor disconnected");
}

//! Receiver thread: accepts the layer, imports its buffers, queues its frames.
static void *
direct_thread_func(void *ptr)
{
	struct mdp_target *t = ptr;
	struct mdp_direct *D = &t->direct;
	pthread_setname_np(pthread_self(), "Quest1 direct");
	struct sched_param sp = {.sched_priority = MDP_DIRECT_RT_PRIO};
	int se = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
	U_LOG_W("mdp: frame receiver thread: SCHED_FIFO %d %s", MDP_DIRECT_RT_PRIO, se ? strerror(se) : "ok");
	while (D->running) {
		struct pollfd p[2] = {{D->listen_fd, POLLIN, 0}, {D->client_fd, POLLIN, 0}};
		if (poll(p, 2, 200) <= 0) {
			continue;
		}
		if (p[0].revents & POLLIN) {
			int fd = accept4(D->listen_fd, NULL, NULL, SOCK_CLOEXEC);
			if (fd >= 0) {
				if (D->client_fd >= 0) {
					direct_disconnect(t);
				}
				pthread_mutex_lock(&D->lock);
				D->client_fd = fd;
				pthread_mutex_unlock(&D->lock);
				U_LOG_W("mdp: the layer of vrcompositor connected");
			}
			continue;
		}
		if (D->client_fd < 0 || p[1].revents == 0) {
			continue;
		}
		struct q1d_msg m;
		ssize_t n = recv(D->client_fd, &m, sizeof(m), 0);
		if (n != (ssize_t)sizeof(m)) {
			direct_disconnect(t);
			continue;
		}
		if (m.type == Q1D_BUFFER && (m.half == 2 || m.half == 3) && m.index < Q1D_HUD_SETS) {
			// the head-locked overlays' buffers, after the frames' ones (same size)
			AHardwareBuffer *ahb = NULL;
			if (D->recv_handle(D->client_fd, &ahb) != 0 || ahb == NULL) {
				U_LOG_E("mdp: cannot receive a buffer from the layer");
				direct_disconnect(t);
				continue;
			}
			const mdp_native_handle *nh = t->get_native_handle(ahb);
			pthread_mutex_lock(&D->lock);
			struct direct_buf *b = &D->hud[m.index][m.half - 2];
			if (b->ahb != NULL) { // (only after a reconnect, which freed its import)
				AHardwareBuffer_release(b->ahb);
			}
			*b = (struct direct_buf){.ahb = ahb, .fd = nh->data[0], .stride_px = m.stride_px, .ubwc = m.ubwc, .hud = true};
			pthread_mutex_unlock(&D->lock);
			U_LOG_W("mdp: head-locked overlays' buffer %u/%u from the layer", m.index, m.half - 2);
		} else if (m.type == Q1D_BUFFER && m.half == Q1D_STREAM_HALF && m.index < Q1D_STREAM_BUFS) {
			// a buffer for Steam Link VR's pictures (made by the layer as a stream starts, or again at another size);
			// width 0: none any more (the layer freed it: nothing composited for a while), no handle follows
			AHardwareBuffer *ahb = NULL;
			if (m.width == 0) {
				pthread_mutex_lock(&D->lock);
				struct direct_buf *b = &D->stream[m.index];
				if (t->has_init_vulkan) {
					warp_free_buf_vk(&t->base.c->base.vk, b);
				}
				if (b->ahb != NULL) {
					AHardwareBuffer_release(b->ahb);
				}
				*b = (struct direct_buf){0};
				pthread_mutex_unlock(&D->lock);
				U_LOG_W("mdp: stream buffer %u released by the layer", m.index);
				continue;
			}
			if (D->recv_handle(D->client_fd, &ahb) != 0 || ahb == NULL) {
				U_LOG_E("mdp: cannot receive a buffer from the layer");
				direct_disconnect(t);
				continue;
			}
			const mdp_native_handle *nh = t->get_native_handle(ahb);
			pthread_mutex_lock(&D->lock); // (the warp holds it while the GPU reads: its import can go)
			struct direct_buf *b = &D->stream[m.index];
			if (t->has_init_vulkan) {
				warp_free_buf_vk(&t->base.c->base.vk, b);
			}
			if (b->ahb != NULL) {
				AHardwareBuffer_release(b->ahb);
			}
			*b = (struct direct_buf){.ahb = ahb, .fd = nh->data[0], .stride_px = m.stride_px, .ubwc = m.ubwc,
			                         .w = m.width, .h = m.height};
			pthread_mutex_unlock(&D->lock);
			U_LOG_W("mdp: stream buffer %u (%ux%u) from the layer", m.index, m.width, m.height);
		} else if (m.type == Q1D_BUFFER && m.index < Q1D_MAX_IMAGES && m.half < 2) {
			AHardwareBuffer *ahb = NULL;
			if (D->recv_handle(D->client_fd, &ahb) != 0 || ahb == NULL) {
				U_LOG_E("mdp: cannot receive a buffer from the layer");
				direct_disconnect(t);
				continue;
			}
			const mdp_native_handle *nh = t->get_native_handle(ahb);
			pthread_mutex_lock(&D->lock);
			struct direct_buf *b = &D->buf[m.index][m.half];
			if (b->ahb != NULL) {
				AHardwareBuffer_release(b->ahb);
			}
			b->ahb = ahb;
			b->fd = nh->data[0]; // gralloc private_handle_t: fd, fd_metadata, magic, flags, ...
			b->stride_px = m.stride_px;
			b->ubwc = m.ubwc;
			D->count = m.count < Q1D_MAX_IMAGES ? m.count : Q1D_MAX_IMAGES;
			D->in_w = m.width ? m.width : MDP_HALF;
			D->in_h = m.height;
			D->height = D->in_w == MDP_HALF ? m.height : MDP_H; // the warp's output: the panels
			D->bgra = m.bgra;
			pthread_mutex_unlock(&D->lock);
		} else if (m.type == Q1D_FRAME && m.index < D->count) {
			pthread_mutex_lock(&D->lock);
			D->held[m.index] = true;
			D->stats.received++;
			if (D->fresh && D->latest >= 0) {
				// not on the panels yet: shown at the next tick, before this one (see pend)
				if (D->pend >= 0 && D->last_tick_ns > 0) {
					D->stats.superseded++; // three in one period: the oldest is skipped (not counted panels off)
				}
				D->pend = D->latest;
				D->pend_frame = D->latest_frame;
			}
			if (D->last_tick_ns > 0) {
				int64_t ph = os_monotonic_get_ns() - D->last_tick_ns;
				int b = ph < 0 ? 0 : (int)(ph / (2 * (int64_t)U_TIME_1MS_IN_NS));
				D->stats.phase[b < 7 ? b : 6]++;
			}
			D->latest = (int)m.index;
			D->latest_frame.frame = m.frame;
			D->latest_frame.time_ns = m.time_ns;
			D->latest_frame.pose_valid = m.pose_valid != 0;
			memcpy(D->latest_frame.q, m.pose, sizeof(m.pose));
			uint32_t hs = m.hud & 0xff;
			D->latest_frame.hud = hs > 0 && hs <= Q1D_HUD_SETS && (m.hud & 0x300) != 0 ? (int)hs - 1 : -1;
			D->latest_frame.hud_halves = (m.hud >> 8) & 3;
			memcpy(D->latest_frame.hud_rect, m.hud_rect, sizeof(m.hud_rect));
			D->latest_frame.stream = m.stream;
			if (m.stream.buf >= Q1D_STREAM_BUFS) {
				D->latest_frame.stream.buf = -1;
			}
			D->stats.composed += m.stream.buf >= 0 && m.stream.buf < Q1D_STREAM_BUFS;
			D->stats.hud += D->latest_frame.hud >= 0;
			D->fresh = true;
			direct_release_unused(D);
			pthread_mutex_unlock(&D->lock);
		}
	}
	return NULL;
}

static void
direct_init(struct mdp_target *t, void *nw)
{
	struct mdp_direct *D = &t->direct;
	D->client_fd = -1;
	D->listen_fd = -1;
	D->latest = -1;
	D->pend = -1;
	D->latest_frame.stream.buf = -1;
	D->pend_frame.stream.buf = -1;
	// priority inheritance: the real-time vsync thread must not wait behind a preempted normal thread
	pthread_mutexattr_t ma;
	pthread_mutexattr_init(&ma);
	pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
	pthread_mutex_init(&D->lock, &ma);
	pthread_mutexattr_destroy(&ma);
	for (int c = 0; c < DIRECT_COMMITS; c++) {
		D->commits[c].release_fence = D->commits[c].retire_fence = -1;
		D->commits[c].image = -1;
		D->commits[c].out = -1;
	}
	*(void **)&D->recv_handle = android_dlsym(nw, "AHardwareBuffer_recvHandleFromUnixSocket");
	if (D->recv_handle == NULL) {
		U_LOG_W("mdp: no AHardwareBuffer_recvHandleFromUnixSocket: no frames from the layer of vrcompositor");
		return;
	}
	D->listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = {AF_UNIX, Q1D_SOCKET};
	unlink(Q1D_SOCKET);
	if (D->listen_fd < 0 || bind(D->listen_fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(D->listen_fd, 1) != 0) {
		U_LOG_W("mdp: cannot listen on %s: %s", Q1D_SOCKET, strerror(errno));
		close_fd(&D->listen_fd);
		return;
	}
	chmod(Q1D_SOCKET, 0777); // vrcompositor runs as another user
	D->running = true;
	D->thread_running = pthread_create(&D->thread, NULL, direct_thread_func, t) == 0;
	U_LOG_W("mdp: listening for the frames of vrcompositor on %s", Q1D_SOCKET);
}

static void
direct_destroy(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	D->running = false;
	if (D->thread_running) {
		pthread_join(D->thread, NULL);
	}
	pthread_mutex_lock(&D->lock);
	close_fd(&D->client_fd);
	direct_reset(t);
	pthread_mutex_unlock(&D->lock);
	if (D->listen_fd >= 0) {
		close_fd(&D->listen_fd);
		unlink(Q1D_SOCKET);
	}
}

/*
 * Tracking lost. When Meta's tracking stops (trackingservice frozen or gone), drivers/quest1 holds the head pose
 * still and no longer marks it tracked (meta_thread: no new head sample for Q1_META_STALE_MS). Before, libossdk kept
 * predicting its last sample to the time asked, with its velocity, and the view spun round and round (user,
 * 2026-11-20). The panels show a plain dark blue then, as Meta's system does, instead of a world that cannot follow
 * the head: the display controller fills both pipes with a colour (no buffer, no GPU work). Steam's dark blue, as the
 * spectator view shows while the headset is off (q1apps SPECT_IDLE_RGB; 0x0a1a40 until 2026-11-30: "not the same blue") */
#define MDP_LOST_COLOR 0xff1b2838u // ARGB

static bool
head_lost(struct mdp_target *t)
{
	struct xrt_device *xdev = t->base.c->xdev;
	struct xrt_space_relation rel = XRT_SPACE_RELATION_ZERO;
	return xdev != NULL &&
	       xrt_device_get_tracked_pose(xdev, XRT_INPUT_GENERIC_HEAD_POSE, os_monotonic_get_ns(), &rel) == XRT_SUCCESS &&
	       !(rel.relation_flags & XRT_SPACE_RELATION_ORIENTATION_TRACKED_BIT);
}

//! The layers of a commit, turned into a plain colour (MDP_LOST_COLOR, black) over the same rectangles of the panels.
static void
layers_fill(struct mdp_input_layer *layers, int n, uint32_t argb)
{
	for (int h = 0; h < n; h++) {
		struct mdp_input_layer *l = &layers[h];
		l->flags = MDP_LAYER_SOLID_FILL;
		l->bg_color = argb;
		l->src_rect = (struct mdp_rect){0, 0, l->dst_rect.w, l->dst_rect.h}; // (no scaling on a solid fill)
		l->buffer.width = l->dst_rect.w;
		l->buffer.height = l->dst_rect.h;
		l->buffer.format = MDP_RGBA_8888;
		l->buffer.planes[0].fd = -1;
		l->buffer.planes[0].stride = 0;
		l->buffer.plane_count = 0;
	}
}

//! Black on both panels (a plain fill, no buffer), for the panels kept powered while not worn (MDP_DARK_HOLD_NS).
//! Call with vsync_thread's mutex held (serialized with the frames' commits and the panels' power changes).
static bool
commit_black_locked(struct mdp_target *t)
{
	struct mdp_input_layer layers[2];
	memset(layers, 0, sizeof(layers));
	const uint32_t pipes[2] = {64, 128}; // DMA0, DMA1: one per panel, as the frames
	for (int h = 0; h < 2; h++) {
		layers[h].pipe_ndx = pipes[h];
		layers[h].alpha = 0xff;
		layers[h].blend_op = BLEND_OP_OPAQUE;
		layers[h].color_space = MDP_CSC_ITU_R_709;
		layers[h].dst_rect = (struct mdp_rect){h * MDP_HALF, 0, MDP_HALF, MDP_H};
		layers[h].buffer.fence = -1;
	}
	layers_fill(layers, 2, 0xff000000u);
	struct mdp_layer_commit c;
	memset(&c, 0, sizeof(c));
	c.version = MDP_COMMIT_VERSION_1_0;
	c.commit_v1.input_layers = layers;
	c.commit_v1.input_layer_cnt = 2;
	c.commit_v1.release_fence = -1;
	c.commit_v1.retire_fence = -1;
	if (ioctl(t->fb_fd, MSMFB_ATOMIC_COMMIT, &c) != 0) {
		U_LOG_W("mdp: black commit: %s (layer errors %d %d): panels powered down instead", strerror(errno),
		        layers[0].error_code, layers[1].error_code);
		return false;
	}
	close_fd(&c.commit_v1.release_fence);
	close_fd(&c.commit_v1.retire_fence);
	return true;
}

//! Call with D->lock held: show the two half buffers b (image `idx` of the layer, or output set `out`) on the
//! panels, true when committed. `frame`: the layer's frame to report as displayed, 0 none.
static bool
direct_commit(struct mdp_target *t, const struct direct_buf *b2, int idx, int out, uint64_t frame)
{
	struct mdp_direct *D = &t->direct;
	if (b2[0].ahb == NULL || b2[1].ahb == NULL) {
		return false;
	}
	struct mdp_input_layer layers[2];
	memset(layers, 0, sizeof(layers));
	const uint32_t pipes[2] = {64, 128}; // DMA0, DMA1: one per panel
	for (int h = 0; h < 2; h++) {
		const struct direct_buf *b = &b2[h];
		struct mdp_input_layer *l = &layers[h];
		l->pipe_ndx = pipes[h];
		l->alpha = 0xff;
		l->blend_op = BLEND_OP_OPAQUE;
		l->color_space = MDP_CSC_ITU_R_709;
		l->src_rect = (struct mdp_rect){0, 0, MDP_HALF, D->height};
		l->dst_rect = (struct mdp_rect){h * MDP_HALF, 0, MDP_HALF, D->height};
		l->buffer.width = b->stride_px;
		l->buffer.height = D->height;
		l->buffer.format = b->ubwc ? MDP_RGBA_8888_UBWC : (D->bgra ? MDP_BGRA_8888 : MDP_RGBA_8888);
		l->buffer.planes[0].fd = b->fd;
		l->buffer.planes[0].stride = b->stride_px * 4;
		l->buffer.plane_count = 1;
		l->buffer.fence = -1;
	}
	if (D->lost_now) {
		layers_fill(layers, 2, MDP_LOST_COLOR);
	}
	struct mdp_layer_commit c;
	memset(&c, 0, sizeof(c));
	c.version = MDP_COMMIT_VERSION_1_0;
	c.commit_v1.input_layers = layers;
	c.commit_v1.input_layer_cnt = 2;
	c.commit_v1.release_fence = -1;
	c.commit_v1.retire_fence = -1;

	// serialized with the panel power changes (they hold the vsync thread's mutex)
	os_thread_helper_lock(&t->vsync_thread);
	int64_t t0 = os_monotonic_get_ns();
	bool ok = t->unblanked && t->worn && ioctl(t->fb_fd, MSMFB_ATOMIC_COMMIT, &c) == 0;
	int err = errno;
	D->commit_ioctl_ns = os_monotonic_get_ns() - t0;
	bool unblanked = t->unblanked;
	os_thread_helper_unlock(&t->vsync_thread);
	if (!ok) {
		static unsigned errors;
		if (unblanked && errors++ < 5) {
			U_LOG_E("mdp: MSMFB_ATOMIC_COMMIT: %s (layer errors %d %d)", strerror(err), layers[0].error_code,
			        layers[1].error_code);
		}
		return false;
	}
	// a free slot, else the oldest commit's fences are long due: drop them
	int slot = -1;
	for (int k = 0; k < DIRECT_COMMITS && slot < 0; k++) {
		if (D->commits[k].release_fence < 0 && D->commits[k].retire_fence < 0) {
			slot = k;
		}
	}
	if (slot < 0) {
		slot = 0;
		for (int j = 1; j < DIRECT_COMMITS; j++) {
			if (D->commits[j].serial < D->commits[slot].serial) {
				slot = j;
			}
		}
		direct_displayed(D, D->commits[slot].frame);
		close_fd(&D->commits[slot].release_fence);
		close_fd(&D->commits[slot].retire_fence);
	}
	D->commits[slot].release_fence = c.commit_v1.release_fence;
	D->commits[slot].retire_fence = c.commit_v1.retire_fence;
	D->commits[slot].image = idx;
	D->commits[slot].out = out;
	D->commits[slot].frame = frame;
	D->commits[slot].serial = ++D->serial;
	return true;
}

/*
 *
 * Re-projection: the latest frame of the layer, warped to the head pose of the display time.
 *
 * Per eye a grid over the output panel: each vertex's panel point goes through the lens model to a
 * direction in the head frame of the display time, is rotated into the head frame the frame was
 * rendered in (q_delta = conj(q_render) * q_display), and back through the inverse lens model to a
 * point of the frame the layer's buffer holds (already lens-corrected by vrcompositor). The fragment
 * shader takes one bilinear sample. The lens model is the one of drivers/quest1/quest1_hmd.c
 * (hmd_compute_distortion, green channel), in the orientation Monado renders in: the panels show
 * the framebuffer turned by 180 degrees, and the left eye (view 0) is the framebuffer's right half.
 *
 */

#define Q1_PANEL_W_M 0.0594f
#define Q1_PANEL_H_M 0.0660f
#define Q1_METERS_PER_TAN_ANGLE 0.0389f
#define Q1_LENS_TO_SCREEN_X 0.002986f
// Meta's value: the lens centre 2.72 mm above the panel centre. It was mirrored here once, after driver_quest1's
// QUEST1_DIRECT_FLIP bit 16; but the driver's tangents run downwards, so its bit 16 is Meta's geometry. The mirrored
// lens centre (132 px off) made every re-projection shear (2026-11-03, measured against the driver's output).
#define Q1_LENS_TO_SCREEN_Y -0.00272f

static const float q1_k[11] = {1.0f,    1.0374f, 1.0810f, 1.1330f, 1.1970f, 1.2754f,
                               1.3771f, 1.5133f, 1.7018f, 1.9732f, 2.3000f};

//! Scale from screen radius^2 to tan-angle (Meta's CatmullRom10, as quest1_hmd.c).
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
	if (now - D->knobs.read_ns < 500 * U_TIME_1MS_IN_NS) {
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
	D->knobs.off = !MDP_WARP_DEFAULT_ON;
	D->knobs.yaw_deg = 0;
	// every fresh frame is warped: shown raw when within 0.2 deg (to save the warp's GPU time), the image jumped
	// between warped and unwarped frames as the head moved a little (user, 2026-11-08: "micro-tremors at each heartbeat";
	// gone with thr=0, A/B worn). Meta's timewarp never shows a frame unwarped either.
	D->knobs.thr_deg = 0.0f;
	D->knobs.scan_ms = MDP_SCAN_MS;
	D->knobs.delay_ms = 0;
	D->knobs.lead_ms = MDP_TICK_LEAD_DEFAULT_MS;
	D->knobs.display_delay_ms = MDP_DISPLAY_DELAY_DEFAULT_MS;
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

//! The mesh of one half buffer (h) of the output: WARP_VTX_FLOATS per vertex, x y (NDC) then u v (texture
//! coordinates) for red, green and blue.
//! D->lens: each vertex's view direction per channel through the lens model, turned by `delta`, projected into
//! the undistorted eye image (its tangent extent). Else the layer's image is already lens-corrected: the
//! direction goes back through the inverse lens model (green only, the same coordinates for the 3 channels).
//! mask (WARP_NV entries): each vertex's warp_vertex_mask.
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
		for (int i = 0; i <= WARP_GRID; i++) {
			float fx = (float)i / WARP_GRID, fy = (float)j / WARP_GRID;
			const int n = j * (WARP_GRID + 1) + i;
			float *vtx = out + WARP_VTX_FLOATS * n;
			vtx[0] = 2.0f * fx - 1.0f;
			vtx[1] = 2.0f * fy - 1.0f;
			const float *dv = dirs[h][n];
			const float a[3] = {m00 * dv[0] + m01 * dv[1], m10 * dv[0] + m11 * dv[1], m20 * dv[0] + m21 * dv[1]};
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
				vtx[2 + 2 * k] = tu_out;
				vtx[3 + 2 * k] = tv_out;
			}
			if (!D->lens) {
				vtx[2] = vtx[6] = vtx[4];
				vtx[3] = vtx[7] = vtx[5];
			}
			mask[n] = warp_vertex_mask(vtx);
		}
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

static void
warp_free_buf_vk(struct vk_bundle *vk, struct direct_buf *b)
{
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
	// sources can also be blitted from (the spectator's copy), if the buffer allows it
	b->transfer_src = warp_import_usage(t, b, false, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
	return b->transfer_src || warp_import_usage(t, b, false, VK_IMAGE_USAGE_SAMPLED_BIT);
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
		warp_free_buf_vk(vk, b);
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
		warp_free_buf_vk(vk, b);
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
			warp_free_buf_vk(vk, b);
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
			warp_free_buf_vk(vk, b);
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

//! quest1_compose_spv.h's push constants (std430: seven vec4)
struct warp_compose_push
{
	float inside[4], place[4], tile[4];
	float key[4];   //!< transparent up to, opaque from, opacity floor, key colour
	float scale[4]; //!< in linear light; w: 0 linear picture, 1 sRGB, 2 sRGB and no colour work (q1d_stream's trivial)
	float post[4];  //!< after the encoding; w: the floor
	float fsize[4]; //!< the frame's buffer: width, height (an empty frame: where its sampler's border shows)
};

//! Steam Link VR's picture's texture coordinates for half buffer `frame`'s mesh (WARP_VTX_FLOATS per vertex, read from
//! plain memory): each channel's place in the frame's buffer taken through vrcompositor's re-projection of the picture
//! (Q1D_FRAME's stream: the frame's NDC times h, then the picture's view in the stream buffer), as its distortion pass
//! did per vertex of its own mesh. The frame mesh's coordinates already hold the lens, its chromatic aberration and
//! Monado's re-projection, so the picture moves with the frame and is resampled once instead of twice.
static void
warp_build_stream_mesh(const struct q1d_stream_half *sh, const float *frame, float *out)
{
	const float *m = sh->h;
	for (int i = 0; i < (WARP_GRID + 1) * (WARP_GRID + 1); i++) {
		const float *f = frame + WARP_VTX_FLOATS * i;
		float *o = out + WARP_VTX_FLOATS * i;
		o[0] = f[0];
		o[1] = f[1];
		for (int k = 0; k < 3; k++) {
			float u = f[2 + 2 * k], v = f[3 + 2 * k], su = -10.0f, sv = -10.0f; // -10: black (behind the eye)
			if (u > -5.0f) {
				float x = 2.0f * u - 1.0f, y = 1.0f - 2.0f * v;
				float cx = x * m[0] + y * m[3] + m[6], cy = x * m[1] + y * m[4] + m[7], cw = x * m[2] + y * m[5] + m[8];
				if (cw > 1e-6f) {
					float fx = 0.5f + 0.5f * cx / cw, fy = 0.5f - 0.5f * cy / cw;
					su = sh->uv[0] + (sh->uv[2] - sh->uv[0]) * fx;
					sv = sh->uv[1] + (sh->uv[3] - sh->uv[1]) * fy;
				}
			}
			o[2 + 2 * k] = su;
			o[3 + 2 * k] = sv;
		}
	}
}

#define WARP_NV ((WARP_GRID + 1) * (WARP_GRID + 1))

//! Whether a cell whose corners' masks (warp_vertex_mask) AND to a shows nothing: for every channel, its four corners
//! beyond one same edge (a convex cell then lies wholly outside).
static inline bool
warp_cell_outside(uint16_t a)
{
	return (a & 0xf) && (a & 0xf0) && (a & 0xf00);
}

//! The cells of a half's mesh that show anything, as indices into out (returns how many): the others read only the
//! frame's border (opaque black: the corners of the panel that lie beyond the eye's render, ~16 % of its pixels with
//! the Quest 1's lens) and stay as the pass clears them, black. The picture composited under the frame shows only
//! where the frame's buffer does; the head-locked overlays (hud: their mesh's masks) keep the cells they reach. Not in
//! the mode without the lens (its places are the panel's).
static uint32_t
warp_cull(const struct mdp_direct *D, const uint16_t *frame, const uint16_t *hud, uint16_t *out)
{
	uint32_t n = 0;
	for (int j = 0; j < WARP_GRID; j++) {
		for (int i = 0; i < WARP_GRID; i++) {
			uint16_t a = (uint16_t)(j * (WARP_GRID + 1) + i), b = a + 1, c = a + WARP_GRID + 1, d = c + 1;
			if (D->lens && warp_cell_outside(frame[a] & frame[b] & frame[c] & frame[d]) &&
			    (hud == NULL || warp_cell_outside(hud[a] & hud[b] & hud[c] & hud[d]))) {
				continue;
			}
			uint16_t *q = out + n;
			q[0] = a, q[1] = b, q[2] = c, q[3] = b, q[4] = d, q[5] = c;
			n += 6;
		}
	}
	return n;
}

//! Per vertex, for warp_split_inner: bit 0 when every channel's place is inside the picture's view and, in an empty
//! frame, 3 texels inside the frame's buffer (frame: warp_vertex_mask; NULL: a frame with something drawn, whose
//! buffer is read anyway); bits 1-4 when all three lie left of, right of, above, below the inset.
static void
warp_inner_masks(const float *pic, const struct q1d_stream_half *sh, const uint16_t *frame, uint8_t *mask)
{
	for (int i = 0; i < WARP_NV; i++) {
		const float *v = pic + WARP_VTX_FLOATS * i + 2;
		uint8_t m = frame == NULL || ((frame[i] >> 12) & 1) ? 0x1f : 0x1e;
		for (int k = 0; k < 3; k++) {
			const float u = v[2 * k], w = v[2 * k + 1];
			if (fabsf(u - sh->inside[0]) >= sh->inside[2] || fabsf(w - sh->inside[1]) >= sh->inside[3]) {
				m &= (uint8_t)~1u;
			}
			m &= (uint8_t)(1u | (u <= sh->place[0]) << 1 | (u >= sh->place[2]) << 2 | (w <= sh->place[1]) << 3 |
			               (w >= sh->place[3]) << 4);
		}
		mask[i] = m;
	}
}

//! An empty frame's cells (idx, n indices from warp_cull) put in two runs: first those that need nothing but the
//! picture's three taps (drawn with the shader's INNER variant, no per-pixel test), then the others (the frame's edge,
//! the picture's view's, the inset). A cell is convex and its texture coordinates are interpolated linearly, so its
//! corners decide (masks: warp_inner_masks). Returns how many indices the first run has. Tested per pixel, the border,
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

//! Call with D->lock held, from warp_init (lens mode): the pipelines that put Steam Link VR's picture under the frame
//! (quest1_compose_spv.h), made like the warp's (`base`). Without them the layer's frames are shown as they come.
static void
warp_compose_init(struct mdp_target *t, const VkGraphicsPipelineCreateInfo *base)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;
	VkDescriptorSetLayoutBinding b[3] = {
	    {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	    {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
	};
	VkDescriptorSetLayoutCreateInfo dslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	                                         .bindingCount = 3, .pBindings = b};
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
	VkShaderModuleCreateInfo vsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_compose_vert_spv), .pCode = q1_compose_vert_spv};
	VkShaderModuleCreateInfo fsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_compose_frag_spv), .pCode = q1_compose_frag_spv};
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	if (vk->vkCreateDescriptorSetLayout(vk->device, &dslci, NULL, &V->comp_dsl) != VK_SUCCESS ||
	    vk->vkCreateSampler(vk->device, &sci, NULL, &V->comp_sampler) != VK_SUCCESS) {
		U_LOG_E("mdp: warp: no composition of Steam Link VR's picture (descriptors)");
		return;
	}
	VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
	                                   .pSetLayouts = &V->comp_dsl, .pushConstantRangeCount = 1,
	                                   .pPushConstantRanges = &pcr};
	VkDescriptorSetLayout dsls[2] = {V->comp_dsl, V->comp_dsl};
	VkDescriptorSetAllocateInfo dai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
	                                   .descriptorPool = V->dpool, .descriptorSetCount = 2, .pSetLayouts = dsls};
	if (vk->vkCreatePipelineLayout(vk->device, &plci, NULL, &V->comp_pl) != VK_SUCCESS ||
	    vk->vkAllocateDescriptorSets(vk->device, &dai, V->comp_set) != VK_SUCCESS ||
	    vk->vkCreateShaderModule(vk->device, &vsci, NULL, &vs) != VK_SUCCESS ||
	    vk->vkCreateShaderModule(vk->device, &fsci, NULL, &fs) != VK_SUCCESS) {
		if (vs != VK_NULL_HANDLE) {
			vk->vkDestroyShaderModule(vk->device, vs, NULL);
		}
		U_LOG_E("mdp: warp: no composition of Steam Link VR's picture (layout, shaders)");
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
	VkSpecializationMapEntry me[4] = {{0, 0, sizeof(VkBool32)},
	                                  {1, sizeof(VkBool32), sizeof(VkBool32)},
	                                  {2, 2 * sizeof(VkBool32), sizeof(VkBool32)},
	                                  {3, 3 * sizeof(VkBool32), sizeof(VkBool32)}};
	for (int k = 0; k < 8; k++) {
		VkBool32 sv[4] = {(VkBool32)(k / 4), (VkBool32)(k % 4 == 1), (VkBool32)(k % 4 >= 2), (VkBool32)(k % 4 == 3)};
		VkSpecializationInfo si = {4, me, sizeof(sv), sv};
		VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &si},
		};
		VkGraphicsPipelineCreateInfo gpci = *base;
		gpci.pStages = st;
		gpci.pVertexInputState = &vi;
		gpci.layout = V->comp_pl;
		if (vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &V->comp_pipe[k / 4][k % 4]) !=
		    VK_SUCCESS) {
			V->comp_pipe[k / 4][k % 4] = VK_NULL_HANDLE;
		}
	}
	for (int k = 0; k < 2; k++) {
		VkBool32 sv[4] = {VK_FALSE, (VkBool32)k, VK_FALSE, VK_TRUE};
		VkSpecializationInfo si = {4, me, sizeof(sv), sv};
		VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &si},
		};
		VkGraphicsPipelineCreateInfo gpci = *base;
		gpci.pStages = st;
		gpci.pVertexInputState = &vi;
		gpci.layout = V->comp_pl;
		if (vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &V->comp_inner[k]) != VK_SUCCESS) {
			V->comp_inner[k] = VK_NULL_HANDLE;
		}
	}
	vk->vkDestroyShaderModule(vk->device, vs, NULL);
	vk->vkDestroyShaderModule(vk->device, fs, NULL);
	if (V->comp_pipe[0][0] == VK_NULL_HANDLE) {
		U_LOG_E("mdp: warp: no composition of Steam Link VR's picture (pipelines)");
	}
}

static bool
warp_init(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	if (D->vk.ready) {
		return true;
	}
	if (D->vk.failed || !t->has_init_vulkan || D->height == 0) {
		return false;
	}
	D->vk.failed = true;
	struct direct_vk *V = &D->vk;

	VkAttachmentDescription att = {
	    .format = VK_FORMAT_R8G8B8A8_UNORM,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, // black where no cell is drawn (warp_cull)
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
	// stream buffer, and the two of the stream's composition (three images each)
	VkDescriptorPoolSize psz = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	                            2 * (Q1D_MAX_IMAGES + 3 * Q1D_HUD_SETS) + Q1D_STREAM_BUFS + 2 * 3};
	VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
	                                   .maxSets = 2 * (Q1D_MAX_IMAGES + 2 * Q1D_HUD_SETS) + Q1D_STREAM_BUFS + 2,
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
	VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
	                                   .pSetLayouts = &V->dsl};
	VkShaderModuleCreateInfo vsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_warp_vert_spv), .pCode = q1_warp_vert_spv};
	// three samples (one per channel) only when the warp does the lens' chromatic aberration
	warp_lens_setup(t);
	VkShaderModuleCreateInfo fsci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = D->lens ? sizeof(q1_warp_frag_spv) : sizeof(q1_warp_frag1_spv),
	                                 .pCode = D->lens ? q1_warp_frag_spv : q1_warp_frag1_spv};
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	if (vk->vkCreatePipelineLayout(vk->device, &plci, NULL, &V->pl) != VK_SUCCESS ||
	    vk->vkCreateShaderModule(vk->device, &vsci, NULL, &vs) != VK_SUCCESS ||
	    vk->vkCreateShaderModule(vk->device, &fsci, NULL, &fs) != VK_SUCCESS) {
		U_LOG_E("mdp: warp: pipeline layout or shaders failed");
		return false;
	}
	VkPipelineShaderStageCreateInfo stages[2] = {
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", NULL},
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
	VkResult r = vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gpci, NULL, &V->pipe);
	vk->vkDestroyShaderModule(vk->device, fs, NULL);
	if (r == VK_SUCCESS && D->lens) {
		// the head-locked overlays (lens mode only: they come with the eye renders), with the frame, per channel
		VkDescriptorSetLayoutBinding hb[2] = {
		    {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
		    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
		};
		VkDescriptorSetLayoutCreateInfo hdslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		                                          .bindingCount = 2, .pBindings = hb};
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
		if (vk->vkCreateDescriptorSetLayout(vk->device, &hdslci, NULL, &V->hud_dsl) == VK_SUCCESS) {
			VkPipelineLayoutCreateInfo hplci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
			                                    .setLayoutCount = 1, .pSetLayouts = &V->hud_dsl};
			if (vk->vkCreatePipelineLayout(vk->device, &hplci, NULL, &V->hud_pl) == VK_SUCCESS &&
			    vk->vkCreateShaderModule(vk->device, &hvsci, NULL, &hvs) == VK_SUCCESS &&
			    vk->vkCreateShaderModule(vk->device, &hfsci, NULL, &hfs) == VK_SUCCESS) {
				hstages[0].module = hvs;
				hstages[1].module = hfs;
				hgpci.layout = V->hud_pl;
				if (vk->vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &hgpci, NULL, &V->hud_pipe) != VK_SUCCESS) {
					V->hud_pipe = VK_NULL_HANDLE;
				}
			}
		}
		if (hvs != VK_NULL_HANDLE) {
			vk->vkDestroyShaderModule(vk->device, hvs, NULL);
		}
		if (hfs != VK_NULL_HANDLE) {
			vk->vkDestroyShaderModule(vk->device, hfs, NULL);
		}
		if (V->hud_pipe == VK_NULL_HANDLE) {
			U_LOG_E("mdp: warp: no pipeline for the head-locked overlays: they stay in the frame");
		}
		warp_compose_init(t, &gpci);
	}
	vk->vkDestroyShaderModule(vk->device, vs, NULL);
	if (r != VK_SUCCESS) {
		U_LOG_E("mdp: warp: vkCreateGraphicsPipelines: %d", r);
		return false;
	}

	// vertices (host visible): the two halves' meshes, rewritten for every warp, then the two of the head-locked
	// overlays (made once), then the two of Steam Link VR's picture (rewritten for every warp that composites it);
	// indices
	const uint32_t nverts = 6 * (WARP_GRID + 1) * (WARP_GRID + 1);
	V->nidx = WARP_GRID * WARP_GRID * 6;
	VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = nverts * WARP_VTX_FLOATS * sizeof(float),
	                          .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	VkBufferCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 3 * V->nidx * sizeof(uint16_t),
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
			uint16_t *idx = map;
			V->iptr = map;
			for (int j = 0; j < WARP_GRID; j++) {
				for (int i = 0; i < WARP_GRID; i++) {
					uint16_t a = (uint16_t)(j * (WARP_GRID + 1) + i), b = a + 1, c = a + WARP_GRID + 1, d = c + 1;
					uint16_t *q = idx + 6 * (j * WARP_GRID + i);
					q[0] = a, q[1] = b, q[2] = c, q[3] = b, q[4] = d, q[5] = c;
				}
			}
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
	V->failed = false;
	V->ready = true;
	return true;
}

//! Call with D->lock held, GPU idle: free everything of warp_init and the imports.
static void
warp_free(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;
	if (!t->has_init_vulkan) {
		return;
	}
	spect_stop(t);
	for (int i = 0; i < Q1D_MAX_IMAGES; i++) {
		for (int h = 0; h < 2; h++) {
			warp_free_buf_vk(vk, &D->buf[i][h]);
		}
	}
	for (int k = 0; k < Q1D_HUD_SETS; k++) {
		for (int h = 0; h < 2; h++) {
			warp_free_buf_vk(vk, &D->hud[k][h]);
		}
	}
	for (int k = 0; k < Q1D_STREAM_BUFS; k++) {
		warp_free_buf_vk(vk, &D->stream[k]);
	}
	for (int k = 0; k < WARP_OUT_SETS; k++) {
		for (int h = 0; h < 2; h++) {
			struct direct_buf *b = &D->out[k][h];
			warp_free_buf_vk(vk, b);
			if (b->ahb != NULL) {
				AHardwareBuffer_release(b->ahb);
			}
			*b = (struct direct_buf){0};
		}
	}
	if (V->vmem != VK_NULL_HANDLE && V->vptr != NULL) {
		vk->vkUnmapMemory(vk->device, V->vmem);
	}
	if (V->imem != VK_NULL_HANDLE) {
		vk->vkUnmapMemory(vk->device, V->imem);
	}
	if (V->vbuf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, V->vbuf, NULL);
	if (V->ibuf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, V->ibuf, NULL);
	if (V->vmem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, V->vmem, NULL);
	if (V->imem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, V->imem, NULL);
	if (V->qp != VK_NULL_HANDLE) vk->vkDestroyQueryPool(vk->device, V->qp, NULL);
	if (V->fence != VK_NULL_HANDLE) vk->vkDestroyFence(vk->device, V->fence, NULL);
	if (V->cpool != VK_NULL_HANDLE) vk->vkDestroyCommandPool(vk->device, V->cpool, NULL);
	if (V->pipe != VK_NULL_HANDLE) vk->vkDestroyPipeline(vk->device, V->pipe, NULL);
	if (V->hud_pipe != VK_NULL_HANDLE) vk->vkDestroyPipeline(vk->device, V->hud_pipe, NULL);
	if (V->hud_pl != VK_NULL_HANDLE) vk->vkDestroyPipelineLayout(vk->device, V->hud_pl, NULL);
	if (V->hud_dsl != VK_NULL_HANDLE) vk->vkDestroyDescriptorSetLayout(vk->device, V->hud_dsl, NULL);
	if (V->hud_sampler != VK_NULL_HANDLE) vk->vkDestroySampler(vk->device, V->hud_sampler, NULL);
	for (int k = 0; k < 8; k++) {
		if (V->comp_pipe[k / 4][k % 4] != VK_NULL_HANDLE) vk->vkDestroyPipeline(vk->device, V->comp_pipe[k / 4][k % 4], NULL);
	}
	for (int k = 0; k < 2; k++) {
		if (V->comp_inner[k] != VK_NULL_HANDLE) vk->vkDestroyPipeline(vk->device, V->comp_inner[k], NULL);
	}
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

//! The part of the output the head-locked overlays' mesh (`mesh`, no rotation) maps from `rect` of their buffer: the
//! cells whose texture coordinates (any channel) reach into it. Blending them over the whole panel cost ~2 ms of GPU
//! a vsync; SteamVR's HUD covers a small part of it. False when no cell does.
static bool
warp_hud_scissor(const struct mdp_direct *D, const float *mesh, const float *rect, VkRect2D *out)
{
	const float m = 0.01f; // texture coordinates: a margin for the quads' antialiased edges
	const float r0 = rect[0] - m, r1 = rect[1] - m, r2 = rect[2] + m, r3 = rect[3] + m;
	float x0 = 2, y0 = 2, x1 = -2, y1 = -2;
	for (int j = 0; j < WARP_GRID; j++) {
		for (int i = 0; i < WARP_GRID; i++) {
			float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
			for (int c = 0; c < 4; c++) {
				const float *vtx = mesh + WARP_VTX_FLOATS * ((j + (c >> 1)) * (WARP_GRID + 1) + i + (c & 1));
				for (int k = 0; k < 3; k++) {
					u0 = fminf(u0, vtx[2 + 2 * k]);
					u1 = fmaxf(u1, vtx[2 + 2 * k]);
					v0 = fminf(v0, vtx[3 + 2 * k]);
					v1 = fmaxf(v1, vtx[3 + 2 * k]);
				}
			}
			if (u1 < r0 || u0 > r2 || v1 < r1 || v0 > r3) {
				continue;
			}
			const float *a = mesh + WARP_VTX_FLOATS * (j * (WARP_GRID + 1) + i);
			const float *b = mesh + WARP_VTX_FLOATS * ((j + 1) * (WARP_GRID + 1) + i + 1);
			x0 = fminf(x0, fminf(a[0], b[0]));
			x1 = fmaxf(x1, fmaxf(a[0], b[0]));
			y0 = fminf(y0, fminf(a[1], b[1]));
			y1 = fmaxf(y1, fmaxf(a[1], b[1]));
		}
	}
	if (x1 < x0 || y1 < y0) {
		return false;
	}
	int px0 = (int)floorf((x0 + 1) * 0.5f * MDP_HALF), px1 = (int)ceilf((x1 + 1) * 0.5f * MDP_HALF);
	int py0 = (int)floorf((y0 + 1) * 0.5f * D->height), py1 = (int)ceilf((y1 + 1) * 0.5f * D->height);
	px0 = px0 < 0 ? 0 : px0;
	py0 = py0 < 0 ? 0 : py0;
	px1 = px1 > MDP_HALF ? MDP_HALF : px1;
	py1 = py1 > (int)D->height ? (int)D->height : py1;
	if (px1 <= px0 || py1 <= py0) {
		return false;
	}
	*out = (VkRect2D){{px0, py0}, {(uint32_t)(px1 - px0), (uint32_t)(py1 - py0)}};
	return true;
}

//! Call with D->lock held: draw the latest frame warped by `delta` into output set `o`. GPU time in ms.
static bool
warp_render(struct mdp_target *t, int o, const float *delta_top, const float *delta_bot, double *gpu_ms)
{
	struct mdp_direct *D = &t->direct;
	struct vk_bundle *vk = &t->base.c->base.vk;
	struct direct_vk *V = &D->vk;
	struct direct_buf *src = D->buf[D->latest];
	for (int h = 0; h < 2; h++) {
		if (src[h].image == VK_NULL_HANDLE && !warp_import(t, &src[h], false)) {
			U_LOG_E("mdp: warp: cannot import the layer's buffer");
			return false;
		}
	}
	// the frame's head-locked overlays, if the layer drew them apart
	struct direct_buf *hud = D->latest_frame.hud >= 0 && V->hud_pipe != VK_NULL_HANDLE ? D->hud[D->latest_frame.hud] : NULL;
	uint32_t hud_halves = D->latest_frame.hud_halves;
	for (int h = 0; hud != NULL && h < 2; h++) {
		if (!(hud_halves & (1u << h))) {
			continue;
		}
		if (hud[h].ahb == NULL || (hud[h].image == VK_NULL_HANDLE && !warp_import(t, &hud[h], false))) {
			static int logged;
			if (logged++ < 4) {
				U_LOG_E("mdp: warp: no head-locked overlays' buffer %d/%d", D->latest_frame.hud, h);
			}
			hud = NULL;
			break;
		}
		// their set with the frame's buffer of this half (the last pass that read it has finished: warp_render waits)
		if (hud[h].combo == VK_NULL_HANDLE) {
			VkDescriptorSetAllocateInfo dai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
			                                   .descriptorPool = V->dpool, .descriptorSetCount = 1, .pSetLayouts = &V->hud_dsl};
			if (vk->vkAllocateDescriptorSets(vk->device, &dai, &hud[h].combo) != VK_SUCCESS) {
				hud[h].combo = VK_NULL_HANDLE;
				hud = NULL;
				break;
			}
		}
		VkDescriptorImageInfo ii[2] = {{V->sampler, src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		                               {V->hud_sampler, hud[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
		VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = hud[h].combo,
		                          .descriptorCount = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		                          .pImageInfo = ii};
		vk->vkUpdateDescriptorSets(vk->device, 1, &w, 0, NULL);
	}
	// Steam Link VR's picture, put under the frame (Q1D_FRAME's stream): one pass with the warp's, which vrcompositor's
	// distortion pass did before (2026-12-04)
	const struct q1d_stream *st = &D->latest_frame.stream;
	struct direct_buf *pic = NULL;
	if (st->buf >= 0 && st->buf < Q1D_STREAM_BUFS && V->comp_pipe[0][0] != VK_NULL_HANDLE) {
		pic = &D->stream[st->buf];
		if (pic->ahb == NULL || (pic->image == VK_NULL_HANDLE && !warp_import(t, pic, false))) {
			static int logged;
			if (logged++ < 4) {
				U_LOG_E("mdp: warp: no stream buffer %d: the frame alone", st->buf);
			}
			pic = NULL;
		}
	}
	const bool keyed = pic != NULL && st->key >= 1 && st->key <= 6;
	const size_t mesh_floats = WARP_VTX_FLOATS * (WARP_GRID + 1) * (WARP_GRID + 1);
	// the head-locked overlays' mesh does not move: its masks are made with it, not every vsync
	static uint16_t hmask[2][WARP_NV];
	if (hud != NULL && !V->hud_mesh) {
		static const float identity[4] = {0, 0, 0, 1};
		if (V->hud_cpu == NULL) {
			V->hud_cpu = malloc(2 * mesh_floats * sizeof(float));
		}
		if (V->hud_cpu == NULL) {
			hud = NULL;
		} else {
			for (int h = 0; h < 2; h++) {
				warp_build_mesh(D, h, identity, identity, V->hud_cpu + h * mesh_floats, hmask[h]);
			}
			memcpy(V->vptr + 2 * mesh_floats, V->hud_cpu, 2 * mesh_floats * sizeof(float));
			V->hud_mesh = true;
		}
	}
	int64_t tm0 = os_monotonic_get_ns();
	for (int h = 0; h < 2; h++) {
		// built in plain memory, read again for the picture's and for the cells drawn (the vertex buffer is
		// write-combined)
		static float cpu[WARP_VTX_FLOATS * (WARP_GRID + 1) * (WARP_GRID + 1)];
		static uint16_t fmask[WARP_NV];
		warp_build_mesh(D, h, delta_top, delta_bot, cpu, fmask);
		memcpy(V->vptr + h * mesh_floats, cpu, sizeof(cpu));
		static float pcpu[WARP_VTX_FLOATS * (WARP_GRID + 1) * (WARP_GRID + 1)];
		if (pic != NULL) {
			warp_build_stream_mesh(&st->half[h], cpu, pcpu);
			memcpy(V->vptr + (4 + h) * mesh_floats, pcpu, sizeof(pcpu));
		}
		// the cells' list made in plain memory too, then copied (the index buffer's mapping is not cached: read there,
		// the split took 6 ms of CPU a warp, 2026-12-04)
		const bool hud_on = hud != NULL && (hud_halves & (1u << h));
		static uint16_t list[WARP_GRID * WARP_GRID * 6];
		static uint8_t imask[WARP_NV];
		V->ncull[h] = warp_cull(D, fmask, hud_on ? hmask[h] : NULL, list);
		V->ninner[h] = 0;
		if (pic != NULL && !keyed && (st->empty ? V->comp_pipe[0][3] : V->comp_inner[hud_on]) != VK_NULL_HANDLE) {
			const struct q1d_stream_half *sh = &st->half[h];
			warp_inner_masks(pcpu, sh, st->empty ? fmask : NULL, imask);
			V->ninner[h] = warp_split_inner(imask, sh->place[2] > sh->place[0] && sh->place[3] > sh->place[1], list,
			                                V->ncull[h]);
		}
		memcpy(V->iptr + V->nidx * (1 + h), list, V->ncull[h] * sizeof(uint16_t));
	}
	static int inner_logged;
	if (V->ninner[0] > 0 && !inner_logged++) {
		U_LOG_W("mdp: warp: Steam Link VR's picture: %u of %u cells drawn without the per-pixel tests", V->ninner[0] / 6,
		        V->ncull[0] / 6);
	}
	static int cull_logged;
	if (!cull_logged++) {
		U_LOG_W("mdp: warp: %u and %u of %u cells drawn (the others show only the frame's black border)",
		        V->ncull[0] / 6, V->ncull[1] / 6, V->nidx / 6);
	}
	D->tick_mesh_ns = os_monotonic_get_ns() - tm0;
	D->stats.mesh_ms_sum += (double)D->tick_mesh_ns / 1e6;

	vk->vkResetCommandPool(vk->device, V->cpool, 0);
	VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
	                               .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
	VkCommandBuffer cmd = V->cmd;
	vk->vkBeginCommandBuffer(cmd, &bi);
	vk->vkCmdResetQueryPool(cmd, V->qp, 0, 2);
	vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, V->qp, 0);
	for (int h = 0; h < 2; h++) {
		VkImageMemoryBarrier ib = {
		    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		    .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
		    .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
		    .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, // the layer rendered it in another process
		    .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		    .image = src[h].image,
		    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
		};
		vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
		                         NULL, 0, NULL, 1, &ib);
		if (hud != NULL && (hud_halves & (1u << h))) {
			ib.image = hud[h].image;
			vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
			                         0, NULL, 0, NULL, 1, &ib);
		}
		if (pic != NULL && h == 0) {
			ib.image = pic->image;
			vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
			                         0, NULL, 0, NULL, 1, &ib);
		}
		const VkClearValue black = {.color = {.float32 = {0.0f, 0.0f, 0.0f, 1.0f}}};
		VkRenderPassBeginInfo rpbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		                              .renderPass = V->rp,
		                              .framebuffer = D->out[o][h].fb,
		                              .renderArea = {{0, 0}, {MDP_HALF, D->height}},
		                              .clearValueCount = 1,
		                              .pClearValues = &black};
		vk->vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
		VkViewport vp = {0, 0, (float)MDP_HALF, (float)D->height, 0, 1};
		VkRect2D sc = {{0, 0}, {MDP_HALF, D->height}};
		vk->vkCmdSetViewport(cmd, 0, 1, &vp);
		vk->vkCmdSetScissor(cmd, 0, 1, &sc);
		VkDeviceSize off = (VkDeviceSize)h * WARP_VTX_FLOATS * sizeof(float) * (WARP_GRID + 1) * (WARP_GRID + 1);
		// the cells that show anything (warp_cull); the head-locked overlays' pass draws them all, in its scissor
		vk->vkCmdBindIndexBuffer(cmd, V->ibuf, (VkDeviceSize)V->nidx * (1 + h) * sizeof(uint16_t), VK_INDEX_TYPE_UINT16);
		const bool hud_h = hud != NULL && (hud_halves & (1u << h));
		// an empty frame (no eye pass: nothing over the picture): its buffer is not read
		const int cvar = st->empty ? 2 : hud_h ? 1 : 0;
		VkPipeline cpipe = pic != NULL ? V->comp_pipe[keyed][cvar] : VK_NULL_HANDLE;
		if (cpipe != VK_NULL_HANDLE) {
			// the frame (the overlays), the picture under them, the head-locked overlays over them: one pass
			VkDescriptorImageInfo ci[3] = {
			    {V->sampler, src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			    {V->comp_sampler, pic->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			    {V->hud_sampler, hud_h ? hud[h].view : src[h].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
			VkWriteDescriptorSet cw = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = V->comp_set[h],
			                           .descriptorCount = 3, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			                           .pImageInfo = ci};
			vk->vkUpdateDescriptorSets(vk->device, 1, &cw, 0, NULL);
			const struct q1d_stream_half *sh = &st->half[h];
			struct warp_compose_push pc = {
			    .key = {st->key_lo, st->key_hi, st->key_min, (float)st->key},
			    .scale = {st->scale[0], st->scale[1], st->scale[2], !st->srgb ? 0.0f : st->trivial ? 2.0f : 1.0f},
			    .post = {st->post[0], st->post[1], st->post[2], st->floor_},
			    .fsize = {(float)(src[h].w ? src[h].w : D->in_w), (float)(src[h].w ? src[h].h : D->in_h), 0.0f, 0.0f},
			};
			memcpy(pc.inside, sh->inside, sizeof(pc.inside));
			memcpy(pc.place, sh->place, sizeof(pc.place));
			memcpy(pc.tile, sh->tile, sizeof(pc.tile));
			vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cpipe);
			vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->comp_pl, 0, 1, &V->comp_set[h], 0, NULL);
			vk->vkCmdPushConstants(cmd, V->comp_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
			VkDeviceSize coff[3] = {off, (VkDeviceSize)(4 + h) * mesh_floats * sizeof(float),
			                        hud_h ? (VkDeviceSize)(2 + h) * mesh_floats * sizeof(float) : off};
			VkBuffer cbufs[3] = {V->vbuf, V->vbuf, V->vbuf};
			vk->vkCmdBindVertexBuffers(cmd, 0, 3, cbufs, coff);
			if (V->ninner[h] > 0) { // the inner cells first, without the per-pixel tests (warp_split_inner)
				vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
				                      st->empty ? V->comp_pipe[0][3] : V->comp_inner[hud_h]);
				vk->vkCmdDrawIndexed(cmd, V->ninner[h], 1, 0, 0, 0);
				vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, cpipe);
			}
			if (V->ncull[h] > V->ninner[h]) {
				vk->vkCmdDrawIndexed(cmd, V->ncull[h] - V->ninner[h], 1, V->ninner[h], 0, 0);
			}
			vk->vkCmdEndRenderPass(cmd);
			continue;
		}
		vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->pipe);
		vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->pl, 0, 1, &src[h].set, 0, NULL);
		vk->vkCmdBindVertexBuffers(cmd, 0, 1, &V->vbuf, &off);
		vk->vkCmdDrawIndexed(cmd, V->ncull[h], 1, 0, 0, 0);
		VkRect2D hsc;
		if (hud != NULL && (hud_halves & (1u << h)) &&
		    warp_hud_scissor(D, V->hud_cpu + h * mesh_floats, D->latest_frame.hud_rect[h], &hsc)) {
			vk->vkCmdSetScissor(cmd, 0, 1, &hsc);
			vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->hud_pipe);
			vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, V->hud_pl, 0, 1, &hud[h].combo, 0, NULL);
			VkDeviceSize hoff[2] = {off, (VkDeviceSize)(2 + h) * mesh_floats * sizeof(float)};
			VkBuffer hbufs[2] = {V->vbuf, V->vbuf};
			vk->vkCmdBindVertexBuffers(cmd, 0, 2, hbufs, hoff);
			vk->vkCmdBindIndexBuffer(cmd, V->ibuf, 0, VK_INDEX_TYPE_UINT16);
			vk->vkCmdDrawIndexed(cmd, V->nidx, 1, 0, 0, 0);
		}
		vk->vkCmdEndRenderPass(cmd);
	}
	vk->vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, V->qp, 1);
	vk->vkEndCommandBuffer(cmd);

	VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
	int64_t tw0 = os_monotonic_get_ns();
	vk_queue_lock(vk->main_queue);
	VkResult r = vk->vkQueueSubmit(vk->main_queue->queue, 1, &si, V->fence);
	vk_queue_unlock(vk->main_queue);
	if (r != VK_SUCCESS) {
		U_LOG_E("mdp: warp: vkQueueSubmit: %d", r);
		return false;
	}
	r = vk->vkWaitForFences(vk->device, 1, &V->fence, VK_TRUE, 50 * U_TIME_1MS_IN_NS);
	vk->vkResetFences(vk->device, 1, &V->fence);
	D->tick_wait_ns = os_monotonic_get_ns() - tw0;
	D->stats.wait_ms_sum += (double)D->tick_wait_ns / 1e6;
	if (r != VK_SUCCESS) {
		U_LOG_E("mdp: warp: the GPU did not finish in 50 ms (%d)", r);
		return false;
	}
	uint64_t ts[2];
	if (vk->vkGetQueryPoolResults(vk->device, V->qp, 0, 2, sizeof(ts), ts, sizeof(uint64_t),
	                              VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
		*gpu_ms = (double)(ts[1] - ts[0]) * vk->features.timestamp_period * 1e-6;
		D->tick_gpu_ms = *gpu_ms;
	}
	return true;
}

//! debug: `touch /tmp/quest1-snap-monado` writes what the next warped commit shows to /tmp/quest1-snap-monado.ppm
static void
warp_snapshot(struct mdp_direct *D, int o)
{
	if (!__atomic_load_n(&mdp_files.snap, __ATOMIC_RELAXED) || unlink(MDP_SNAP_TRIGGER) != 0) {
		return;
	}
	__atomic_store_n(&mdp_files.snap, 0, __ATOMIC_RELAXED);
	if (D->out[o][0].ubwc || D->out[o][1].ubwc) {
		U_LOG_W("mdp: snapshot of a UBWC buffer not supported");
		return;
	}
	uint32_t w = MDP_W, h = D->height;
	uint8_t *p[2];
	size_t size[2];
	for (int k = 0; k < 2; k++) {
		size[k] = (size_t)D->out[o][k].stride_px * 4 * h;
		p[k] = mmap(NULL, size[k], PROT_READ, MAP_SHARED, D->out[o][k].fd, 0);
	}
	FILE *f = p[0] != MAP_FAILED && p[1] != MAP_FAILED ? fopen("/tmp/quest1-snap-monado.ppm.tmp", "wb") : NULL;
	if (f) {
		fprintf(f, "P6\n%u %u\n255\n", w, h);
		uint8_t *row = malloc(w * 3);
		for (uint32_t y = 0; y < h; y++) {
			for (uint32_t x = 0; x < w; x++) {
				int k = x >= MDP_HALF;
				memcpy(row + x * 3, p[k] + (size_t)y * D->out[o][k].stride_px * 4 + (x - k * MDP_HALF) * 4, 3);
			}
			fwrite(row, 1, w * 3, f);
		}
		free(row);
		fclose(f);
		rename("/tmp/quest1-snap-monado.ppm.tmp", "/tmp/quest1-snap-monado.ppm");
		U_LOG_W("mdp: snapshot written");
	}
	for (int k = 0; k < 2; k++) {
		if (p[k] != MAP_FAILED) {
			munmap(p[k], size[k]);
		}
	}
}

/*
 * Remote Play spectator (docs/streaming.md). Remote Play streams Steam's X display :1 from the headset; on the Steam
 * Frame that screen shows what the headset shows. While SPECT_TRIGGER exists (q1apps makes it during a Remote Play
 * session), the left eye's render, cropped to 16:10 around the view's axis and scaled to SPECT_W x SPECT_H, goes to
 * SPECT_FILE every second vsync (36 a second), as NV12 (BT.709 full range) for q1screencast, which hands it to
 * Steam's PipeWire capture as is. Lens mode only (the layer's buffers are the undistorted eye renders). One compute
 * pass (quest1_spect_spv.h) samples the eye render (crop and bilinear scale, as a blit would) and writes NV12, which
 * a buffer copy moves into cached host memory (the blob allows no cached memory for storage buffers): no
 * intermediate image, no conversion on the CPU, 1.4 MB read back instead of 3.7. It is a
 * submission of its own after the warp's, never waited for on the vsync thread: a later tick sees its fence and hands
 * the buffer to the "Quest1 spectator" thread, which copies it into the file. The file holds two frames after a
 * header that says which one is complete. Nothing of this exists while nobody asks: the objects and the file go 5 s
 * after the last request.
 */
#define SPECT_FILE "/dev/shm/quest1-spectator"
#define SPECT_W 1280
#define SPECT_H 720
// every second vsync at 72 Hz (36 a second): checked once a vsync, 1/30 s took three of them (24 a second)
#define SPECT_PERIOD_NS (U_TIME_1S_IN_NS / 45)
#define SPECT_IDLE_NS (5 * (int64_t)U_TIME_1S_IN_NS)
#define SPECT_MAGIC 0x32535051u // "QPS2" (NV12; "QPS1" was B,G,R,X)
#define SPECT_HEADER 4096
#define SPECT_FRAME_BYTES (SPECT_W * SPECT_H * 3 / 2)

//! SPECT_FILE's header; frame i (NV12: Y rows of `stride` bytes, then the U,V rows) at SPECT_HEADER + i * frame_bytes
struct spect_header
{
	uint32_t magic, width, height, stride, frame_bytes;
	uint32_t index; //!< the complete frame
	uint32_t seq;   //!< bumped (release) after each frame
};

//! quest1_spect_spv.h's push constants: the crop's origin and the size of an output pixel, in source texture
//! coordinates; the output's size; red and blue swapped in what the source's view returns
struct spect_push
{
	float origin[2], scale[2];
	uint32_t w, h, swap_rb;
	uint32_t has_hud; //!< blend the head-locked overlays (binding 2)
	float tan[4];     //!< the eye render's tangents: left, right, up, down
	float rot[3][4];  //!< rows: the warp's rotation, from the head of the display time into the head of the render
};

static void *
spect_thread(void *arg)
{
	struct direct_spect *S = arg;
	struct sched_param sp = {0};
	pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
	pthread_setname_np(pthread_self(), "Quest1 spectator");
	for (;;) {
		pthread_mutex_lock(&S->mtx);
		while (!S->go) {
			pthread_cond_wait(&S->cond, &S->mtx);
		}
		S->go = false;
		pthread_mutex_unlock(&S->mtx);
		struct spect_header *hd = (struct spect_header *)S->shm;
		uint32_t i = hd->seq == 0 ? 0 : hd->index ^ 1;
		int64_t t0 = os_monotonic_get_ns();
		if (S->noncoherent) {
			VkMappedMemoryRange r = {.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
			                         .memory = S->buf_mem,
			                         .size = VK_WHOLE_SIZE};
			S->invalidate(S->device, 1, &r);
		}
		memcpy(S->shm + SPECT_HEADER + (size_t)i * hd->frame_bytes, S->map, hd->frame_bytes);
		static int64_t since, sum;
		static uint32_t n;
		int64_t t1 = os_monotonic_get_ns();
		sum += t1 - t0;
		n++;
		if (t1 - since > 10 * (int64_t)U_TIME_1S_IN_NS) {
			if (since != 0) {
				U_LOG_W("mdp: spectator: %.1f frames/s, copy %.2f ms each", n * 1e9 / (double)(t1 - since),
				        (double)sum / n / 1e6);
			}
			since = t1;
			sum = 0;
			n = 0;
		}
		__atomic_store_n(&hd->index, i, __ATOMIC_RELAXED);
		__atomic_add_fetch(&hd->seq, 1, __ATOMIC_RELEASE);
		__atomic_store_n(&S->busy, 0, __ATOMIC_RELEASE);
	}
	return NULL;
}

//! Call with D->lock held, no copy in flight (!submitted, !busy).
static void
spect_free(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	if (S->map != NULL) {
		vk->vkUnmapMemory(vk->device, S->buf_mem);
	}
	if (S->fence != VK_NULL_HANDLE) vk->vkDestroyFence(vk->device, S->fence, NULL);
	if (S->cpool != VK_NULL_HANDLE) vk->vkDestroyCommandPool(vk->device, S->cpool, NULL);
	if (S->buf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, S->buf, NULL);
	if (S->gbuf != VK_NULL_HANDLE) vk->vkDestroyBuffer(vk->device, S->gbuf, NULL);
	if (S->gbuf_mem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, S->gbuf_mem, NULL);
	if (S->buf_mem != VK_NULL_HANDLE) vk->vkFreeMemory(vk->device, S->buf_mem, NULL);
	if (S->pipeline != VK_NULL_HANDLE) vk->vkDestroyPipeline(vk->device, S->pipeline, NULL);
	if (S->playout != VK_NULL_HANDLE) vk->vkDestroyPipelineLayout(vk->device, S->playout, NULL);
	if (S->dpool != VK_NULL_HANDLE) vk->vkDestroyDescriptorPool(vk->device, S->dpool, NULL);
	if (S->dsl != VK_NULL_HANDLE) vk->vkDestroyDescriptorSetLayout(vk->device, S->dsl, NULL);
	if (S->sampler != VK_NULL_HANDLE) vk->vkDestroySampler(vk->device, S->sampler, NULL);
	if (S->shm != NULL) {
		munmap(S->shm, S->shm_size);
		unlink(SPECT_FILE);
	}
	if (S->fd >= 0 && S->ready) {
		close(S->fd);
	}
	S->ready = false;
	S->pipeline = VK_NULL_HANDLE;
	S->playout = VK_NULL_HANDLE;
	S->dpool = VK_NULL_HANDLE;
	S->set = VK_NULL_HANDLE;
	S->dsl = VK_NULL_HANDLE;
	S->sampler = VK_NULL_HANDLE;
	S->buf_mem = VK_NULL_HANDLE;
	S->buf = S->gbuf = VK_NULL_HANDLE;
	S->gbuf_mem = VK_NULL_HANDLE;
	S->map = S->shm = NULL;
	S->cpool = VK_NULL_HANDLE;
	S->cmd = VK_NULL_HANDLE;
	S->fence = VK_NULL_HANDLE;
	S->fd = -1;
	U_LOG_W("mdp: spectator: stopped");
}

//! Call with D->lock held: the copy's objects, the shared file and the thread. False (once) on failure.
static bool
spect_init(struct mdp_target *t, const struct direct_buf *src)
{
	struct mdp_direct *D = &t->direct;
	struct direct_spect *S = &D->spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	if (S->ready) {
		return true;
	}
	if (S->failed) {
		return false;
	}
	S->failed = true;
	S->fd = -1;
	(void)src;
	// the compute pass: the eye render (sampled, linear filter) in, the NV12 buffer out
	VkSamplerCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
	                           .magFilter = VK_FILTER_LINEAR,
	                           .minFilter = VK_FILTER_LINEAR,
	                           .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
	                           .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	                           .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	                           .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
	VkDescriptorSetLayoutBinding dslb[3] = {
	    {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
	    {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
	    {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
	};
	VkDescriptorSetLayoutCreateInfo dslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	                                         .bindingCount = 3,
	                                         .pBindings = dslb};
	VkDescriptorPoolSize dps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
	VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
	                                   .maxSets = 1,
	                                   .poolSizeCount = 2,
	                                   .pPoolSizes = dps};
	VkPushConstantRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(struct spect_push)};
	if (vk->vkCreateSampler(vk->device, &sci, NULL, &S->sampler) != VK_SUCCESS ||
	    vk->vkCreateDescriptorSetLayout(vk->device, &dslci, NULL, &S->dsl) != VK_SUCCESS ||
	    vk->vkCreateDescriptorPool(vk->device, &dpci, NULL, &S->dpool) != VK_SUCCESS) {
		goto fail;
	}
	VkDescriptorSetAllocateInfo dsai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
	                                    .descriptorPool = S->dpool,
	                                    .descriptorSetCount = 1,
	                                    .pSetLayouts = &S->dsl};
	VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
	                                   .setLayoutCount = 1,
	                                   .pSetLayouts = &S->dsl,
	                                   .pushConstantRangeCount = 1,
	                                   .pPushConstantRanges = &pcr};
	VkShaderModuleCreateInfo smci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
	                                 .codeSize = sizeof(q1_spect_nv12_comp_spv),
	                                 .pCode = q1_spect_nv12_comp_spv};
	VkShaderModule sm = VK_NULL_HANDLE;
	if (vk->vkAllocateDescriptorSets(vk->device, &dsai, &S->set) != VK_SUCCESS ||
	    vk->vkCreatePipelineLayout(vk->device, &plci, NULL, &S->playout) != VK_SUCCESS ||
	    vk->vkCreateShaderModule(vk->device, &smci, NULL, &sm) != VK_SUCCESS) {
		goto fail;
	}
	VkComputePipelineCreateInfo cppci = {
	    .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
	    .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
	              .stage = VK_SHADER_STAGE_COMPUTE_BIT,
	              .module = sm,
	              .pName = "main"},
	    .layout = S->playout,
	};
	VkResult pr = vk->vkCreateComputePipelines(vk->device, VK_NULL_HANDLE, 1, &cppci, NULL, &S->pipeline);
	vk->vkDestroyShaderModule(vk->device, sm, NULL);
	if (pr != VK_SUCCESS) {
		goto fail;
	}
	VkBufferCreateInfo bci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
	                          .size = SPECT_FRAME_BYTES,
	                          .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
	                          .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	VkMemoryRequirements mr;
	if (vk->vkCreateBuffer(vk->device, &bci, NULL, &S->gbuf) != VK_SUCCESS) {
		goto fail;
	}
	vk->vkGetBufferMemoryRequirements(vk->device, S->gbuf, &mr);
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	                            .allocationSize = mr.size,
	                            .memoryTypeIndex =
	                                warp_memory_type(vk, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
	if (mai.memoryTypeIndex == UINT32_MAX || vk->vkAllocateMemory(vk->device, &mai, NULL, &S->gbuf_mem) != VK_SUCCESS ||
	    vk->vkBindBufferMemory(vk->device, S->gbuf, S->gbuf_mem, 0) != VK_SUCCESS) {
		goto fail;
	}
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if (vk->vkCreateBuffer(vk->device, &bci, NULL, &S->buf) != VK_SUCCESS) {
		goto fail;
	}
	vk->vkGetBufferMemoryRequirements(vk->device, S->buf, &mr);
	// the thread reads it: cached memory if there is (uncached reads are several times slower). The Adreno 540
	// blob's HOST_CACHED|HOST_COHERENT type is write-combined in fact (CPU reads ~220 MB/s, 28 ms a frame here); its
	// cached non-coherent one reads at ~4 GB/s (docs/performance.md), so that one first, invalidated before each read.
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = UINT32_MAX;
	S->device = vk->device;
	S->invalidate = (PFN_vkInvalidateMappedMemoryRanges)vk->vkGetDeviceProcAddr(vk->device,
	                                                                           "vkInvalidateMappedMemoryRanges");
	for (uint32_t i = 0; S->invalidate != NULL && i < vk->device_memory_props.memoryTypeCount; i++) {
		VkMemoryPropertyFlags f = vk->device_memory_props.memoryTypes[i].propertyFlags;
		if ((mr.memoryTypeBits & (1u << i)) && (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
		    (f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) && !(f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
			mai.memoryTypeIndex = i;
			S->noncoherent = true;
			break;
		}
	}
	if (mai.memoryTypeIndex == UINT32_MAX) {
		S->noncoherent = false;
		mai.memoryTypeIndex = warp_memory_type(vk, mr.memoryTypeBits,
		                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
		                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
		                                           VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
	}
	if (mai.memoryTypeIndex == UINT32_MAX) {
		mai.memoryTypeIndex = warp_memory_type(vk, mr.memoryTypeBits,
		                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	}
	void *map = NULL;
	if (mai.memoryTypeIndex == UINT32_MAX || vk->vkAllocateMemory(vk->device, &mai, NULL, &S->buf_mem) != VK_SUCCESS ||
	    vk->vkBindBufferMemory(vk->device, S->buf, S->buf_mem, 0) != VK_SUCCESS ||
	    vk->vkMapMemory(vk->device, S->buf_mem, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS) {
		goto fail;
	}
	S->map = map;
	VkCommandPoolCreateInfo cpci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
	                                .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
	                                .queueFamilyIndex = vk->main_queue->family_index};
	VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	if (vk->vkCreateCommandPool(vk->device, &cpci, NULL, &S->cpool) != VK_SUCCESS ||
	    vk->vkCreateFence(vk->device, &fci, NULL, &S->fence) != VK_SUCCESS) {
		goto fail;
	}
	VkCommandBufferAllocateInfo cbai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
	                                    .commandPool = S->cpool,
	                                    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
	                                    .commandBufferCount = 1};
	if (vk->vkAllocateCommandBuffers(vk->device, &cbai, &S->cmd) != VK_SUCCESS) {
		goto fail;
	}
	uint32_t frame_bytes = SPECT_FRAME_BYTES;
	S->shm_size = SPECT_HEADER + 2 * (size_t)frame_bytes;
	S->fd = open(SPECT_FILE, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (S->fd < 0 || fchmod(S->fd, 0644) != 0 || ftruncate(S->fd, (off_t)S->shm_size) != 0) {
		goto fail;
	}
	S->shm = mmap(NULL, S->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, S->fd, 0);
	if (S->shm == MAP_FAILED) {
		S->shm = NULL;
		goto fail;
	}
	struct spect_header *hd = (struct spect_header *)S->shm;
	*hd = (struct spect_header){SPECT_MAGIC, SPECT_W, SPECT_H, SPECT_W, frame_bytes, 0, 0};
	if (!S->thread_running) {
		pthread_mutex_init(&S->mtx, NULL);
		pthread_cond_init(&S->cond, NULL);
		pthread_t th;
		if (pthread_create(&th, NULL, spect_thread, S) != 0) {
			goto fail;
		}
		pthread_detach(th);
		S->thread_running = true;
	}
	S->failed = false;
	S->ready = true;
	U_LOG_W("mdp: spectator: %ux%u NV12 frames of the left eye to %s (%s host memory)", SPECT_W, SPECT_H, SPECT_FILE,
	        S->noncoherent ? "cached" : "coherent");
	return true;
fail:
	U_LOG_E("mdp: spectator: setup failed");
	S->ready = true; // spect_free frees what was made
	spect_free(t);
	S->failed = true;
	return false;
}

/*!
 * Vsync thread, D->lock held, after a warp's commit: the spectator's copy (see above). Its cost on this thread: a
 * fence status, and every 33 ms the recording and submission of one command buffer.
 */
static void
spect_tick(struct mdp_target *t)
{
	struct mdp_direct *D = &t->direct;
	struct direct_spect *S = &D->spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	int64_t now = os_monotonic_get_ns();
	if (S->submitted && vk->vkGetFenceStatus(vk->device, S->fence) == VK_SUCCESS) {
		vk->vkResetFences(vk->device, 1, &S->fence);
		S->submitted = false;
		pthread_mutex_lock(&S->mtx);
		S->go = true;
		pthread_cond_signal(&S->cond);
		pthread_mutex_unlock(&S->mtx);
	}
	bool want = __atomic_load_n(&mdp_files.spect, __ATOMIC_RELAXED) && D->lens && D->latest >= 0;
	bool busy = __atomic_load_n(&S->busy, __ATOMIC_ACQUIRE);
	if (!want) {
		if (S->ready && !S->submitted && !busy && now - S->want_ns > SPECT_IDLE_NS) {
			spect_free(t);
		}
		return;
	}
	S->want_ns = now;
	if (S->submitted || busy || now - S->last_ns < SPECT_PERIOD_NS) {
		return;
	}
	const struct direct_buf *src = &D->buf[D->latest][1]; // half 1: the left eye's view
	if (src->image == VK_NULL_HANDLE || src->view == VK_NULL_HANDLE || !spect_init(t, src)) {
		return;
	}
	S->last_ns = now;

	// a 16:10 crop around the view's axis (its tangents: half 1 is view 0), as wide as the render allows
	float ax = -D->tan_l[1] / (D->tan_r[1] - D->tan_l[1]);
	float ay = D->tan_u[1] / (D->tan_u[1] - D->tan_d[1]);
	int32_t cw = (int32_t)D->in_w, ch = (int32_t)((int64_t)D->in_w * SPECT_H / SPECT_W);
	if (ch > (int32_t)D->in_h) {
		ch = (int32_t)D->in_h;
		cw = (int32_t)((int64_t)ch * SPECT_W / SPECT_H);
	}
	int32_t cx = (int32_t)(ax * (float)D->in_w) - cw / 2, cy = (int32_t)(ay * (float)D->in_h) - ch / 2;
	cx = cx < 0 ? 0 : cx + cw > (int32_t)D->in_w ? (int32_t)D->in_w - cw : cx;
	cy = cy < 0 ? 0 : cy + ch > (int32_t)D->in_h ? (int32_t)D->in_h - ch : cy;

	vk->vkResetCommandPool(vk->device, S->cpool, 0);
	VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
	                               .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
	VkCommandBuffer cmd = S->cmd;
	// the source as the warp left it (SHADER_READ_ONLY_OPTIMAL, read by shaders): sampled the same way, no barrier.
	// The set is free: the last pass using it has finished (!submitted).
	VkDescriptorImageInfo dii = {S->sampler, src->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	VkDescriptorBufferInfo dbi = {S->gbuf, 0, VK_WHOLE_SIZE};
	// the frame's head-locked overlays, if the warp drew some for this half (its buffer is imported and readable)
	const struct direct_buf *hud = D->latest_frame.hud >= 0 && (D->latest_frame.hud_halves & 2) ? &D->hud[D->latest_frame.hud][1] : NULL;
	if (hud != NULL && hud->view == VK_NULL_HANDLE) {
		hud = NULL;
	}
	VkDescriptorImageInfo hii = {S->sampler, hud != NULL ? hud->view : src->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	VkWriteDescriptorSet wds[3] = {
	    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	     .dstSet = S->set,
	     .dstBinding = 0,
	     .descriptorCount = 1,
	     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	     .pImageInfo = &dii},
	    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	     .dstSet = S->set,
	     .dstBinding = 1,
	     .descriptorCount = 1,
	     .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
	     .pBufferInfo = &dbi},
	    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
	     .dstSet = S->set,
	     .dstBinding = 2,
	     .descriptorCount = 1,
	     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
	     .pImageInfo = &hii},
	};
	vk->vkUpdateDescriptorSets(vk->device, 3, wds, 0, NULL);
	// The view returns red and blue swapped for linear BGRA inputs unless it swizzles them back (warp_import_usage:
	// only when the outputs are UBWC); UBWC inputs are RGBA (bgra 0).
	struct spect_push pc = {
	    .origin = {(float)cx / (float)D->in_w, (float)cy / (float)D->in_h},
	    .scale = {(float)cw / (float)D->in_w / SPECT_W, (float)ch / (float)D->in_h / SPECT_H},
	    .w = SPECT_W,
	    .h = SPECT_H,
	    .swap_rb = D->bgra && !D->out[0][0].ubwc,
	    .has_hud = hud != NULL,
	    .tan = {D->tan_l[1], D->tan_r[1], D->tan_u[1], D->tan_d[1]},
	};
	// the warp's rotation as a matrix (quat_rotate's): the spectator sees the frame where the panels show it, not with
	// its prediction error
	const float *q = D->spect_delta;
	float x = q[0], y = q[1], z = q[2], w = q[3];
	const float rot[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
	                         {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
	                         {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			pc.rot[i][j] = rot[i][j];
		}
	}
	vk->vkBeginCommandBuffer(cmd, &bi);
	vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S->pipeline);
	vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, S->playout, 0, 1, &S->set, 0, NULL);
	vk->vkCmdPushConstants(cmd, S->playout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
	// 8x8 invocations of 4x2 pixels each
	vk->vkCmdDispatch(cmd, (SPECT_W / 4 + 7) / 8, (SPECT_H / 2 + 7) / 8, 1);
	// then to the cached host buffer, for the thread
	VkBufferMemoryBarrier bb = {
	    .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
	    .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
	    .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
	    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	    .buffer = S->gbuf,
	    .size = VK_WHOLE_SIZE,
	};
	vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 1,
	                         &bb, 0, NULL);
	VkBufferCopy bc = {0, 0, SPECT_FRAME_BYTES};
	vk->vkCmdCopyBuffer(cmd, S->gbuf, S->buf, 1, &bc);
	bb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	bb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	bb.buffer = S->buf;
	vk->vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &bb, 0,
	                         NULL);
	vk->vkEndCommandBuffer(cmd);
	VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
	vk_queue_lock(vk->main_queue);
	VkResult r = vk->vkQueueSubmit(vk->main_queue->queue, 1, &si, S->fence);
	vk_queue_unlock(vk->main_queue);
	if (r != VK_SUCCESS) {
		U_LOG_E("mdp: spectator: vkQueueSubmit: %d", r);
		return;
	}
	S->submitted = true;
	__atomic_store_n(&S->busy, 1, __ATOMIC_RELEASE);
}

//! Call with D->lock held, before the warp's objects go: the spectator's, once no copy is in flight.
static void
spect_stop(struct mdp_target *t)
{
	struct direct_spect *S = &t->direct.spect;
	struct vk_bundle *vk = &t->base.c->base.vk;
	if (!S->ready) {
		return;
	}
	if (S->submitted) {
		vk->vkWaitForFences(vk->device, 1, &S->fence, VK_TRUE, 100 * U_TIME_1MS_IN_NS);
		S->submitted = false;
		__atomic_store_n(&S->busy, 0, __ATOMIC_RELEASE); // never handed to the thread
	}
	for (int i = 0; i < 100 && __atomic_load_n(&S->busy, __ATOMIC_ACQUIRE); i++) {
		os_nanosleep(U_TIME_1MS_IN_NS); // the thread is copying it out
	}
	spect_free(t);
}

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
	warp_read_knobs(D, now);
	if (vsync > 0 && on) {
		if (D->prev_vsync > 0 && vsync - D->prev_vsync > MDP_PERIOD_NS * 3 / 2) {
			D->stats.gaps += (uint32_t)((vsync - D->prev_vsync + MDP_PERIOD_NS / 2) / MDP_PERIOD_NS) - 1;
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
		if (D->pend >= 0) {
			newest = D->latest;
			newest_frame = D->latest_frame;
			D->latest = D->pend;
			D->latest_frame = D->pend_frame;
			D->pend = -1;
			D->stats.queued++;
		}
		D->tick_mesh_ns = D->tick_wait_ns = D->commit_ioctl_ns = 0;
		memset(D->tick_st, 0, sizeof(D->tick_st));
		D->tick_gpu_ms = 0;
		warp_lens_setup(t);
		// tracking lost or back: the panels change at once, whether a new frame came or not (head_lost)
		D->lost_now = head_lost(t);
		if (D->lost_now != D->lost_shown) {
			D->need_refresh = true;
		}
		bool commit_raw = D->fresh || D->need_refresh;
		bool warped = false;
		bool want_warp = !D->lost_now && (D->lens || !D->knobs.off) && D->buf[D->latest][1].ahb != NULL;
		if (D->fresh && D->latest_frame.pose_valid) {
			// how late each new frame reaches the panels against the time its pose was predicted for (the same
			// display time as the warp's below): what the warp has to make up for
			double age = (double)(vsync + (int64_t)(D->knobs.display_delay_ms * 1e6) - D->latest_frame.time_ns) / 1e6;
			struct mdp_direct_stats *st = &D->stats;
			st->age_ms_min = st->age_n == 0 || age < st->age_ms_min ? age : st->age_ms_min;
			st->age_ms_max = st->age_n == 0 || age > st->age_ms_max ? age : st->age_ms_max;
			st->age_ms_sum += age;
			st->age_n++;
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
				} else if (!D->lens && angle > WARP_MAX_DEG) {
					// not a head motion between render and display (a frame lasts tens of ms): the frame's pose is
					// from another LOCAL or the tracking jumped (seen worn: 112 and 142 deg while Meta's tracking had
					// lost the position, 2026-11-07). Warped that far the panels show mostly black: show it as is
					D->stats.wild++;
				} else if (warp_init(t)) {
					int o = warp_free_set(D);
					double gpu_ms = 0;
					int64_t t0 = os_monotonic_get_ns();
					D->tick_st[0] = t0;
					if (o >= 0 && warp_render(t, o, delta_top, delta_bot, &gpu_ms)) {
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
			direct_ack_early(D);
			D->fresh = false;
			D->need_refresh = false;
		} else if (commit_raw && direct_commit(t, D->buf[D->latest], D->latest, -1, direct_ack_frame(D))) {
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
		if (committed && done > MDP_PERIOD_NS) {
			D->stats.late++;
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
		D->commit_late = committed && D->commit_ioctl_ns > U_TIME_1MS_IN_NS && done > MDP_PERIOD_NS - U_TIME_1MS_IN_NS / 2;
		if (newest >= 0) {
			D->latest = newest;
			D->latest_frame = newest_frame;
			D->fresh = true;
		}
	}
	direct_release_unused(D);
	if (D->stats.since_ns == 0) {
		D->stats.since_ns = now;
	} else if (now - D->stats.since_ns > 2 * U_TIME_1S_IN_NS) {
		double el = (double)(now - D->stats.since_ns) / 1e9;
		struct mdp_direct_stats *s = &D->stats;
		U_LOG_W("mdp: direct: %.1f/s warped (%.1f/s of them fresh), %.1f/s raw, %.1f/s kept; warp gpu %.2f ms avg (max %.2f), "
		        "cpu %.2f ms (mesh %.2f, gpu wait %.2f, commit %.2f); delta %.2f deg avg (max %.2f), "
		        "per axis x %.2f y %.2f z %.2f; o jitter %.2f deg avg (max %.2f); no free set %u; "
		        "late %u (ticks skipped after one %u), vsyncs missed %u, wake max %.2f ms; not warped (over %.0f deg) %u; pose age %.1f ms avg (%.1f..%.1f); tick %.1f ms before the "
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
		        s->no_set, s->late, s->late_skips, s->gaps, s->wake_ms_max, (double)WARP_MAX_DEG, s->wild, s->age_n ? s->age_ms_sum / s->age_n : 0.0, s->age_ms_min,
		        s->age_ms_max, D->tick_offset_ns > 0 ? (double)(MDP_PERIOD_NS - D->tick_offset_ns) / 1e6 : 0.0,
		        D->knobs.display_delay_ms);
		U_LOG_W("mdp: direct: frames received %.1f/s (%u with head-locked overlays apart, %u over Steam Link VR's picture), shown a period late (queued) %u, "
		        "never shown %u; came after the tick at 0-2 ms %u, 2-4 %u, 4-6 %u, 6-8 %u, 8-10 %u, 10-12 %u, 12+ %u",
		        s->received / el, s->hud, s->composed, s->queued, s->superseded, s->phase[0], s->phase[1], s->phase[2], s->phase[3], s->phase[4],
		        s->phase[5], s->phase[6]);
		U_LOG_W("mdp: direct: warp prediction error %.3f deg avg (max %.2f), over 0.1 deg %u, 0.25 %u, 0.5 %u of %u",
		        s->perr_n ? s->perr_sum / s->perr_n : 0.0, s->perr_max, s->perr_over[0], s->perr_over[1],
		        s->perr_over[2], s->perr_n);

		if (s->age_n > 0) {
			// for driver_quest1's pose prediction, written by the files thread
			mdp_files.age_ms = s->age_ms_sum / s->age_n;
			__atomic_add_fetch(&mdp_files.age_seq, 1, __ATOMIC_RELEASE);
		}
		*s = (struct mdp_direct_stats){.since_ns = now};
	}
	pthread_mutex_unlock(&D->lock);
}

//! The vsync thread's publication of the panels' real vsync (struct q1d_vsync, read by the layer of vrcompositor and by
//! driver_quest1).
struct vsync_pub
{
	struct q1d_vsync *page; //!< NULL until mapped
	bool failed;            //!< mapping it failed (logged once)
	uint32_t seq;
	int64_t prev;   //!< the previous vsync
	double period;  //!< ns, averaged over ~64 periods
	uint64_t count; //!< vsyncs so far (q1d_vsync::count)
};

static void
vsync_publish(struct vsync_pub *v, int64_t ts)
{
	if (v->page == NULL) {
		if (v->failed) {
			return;
		}
		// not unlinked when Monado stops: a layer that mapped it keeps reading the same page after a restart
		int fd = open(Q1D_VSYNC_FILE, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		void *p = MAP_FAILED;
		if (fd >= 0) {
			fchmod(fd, 0644); // vrcompositor runs as another user
			if (ftruncate(fd, 4096) == 0) {
				p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
			}
			close(fd);
		}
		if (p == MAP_FAILED) {
			U_LOG_E("mdp: cannot map %s: %s; vrcompositor's vblanks will not follow the panels", Q1D_VSYNC_FILE,
			        strerror(errno));
			v->failed = true;
			return;
		}
		v->page = p;
		v->seq = __atomic_load_n(&v->page->seq, __ATOMIC_RELAXED) & ~1u;
		v->count = __atomic_load_n(&v->page->count, __ATOMIC_RELAXED); // goes on from the last run's
		// the last run's estimate when there is one: driver_quest1 reads it at once for SteamVR's display frequency
		int64_t last = __atomic_load_n(&v->page->period_ns, __ATOMIC_RELAXED);
		v->period = last > MDP_PERIOD_NS * 49 / 50 && last < MDP_PERIOD_NS * 51 / 50 ? (double)last : (double)MDP_PERIOD_NS;
	}
	if (v->prev > 0 && ts > v->prev) {
		// one period, or a few when this thread missed some (a vsync event only keeps the last timestamp)
		double d = (double)(ts - v->prev);
		double k = round(d / v->period);
		if (k >= 1.0 && k <= 4.0 && fabs(d / k - v->period) < v->period * 0.02) {
			v->period += (d / k - v->period) / 64.0;
		}
		v->count += k >= 1.0 ? (uint64_t)k : 1;
	} else if (v->prev == 0) {
		v->count++;
	}
	v->prev = ts;
	__atomic_store_n(&v->page->seq, v->seq + 1, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	__atomic_store_n(&v->page->vsync_ns, ts, __ATOMIC_RELAXED);
	__atomic_store_n(&v->page->period_ns, (int64_t)llround(v->period), __ATOMIC_RELAXED);
	__atomic_store_n(&v->page->count, v->count, __ATOMIC_RELAXED);
	v->seq += 2;
	__atomic_store_n(&v->page->seq, v->seq, __ATOMIC_RELEASE);
}

//! Steam Link VR streams and the headset is not asleep (MDP_STREAMING), checked twice a second.
static bool
streaming_unworn(void)
{
	static int64_t checked;
	static bool on;
	int64_t now = os_monotonic_get_ns();
	if (now - checked < U_TIME_1S_IN_NS / 2) {
		return on;
	}
	checked = now;
	struct stat st;
	struct timespec rt;
	clock_gettime(CLOCK_REALTIME, &rt);
	on = stat(MDP_STREAMING, &st) == 0 && rt.tv_sec - st.st_mtime <= 3 && access(MDP_STANDBY, F_OK) != 0;
	return on;
}

static void *
vsync_thread_func(void *ptr)
{
	struct mdp_target *t = ptr;
	os_thread_helper_name(&t->vsync_thread, "Quest1 vsync");
	struct vsync_pub pub = {0};

	// Each vsync this thread warps and commits the next image within one 13.9 ms period. As a normal
	// thread under SteamVR's load (load average 10+) it was sometimes scheduled too late, and the panels
	// showed the previous image again for a vsync: a one-frame jump while the head turns. Real-time,
	// on the big cores, above every other real-time thread of the VR stack (MDP_VSYNC_RT_PRIO): at 40 it
	// woke up to 6 ms late behind vrcompositor's render thread (SCHED_RR 99 then, on cores 4-6) and Meta's
	// ELEVATED tracking threads (FIFO 48, big cores) while Steam worked (worn, 2026-11-08).
	struct sched_param sp = {.sched_priority = MDP_VSYNC_RT_PRIO};
	int se = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
	cpu_set_t big;
	CPU_ZERO(&big);
	for (int c = 4; c < 8; c++) {
		CPU_SET(c, &big);
	}
	int ae = pthread_setaffinity_np(pthread_self(), sizeof(big), &big);
	if (se != 0 || ae != 0) {
		U_LOG_W("mdp: vsync thread: SCHED_FIFO %s, big cores %s", se ? strerror(se) : "ok", ae ? strerror(ae) : "ok");
	}

	char buf[64];
	os_thread_helper_lock(&t->vsync_thread);
	while (os_thread_helper_is_running_locked(&t->vsync_thread)) {
		os_thread_helper_unlock(&t->vsync_thread);

		struct pollfd p[2 + 2 * DIRECT_COMMITS] = {{t->vsync_fd, POLLPRI | POLLERR, 0}, {t->prox_fd, POLLIN, 0}};
		int nfences = direct_collect_fences(t, p + 2, 2 * DIRECT_COMMITS);
		int64_t ts = 0;
		if (poll(p, 2 + nfences, !t->unblanked && streaming_unworn() ? 14 : 100) > 0 && p[0].revents != 0) {
			lseek(t->vsync_fd, 0, SEEK_SET);
			ssize_t n = read(t->vsync_fd, buf, sizeof(buf) - 1);
			buf[n > 0 ? n : 0] = '\0';
			long long v = 0;
			if (sscanf(buf, "VSYNC=%lld", &v) == 1) {
				ts = v; // CLOCK_MONOTONIC ns
			}
		}

		direct_handle_fences(t, p + 2, nfences);
		if (ts > 0) {
			vsync_publish(&pub, ts);
		}
		os_thread_helper_lock(&t->vsync_thread);
		if (ts > 0) {
			t->last_vsync_ns = ts;
		}
		if (t->prox_fd >= 0 && (p[1].revents & POLLIN)) {
			read_prox_locked(t);
		} else {
			update_worn_locked(t);
		}
		if (t->unblanked && os_monotonic_get_ns() - t->last_present_ns > U_TIME_1S_IN_NS) {
			set_panels_locked(t, false);
		}
		if (t->dark && !t->unblanked &&
		    (t->standby || os_monotonic_get_ns() - t->dark_since_ns > MDP_DARK_HOLD_NS)) {
			panels_power_down_locked(t);
		}
		poll_brightness_locked(t);
		os_thread_helper_unlock(&t->vsync_thread);
		// tick a lead before the vsync that latches what is committed now (MDP_TICK_LEAD_DEFAULT_MS)
		t->direct.tick_offset_ns = 0;
		if (ts > 0 && t->direct.client_fd >= 0 && t->unblanked) {
			float lead = t->direct.knobs.lead_ms;
			if (lead > 0.0f && lead < 13.0f) {
				int64_t wake = ts + MDP_PERIOD_NS - (int64_t)(lead * 1e6);
				if (wake > os_monotonic_get_ns()) {
					struct timespec w = {(time_t)(wake / U_TIME_1S_IN_NS), (long)(wake % U_TIME_1S_IN_NS)};
					while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &w, NULL) == EINTR) {
					}
				}
				t->direct.tick_offset_ns = wake - ts;
			}
		}
		direct_tick(t, ts);
		os_thread_helper_lock(&t->vsync_thread);
	}
	os_thread_helper_unlock(&t->vsync_thread);
	return NULL;
}

static int64_t
get_last_vsync(struct mdp_target *t, bool *out_worn)
{
	os_thread_helper_lock(&t->vsync_thread);
	int64_t v = t->last_vsync_ns;
	*out_worn = t->worn;
	os_thread_helper_unlock(&t->vsync_thread);
	return v;
}


/*
 *
 * Images.
 *
 */

static void
free_images(struct mdp_target *t)
{
	struct vk_bundle *vk = &t->base.c->base.vk;
	for (uint32_t i = 0; i < MDP_IMAGES; i++) {
		if (t->images[i].view != VK_NULL_HANDLE) {
			vk->vkDestroyImageView(vk->device, t->images[i].view, NULL);
		}
		if (t->images[i].handle != VK_NULL_HANDLE) {
			vk->vkDestroyImage(vk->device, t->images[i].handle, NULL);
		}
		if (t->memory[i] != VK_NULL_HANDLE) {
			vk->vkFreeMemory(vk->device, t->memory[i], NULL);
		}
		if (t->ahb[i] != NULL) {
			AHardwareBuffer_release(t->ahb[i]);
		}
		close_fd(&t->release_fence[i]);
		t->images[i] = (struct comp_target_image){0};
		t->memory[i] = VK_NULL_HANDLE;
		t->ahb[i] = NULL;
		t->buffer_fd[i] = -1;
	}
	t->base.images = NULL;
	t->base.image_count = 0;
}

static bool
create_image(struct mdp_target *t, uint32_t i, VkImageUsageFlags usage, VkFormat view_format)
{
	struct comp_target *ct = &t->base;
	struct vk_bundle *vk = &ct->c->base.vk;
	PFN_vkGetAndroidHardwareBufferPropertiesANDROID get_props =
	    (PFN_vkGetAndroidHardwareBufferPropertiesANDROID)vk->vkGetDeviceProcAddr(
	        vk->device, "vkGetAndroidHardwareBufferPropertiesANDROID");
	if (get_props == NULL) {
		COMP_ERROR(ct->c, "mdp: VK_ANDROID_external_memory_android_hardware_buffer not enabled");
		return false;
	}

	AHardwareBuffer_Desc desc = {
	    .width = MDP_W,
	    .height = MDP_H,
	    .layers = 1,
	    .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
	    .usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
	             AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY,
	};
	int r = AHardwareBuffer_allocate(&desc, &t->ahb[i]);
	if (r != 0) {
		COMP_ERROR(ct->c, "mdp: AHardwareBuffer_allocate: %d (is the graphics allocator HAL running?)", r);
		return false;
	}
	AHardwareBuffer_describe(t->ahb[i], &desc);
	const mdp_native_handle *nh = t->get_native_handle(t->ahb[i]);
	// gralloc private_handle_t: fd, fd_metadata, magic, flags, ...
	t->buffer_fd[i] = nh->data[0];
	t->ubwc[i] = ((uint32_t)nh->data[3] & PRIV_FLAGS_UBWC_ALIGNED) != 0;
	t->stride_px[i] = desc.stride;

	VkAndroidHardwareBufferFormatPropertiesANDROID fmt = {
	    .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID};
	VkAndroidHardwareBufferPropertiesANDROID props = {
	    .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID, .pNext = &fmt};
	VkResult ret = get_props(vk->device, t->ahb[i], &props);
	if (ret != VK_SUCCESS) {
		COMP_ERROR(ct->c, "mdp: vkGetAndroidHardwareBufferPropertiesANDROID: %d", ret);
		return false;
	}

	VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
	VkImageFormatListCreateInfo list = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, .viewFormatCount = 2, .pViewFormats = formats};
	VkExternalMemoryImageCreateInfo ext = {
	    .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
	    .pNext = &list,
	    .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
	};
	VkImageCreateInfo ici = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
	    .pNext = &ext,
	    .flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT,
	    .imageType = VK_IMAGE_TYPE_2D,
	    .format = VK_FORMAT_R8G8B8A8_UNORM,
	    .extent = {MDP_W, MDP_H, 1},
	    .mipLevels = 1,
	    .arrayLayers = 1,
	    .samples = VK_SAMPLE_COUNT_1_BIT,
	    .tiling = VK_IMAGE_TILING_OPTIMAL,
	    .usage = usage,
	    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	ret = vk->vkCreateImage(vk->device, &ici, NULL, &t->images[i].handle);
	if (ret != VK_SUCCESS) {
		COMP_ERROR(ct->c, "mdp: vkCreateImage (usage %#x): %d", usage, ret);
		return false;
	}

	VkImportAndroidHardwareBufferInfoANDROID imp = {
	    .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, .buffer = t->ahb[i]};
	VkMemoryDedicatedAllocateInfo ded = {
	    .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .pNext = &imp, .image = t->images[i].handle};
	VkMemoryAllocateInfo mai = {
	    .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
	    .pNext = &ded,
	    .allocationSize = props.allocationSize,
	    .memoryTypeIndex = (uint32_t)__builtin_ctz(props.memoryTypeBits),
	};
	ret = vk->vkAllocateMemory(vk->device, &mai, NULL, &t->memory[i]);
	if (ret == VK_SUCCESS) {
		ret = vk->vkBindImageMemory(vk->device, t->images[i].handle, t->memory[i], 0);
	}
	if (ret != VK_SUCCESS) {
		COMP_ERROR(ct->c, "mdp: AHB import: %d", ret);
		return false;
	}

	VkImageViewCreateInfo vci = {
	    .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
	    .image = t->images[i].handle,
	    .viewType = VK_IMAGE_VIEW_TYPE_2D,
	    .format = view_format,
	    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	ret = vk->vkCreateImageView(vk->device, &vci, NULL, &t->images[i].view);
	return ret == VK_SUCCESS;
}

static void
target_create_images(struct comp_target *ct,
                     const struct comp_target_create_images_info *create_info,
                     struct vk_bundle_queue *present_queue)
{
	struct mdp_target *t = mdpt(ct);

	// The buffers are R8G8B8A8_UNORM; render through an sRGB view if asked.
	bool srgb = false;
	for (uint32_t i = 0; i < create_info->format_count; i++) {
		VkFormat f = create_info->formats[i];
		if (f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB) {
			srgb = true;
			break;
		}
		if (f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_B8G8R8A8_UNORM) {
			break;
		}
	}
	VkFormat view_format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;

	free_images(t);
	for (uint32_t i = 0; i < MDP_IMAGES; i++) {
		if (!create_image(t, i, create_info->image_usage, view_format)) {
			free_images(t);
			return;
		}
	}
	t->next_image = 0;
	t->base.image_count = MDP_IMAGES;
	t->base.images = t->images;
	t->base.width = MDP_W;
	t->base.height = MDP_H;
	t->base.format = view_format;
	t->base.final_layout = VK_IMAGE_LAYOUT_GENERAL;
	COMP_INFO(ct->c, "mdp: %d gralloc buffers %ux%u (stride %u px, %s, %s view)", MDP_IMAGES, MDP_W, MDP_H,
	          t->stride_px[0], t->ubwc[0] ? "UBWC" : "linear", srgb ? "sRGB" : "UNORM");
}


/*
 *
 * Target members.
 *
 */

static bool
target_init_pre_vulkan(struct comp_target *ct)
{
	return true;
}

static bool
target_init_post_vulkan(struct comp_target *ct, uint32_t preferred_width, uint32_t preferred_height)
{
	mdpt(ct)->has_init_vulkan = true;
	return true;
}

/*!
 * SteamVR's vrcompositor scans its own, already distorted frames out on the panels (the Quest 1
 * Vulkan layer, QUEST1_DIRECT_SCANOUT) while this file names a live process. The compositor then
 * renders and commits nothing; it only keeps the panels on while the headset is worn.
 */
#define MDP_EXTERNAL_SCANOUT "/tmp/quest1-scanout"

static bool
external_scanout_active(struct mdp_target *t)
{
	int64_t now = os_monotonic_get_ns();
	if (now - t->external_checked_ns < 100 * U_TIME_1MS_IN_NS) {
		return t->external;
	}
	t->external_checked_ns = now;
	bool active = false;
	FILE *f = fopen(MDP_EXTERNAL_SCANOUT, "r");
	if (f != NULL) {
		int pid = 0;
		active = fscanf(f, "%d", &pid) == 1 && pid > 0 && (kill(pid, 0) == 0 || errno == EPERM);
		fclose(f);
	}
	// the layer's last commit must be on the panels before ours: a short grace after it went away
	active = active || t->direct.client_fd >= 0 || now - t->direct.left_ns < 300 * U_TIME_1MS_IN_NS;
	if (active != t->external) {
		U_LOG_W("mdp: external scanout %s", active ? "started: compositing paused" : "stopped");
		t->external_since_ns = now;
	}
	t->external = active;
	return active;
}

static bool
target_check_ready(struct comp_target *ct)
{
	struct mdp_target *t = mdpt(ct);
	if (!external_scanout_active(t)) {
		return true;
	}
	// No frame of ours: keep the panels and the GPU clock as if we were presenting.
	os_thread_helper_lock(&t->vsync_thread);
	if (t->worn) {
		t->last_present_ns = os_monotonic_get_ns();
		set_panels_locked(t, true);
	}
	os_thread_helper_unlock(&t->vsync_thread);
	return false;
}

static bool
target_has_images(struct comp_target *ct)
{
	return mdpt(ct)->base.images != NULL;
}

/*!
 * While SteamVR's frames are on the panels (external scanout) the compositor renders nothing, so its 3 images
 * (2880x1600, 17.6 MB of ION each) go back until it renders again (comp_renderer_free_idle_images). Only after a
 * second of that: before, the panels may still scan out our last commit.
 */
static bool
target_free_images(struct comp_target *ct)
{
	struct mdp_target *t = mdpt(ct);
	if (t->base.images == NULL || !external_scanout_active(t) ||
	    os_monotonic_get_ns() - t->external_since_ns < U_TIME_1S_IN_NS) {
		return false;
	}
	free_images(t);
	return true;
}

static VkResult
target_acquire(struct comp_target *ct, uint32_t *out_index)
{
	struct mdp_target *t = mdpt(ct);
	uint32_t i = t->next_image;
	t->next_image = (i + 1) % MDP_IMAGES;

	// Wait until the display engine no longer reads this buffer.
	int64_t t0 = os_monotonic_get_ns();
	if (t->release_fence[i] >= 0) {
		struct pollfd p = {t->release_fence[i], POLLIN, 0};
		if (poll(&p, 1, 100) == 0) {
			COMP_WARN(ct->c, "mdp: release fence of image %u timed out", i);
		}
		close_fd(&t->release_fence[i]);
	}
	t->stats.fence_wait_ns += os_monotonic_get_ns() - t0;
	*out_index = i;
	return VK_SUCCESS;
}

static VkResult
target_present(struct comp_target *ct,
               struct vk_bundle_queue *present_queue,
               uint32_t index,
               uint64_t timeline_semaphore_value,
               int64_t desired_present_time_ns,
               int64_t present_slop_ns)
{
	struct mdp_target *t = mdpt(ct);
	struct vk_bundle *vk = &t->base.c->base.vk;

	//! @todo Pass an acquire fence (sync fd) instead of waiting for the GPU here.
	int64_t t0 = os_monotonic_get_ns();
	vk_queue_lock(present_queue);
	vk->vkQueueWaitIdle(present_queue->queue);
	vk_queue_unlock(present_queue);
	int64_t t1 = os_monotonic_get_ns();
	int64_t gpu_wait = t1 - t0;
	t->stats.gpu_wait_ns += gpu_wait;
	if (gpu_wait > t->stats.max_gpu_wait_ns) {
		t->stats.max_gpu_wait_ns = gpu_wait;
	}
	if (t1 > desired_present_time_ns) {
		t->stats.late++;
		t->stats.late_ns += t1 - desired_present_time_ns;
	}
	t->stats.presents++;
	if (t->stats.since_ns == 0) {
		t->stats.since_ns = t1;
	} else if (t1 - t->stats.since_ns > 2 * U_TIME_1S_IN_NS) {
		double n = t->stats.presents, el = (double)(t1 - t->stats.since_ns) / 1e9;
		COMP_INFO(ct->c, "mdp: %.1f fps, fence wait %.2f ms, gpu wait %.2f ms (max %.2f), late %u (%.2f ms avg)",
		          n / el, t->stats.fence_wait_ns / n / 1e6,
		          t->stats.gpu_wait_ns / n / 1e6, t->stats.max_gpu_wait_ns / 1e6, t->stats.late,
		          t->stats.late ? t->stats.late_ns / (double)t->stats.late / 1e6 : 0.0);
		t->stats = (typeof(t->stats)){.since_ns = t1};
	}

	os_thread_helper_lock(&t->vsync_thread);
	// our own frames (black, at start, before any app) don't replace the boot animation's held frame: only
	// SteamVR's (direct_tick, target_check_ready) take the panels over
	bool worn = t->worn && !splash_held_locked(t);
	if (worn) {
		t->last_present_ns = t1;
		set_panels_locked(t, true);
	}
	os_thread_helper_unlock(&t->vsync_thread);
	if (!worn) {
		return VK_SUCCESS; // panels off (or held by the boot animation): nothing to scan out
	}

	// One DMA pipe per panel; each pipe fetches its half of the buffer.
	struct mdp_input_layer layers[2];
	memset(layers, 0, sizeof(layers));
	const uint32_t pipes[2] = {64, 128}; // DMA0, DMA1
	for (int h = 0; h < 2; h++) {
		struct mdp_input_layer *l = &layers[h];
		l->pipe_ndx = pipes[h];
		l->alpha = 0xff;
		l->blend_op = BLEND_OP_OPAQUE;
		l->color_space = MDP_CSC_ITU_R_709;
		l->src_rect = (struct mdp_rect){h * MDP_HALF, 0, MDP_HALF, MDP_H};
		l->dst_rect = (struct mdp_rect){h * MDP_HALF, 0, MDP_HALF, MDP_H};
		l->buffer.width = t->stride_px[index];
		l->buffer.height = MDP_H;
		l->buffer.format = t->ubwc[index] ? MDP_RGBA_8888_UBWC : MDP_RGBA_8888;
		l->buffer.planes[0].fd = t->buffer_fd[index];
		l->buffer.planes[0].stride = t->stride_px[index] * 4;
		l->buffer.plane_count = 1;
		l->buffer.fence = -1;
	}
	if (head_lost(t)) {
		layers_fill(layers, 2, MDP_LOST_COLOR); // (only Monado's own frames: no app yet)
	}
	struct mdp_layer_commit c;
	memset(&c, 0, sizeof(c));
	c.version = MDP_COMMIT_VERSION_1_0;
	c.commit_v1.input_layers = layers;
	c.commit_v1.input_layer_cnt = 2;
	c.commit_v1.release_fence = -1;
	c.commit_v1.retire_fence = -1;
	// Only one committer at a time, and never ours while the layer's frames are on the panels (the pipes'
	// geometry changes between the two, mdss refuses a commit that races with the other's)
	os_thread_helper_lock(&t->vsync_thread);
	bool layer_owns = t->direct.client_fd >= 0 || os_monotonic_get_ns() - t->direct.left_ns < 300 * U_TIME_1MS_IN_NS;
	int ret = layer_owns ? 0 : ioctl(t->fb_fd, MSMFB_ATOMIC_COMMIT, &c);
	int err = errno;
	os_thread_helper_unlock(&t->vsync_thread);
	if (layer_owns) {
		return VK_SUCCESS;
	}
	if (ret < 0) {
		COMP_ERROR(ct->c, "mdp: MSMFB_ATOMIC_COMMIT: %s (layer errors %d %d)", strerror(err), layers[0].error_code,
		           layers[1].error_code);
		return VK_ERROR_SURFACE_LOST_KHR;
	}
	close_fd(&c.commit_v1.retire_fence);
	close_fd(&t->release_fence[index]);
	t->release_fence[index] = c.commit_v1.release_fence;
	return VK_SUCCESS;
}

static VkResult
target_wait_for_present(struct comp_target *ct, time_duration_ns timeout_ns)
{
	return VK_ERROR_EXTENSION_NOT_PRESENT;
}

static void
target_flush(struct comp_target *ct)
{}

static void
target_calc_frame_pacing(struct comp_target *ct,
                         int64_t *out_frame_id,
                         int64_t *out_wake_up_time_ns,
                         int64_t *out_desired_present_time_ns,
                         int64_t *out_present_slop_ns,
                         int64_t *out_predicted_display_time_ns)
{
	struct mdp_target *t = mdpt(ct);
	int64_t now = os_monotonic_get_ns();
	bool worn;
	int64_t vsync = get_last_vsync(t, &worn);
	if (vsync <= 0) {
		vsync = now;
	}
	// The panels stop sending vsyncs once off: the last one is extrapolated.
	int64_t period = worn ? MDP_PERIOD_NS : MDP_IDLE_PERIOD_NS;

	// First vsync that leaves the compositor its render budget, and never the
	// same one twice.
	int64_t target = vsync + MDP_PERIOD_NS;
	while (target < now + MDP_RENDER_BUDGET_NS || target <= t->last_display_ns) {
		target += period;
	}
	t->last_display_ns = target;

	*out_frame_id = ++t->frame_id;
	*out_wake_up_time_ns = target - MDP_RENDER_BUDGET_NS;
	*out_desired_present_time_ns = target;
	*out_present_slop_ns = U_TIME_HALF_MS_IN_NS;
	// The commit is latched at that vsync and scanned out during the next period.
	*out_predicted_display_time_ns = target + MDP_PERIOD_NS / 2;
}

static void
target_mark_timing_point(struct comp_target *ct, enum comp_target_timing_point point, int64_t frame_id, int64_t when_ns)
{}

static VkResult
target_update_timings(struct comp_target *ct)
{
	return VK_SUCCESS;
}

static void
target_info_gpu(struct comp_target *ct, int64_t frame_id, int64_t gpu_start_ns, int64_t gpu_end_ns, int64_t when_ns)
{}

static VkResult
target_queue_supports_present(struct comp_target *ct, struct vk_bundle_queue *queue, VkBool32 *out_supported)
{
	*out_supported = VK_TRUE;
	return VK_SUCCESS;
}

static void
target_set_title(struct comp_target *ct, const char *title)
{}

static bool
target_is_shared_presentable_image(struct comp_target *ct)
{
	return false;
}

static void
target_destroy(struct comp_target *ct)
{
	struct mdp_target *t = mdpt(ct);
	direct_destroy(t);
	os_thread_helper_destroy(&t->vsync_thread);
	if (t->has_init_vulkan) {
		free_images(t);
	}
	if (t->fb_fd >= 0) {
		unsigned int off = 0;
		ioctl(t->fb_fd, MSMFB_OVERLAY_VSYNC_CTRL, &off);
		take_splash_locked(t, false); // q1splash must not commit on the panels blanked here
		t->unblanked = true; // force: also blank what an earlier process left on
		set_panels_locked(t, false);
		if (t->dark) {
			panels_power_down_locked(t); // not left powered by a Monado that is gone
		}
	}
	close_fd(&t->prox_fd);
	close_fd(&t->vsync_fd);
	close_fd(&t->fb_fd);
	free(t);
}


/*
 *
 * Factory.
 *
 */

static bool
factory_detect(const struct comp_target_factory *ctf, struct comp_compositor *c)
{
	return access("/dev/syncboss0", F_OK) == 0 && access("/sys/class/graphics/fb0/vsync_event", R_OK) == 0;
}

static bool
factory_create_target(const struct comp_target_factory *ctf, struct comp_compositor *c, struct comp_target **out_ct)
{
	void *nw = android_dlopen("libnativewindow.so", RTLD_NOW);
	void *get_handle = nw != NULL ? android_dlsym(nw, "AHardwareBuffer_getNativeHandle") : NULL;
	if (get_handle == NULL) {
		COMP_ERROR(c, "mdp: no AHardwareBuffer_getNativeHandle in libnativewindow.so");
		return false;
	}

	load_panel_calibration();
	mdp_files_start();
	struct mdp_target *t = U_TYPED_CALLOC(struct mdp_target);
	t->fb_fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	t->vsync_fd = open("/sys/class/graphics/fb0/vsync_event", O_RDONLY | O_CLOEXEC);
	for (uint32_t i = 0; i < MDP_IMAGES; i++) {
		t->buffer_fd[i] = -1;
		t->release_fence[i] = -1;
	}
	if (t->fb_fd < 0 || t->vsync_fd < 0) {
		COMP_ERROR(c, "mdp: cannot open /dev/fb0 or its vsync_event: %s", strerror(errno));
		close_fd(&t->fb_fd);
		close_fd(&t->vsync_fd);
		free(t);
		return false;
	}
	*(void **)&t->get_native_handle = get_handle;
	direct_init(t, nw);

	// Shown until the sensor says otherwise: its first state comes right after opening.
	t->worn = true;
	t->prox_worn = true;
	t->prox_covered = true;
	unlink(MDP_UNWORN); // worn until the sensor says otherwise
	t->prox_fd = -1;
	const char *ignore = getenv("QUEST1_IGNORE_PROX");
	if (ignore == NULL || strcmp(ignore, "1") != 0) {
		t->prox_fd = open("/dev/syncboss_powerstate0", O_RDONLY | O_CLOEXEC | O_NONBLOCK);
		if (t->prox_fd < 0) {
			COMP_WARN(c, "mdp: no proximity sensor (%s), panels always on", strerror(errno));
		}
	}

	unsigned int on = 1;
	if (ioctl(t->fb_fd, MSMFB_OVERLAY_VSYNC_CTRL, &on) < 0) {
		COMP_WARN(c, "mdp: MSMFB_OVERLAY_VSYNC_CTRL: %s", strerror(errno));
	}
	os_thread_helper_init(&t->vsync_thread);
	os_thread_helper_start(&t->vsync_thread, vsync_thread_func, t);

	t->base.name = "mdp";
	t->base.c = c;
	t->base.init_pre_vulkan = target_init_pre_vulkan;
	t->base.init_post_vulkan = target_init_post_vulkan;
	t->base.check_ready = target_check_ready;
	t->base.create_images = target_create_images;
	t->base.has_images = target_has_images;
	t->base.free_images = target_free_images;
	t->base.acquire = target_acquire;
	t->base.present = target_present;
	t->base.wait_for_present = target_wait_for_present;
	t->base.flush = target_flush;
	t->base.calc_frame_pacing = target_calc_frame_pacing;
	t->base.mark_timing_point = target_mark_timing_point;
	t->base.update_timings = target_update_timings;
	t->base.info_gpu = target_info_gpu;
	t->base.set_title = target_set_title;
	t->base.queue_supports_present = target_queue_supports_present;
	t->base.is_shared_presentable_image = target_is_shared_presentable_image;
	t->base.destroy = target_destroy;
	t->base.wait_for_present_supported = false;
	*out_ct = &t->base;
	COMP_INFO(c, "mdp: compositor target created");
	return true;
}

static const char *mdp_device_extensions[] = {
    VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
    VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
};

const struct comp_target_factory comp_target_factory_mdp = {
    .name = "Quest 1 panels (MSM MDSS atomic commit)",
    .identifier = "mdp",
    .requires_vulkan_for_create = false,
    .is_deferred = false,
    .required_instance_version = 0,
    .required_instance_extensions = NULL,
    .required_instance_extension_count = 0,
    .optional_device_extensions = mdp_device_extensions,
    .optional_device_extension_count = ARRAY_SIZE(mdp_device_extensions),
    .detect = factory_detect,
    .create_target = factory_create_target,
};
