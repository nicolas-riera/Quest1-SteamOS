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

#include "quest1_black_lift.h"
#include "quest1_cpu_floor.h"
#include "quest1_frame_queue.h"
#include "quest1_frame_hold.h"
#include "quest1_refresh.h"
#include "quest1_tone.h"
#include "quest1_splash_fade.h"
#include "quest1_tick_lead.h"
#include "quest1_warp_cover.h"
#include "quest1_pose_age.h"
#include "quest1_direct_proto.h"
#include "quest1_picture.h"
#include "quest1_lens_decenter.h"
#include "quest1_warp_edge.h"
#include "quest1_warp_jump.h"
#include "quest1_page.h"
#include "quest1_spect_cache.h"
#include "quest1_spect_gpu.h"
#include "quest1_spect_pace.h"
#include "quest1_spect_pool.h"
#include "quest1_warp_soa.h"
#include "quest1_ctrls.h"
#include "quest1_page_spv.h"
#include "quest1_warp_spv.h"
#include "quest1_compose_spv.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/socket.h>
#include <sys/eventfd.h>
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
#include <sys/syscall.h>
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
//! 2026-12-23: these two and the scan-out below are shares of the period, the same lines at another rate: at 90 Hz they
//! are 0.8 times that (mdp_of_period).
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
#define MDP_TICK_LEAD_DEFAULT_MS ((float)(Q1D_TICK_LEAD_NS / 1e6))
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
//! The spectator's thread (comp_window_mdp_spect.c): after all of these, before the normal ones
#define MDP_SPECT_RT_PRIO 1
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
//! Exists from the first movie frame through the last-frame hold. We take the panels over when
//! SteamVR's layer connects (its first frame replaces that one); our own frames (black, before any app) leave
//! them alone. Whoever unlinks it, under its flock, owns the panels from then on.
#define MDP_SPLASH_HOLD "/run/quest1-splash-hold"
//! The PID of the Quest game that runs, written by encore-run (src/encore)
#define MDP_QUEST_GAME "/run/user/1000/encore-game"
//! Exists while the boot animation holds the panels and the headset is not worn: q1splash powers them down, and
//! up again with its last frame once it is gone.
#define MDP_SPLASH_OFF "/run/quest1-splash-off"
//! Time the compositor gets between waking up and the vsync that shows its frame.
#define MDP_RENDER_BUDGET_NS (15 * U_TIME_1MS_IN_NS)
#define PRIV_FLAGS_UBWC_ALIGNED 0x08000000
//! Periods a frame while the headset is not worn: apps keep running, slowly.
#define MDP_IDLE_PERIODS 8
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

//! The warp's pipelines (warp_make_pipes): as the frames are, or with the darkest levels lifted (quest1_black_lift.h)
struct warp_pipes
{
	VkPipeline warp; //!< the frame alone
	VkPipeline hud;  //!< head-locked overlays over the re-projected frame (warp_render)
	//! Steam Link VR's picture under the frame (warp_render), by [enum warp_key][0, 1 head-locked overlays, 2 an empty
	//! frame, 3 its inner cells (warp_split_inner)]
	VkPipeline comp[4][4];
	//! a frame with something drawn: its inner cells (warp_split_inner: no inset, in the picture's view), by [enum
	//! warp_key][head-locked overlays]
	VkPipeline comp_inner[4][2];
	//! the cells wholly in the inset, where it alone shows (warp_split_core), by [enum warp_key][the frame holds nothing there]
	VkPipeline comp_core[4][2];
	//! cells of a panel read from its own texture (quest1_page_spv.h), by [nothing, a picture, a keyed picture, one with its key taken out
	//! under it][enum warp_page_pipe]
#define WARP_PAGE_PIPES 12
	VkPipeline page[WARP_PAGE_PIPES / 3][3];
	VkPipeline ctrls; //!< the controllers and their laser over all of it (quest1_ctrls.h)
};

enum warp_key
{
	WARP_KEY_NONE = 0,
	WARP_KEYED = 1,     //!< the picture holds the PC's key colour
	WARP_KEY_BAKED = 2, //!< ... it was taken out as it was copied: premultiplied, with an alpha (q1d_stream's `baked`)
	WARP_KEY_PLAIN = 3, //!< ... with no colour work asked for and the room view apart: the short way of quest1_compose_spv.h
};

enum warp_page_pipe
{
	WARP_PAGE_IN = 0,   //!< wholly in its rectangle
	WARP_PAGE_FREE = 1, //!< ... where the frame holds nothing over it
	WARP_PAGE_EDGE = 2, //!< across its rectangle's edge
};

//! A panel's texture (Q1D_PAGE), read by the warp where the frame leaves the panel out
struct direct_page
{
	struct q1d_tex tex; //!< id 0: none
	uint32_t w, h;
	int fd;             //!< its memory, until it is imported; -1
	int spect_fd;       //!< ... and for the spectator's device
	VkImage image;
	VkDeviceMemory mem;
	VkImageView view[2]; //!< its full size and, if there is one, its half-size level (q1_page_level)
	bool failed;
};

//! What could not be made is asked for again after this long: with the memory short for a moment as SteamVR starts, the warp was off until
//! SteamVR's next start, and the PC's view of the headset until Monado's (2026-12-24, by reading).
#define MDP_AGAIN_NS (3 * (int64_t)U_TIME_1S_IN_NS)

//! Objects of the warp pass (see warp_init).
struct direct_vk
{
	bool ready;
	int64_t failed_ns; //!< when making them failed, 0: not (tried again after MDP_AGAIN_NS)
	VkRenderPass rp;
	VkSampler sampler;
	VkDescriptorSetLayout dsl;
	VkPipelineLayout pl;
	struct warp_pipes pipes[2]; //!< [1]: the darkest levels lifted, made when first asked for (warp_lift_ready)
	bool lift_made, lift_failed;
	VkDescriptorSetLayout hud_dsl; //!< the frame and its head-locked overlays
	VkPipelineLayout hud_pl;
	VkSampler hud_sampler;  //!< transparent border
	uint32_t hud_mesh[2];   //!< the render's size that the head-locked overlays' meshes (no rotation) in the vertex buffer were made for; 0: none yet
	//! The same meshes in plain memory, for warp_hud_scissor: the vertex buffer's mapping is write-combined, and
	//! reading them there took 5-7 ms of CPU a vsync (the warp then missed its vsync about once in four, 2026-11-13)
	struct q1_soa *hud_cpu;
	//! Steam Link VR's picture under the frame (warp_render): one set per half (the frame, the picture, the head-locked
	//! overlays: written for each warp, which waits for the GPU)
	VkDescriptorSetLayout comp_dsl;
	VkPipelineLayout comp_pl;
	VkDescriptorSet comp_set[2];
	VkDescriptorSet page_set[2]; //!< the same layout for the cells of a panel (Q1D_PAGE), its texture in the third place
	VkPipelineLayout page_pl;
	VkSampler comp_sampler; //!< the picture's: clamped to its edge (the shader blacks out what lies outside its view)
	VkDescriptorPool dpool;
	VkBuffer vbuf, ibuf;
	VkDeviceMemory vmem, imem;
	float *vptr;
	uint32_t nidx;
	//! the index buffer's mapping: room for nidx indices for each half's cells that show anything (warp_split), nlist[h] of them at nidx * h. The first
	//! ncull[h] are drawn from the frame's buffer and the picture under it alone
	uint16_t *iptr;
	uint32_t nlist[2], ncull[2];
	//! after those, the cells that show a panel read from its own texture (q1_page_split): across its edge, in it, of which the
	//! last `page_free` where the frame holds nothing
	uint32_t page_edge[2], page_in[2], page_free[2];
	float page_density[2]; //!< the panel's texels for each pixel of the panels, by half (q1_soa_density)
	uint32_t page_level;   //!< the level of its texture read (q1_page_level)
	uint32_t ncore[2];  //!< after the inner ones: those wholly in the sharp inset (warp_split_core), of them first ncfree where the frame holds nothing
	uint32_t ncfree[2];
	uint32_t nfree[2];  //!< the first of the inner ones: where the frame holds nothing over the picture (q1_cover_split)
	uint32_t ninner[2]; //!< the first of those: the inner cells (warp_split_inner), drawn with an INNER variant
	VkCommandPool cpool;
	VkCommandBuffer cmd;
	VkFence fence;
	VkPipelineLayout ctrls_pl;
	uint32_t nctrls[2];     //!< the cells that show some of the controllers, from nidx * (2 + h) in the index buffer
	VkSemaphore ctrls_done; //!< as pic_done, for the controllers' picture (mdp_direct::ctrls)
	VkSemaphore pic_done; //!< waited for by a warp whose picture the GPU may still be drawing (mdp_direct::pic_fence), or none
	bool pending; //!< submitted with `fence`, and not finished when last looked at (warp_settle)
	VkQueryPool qp;
};

//! A buffer the spectator's picture reads: the thread has a reference on it (comp_window_mdp_spect.c)
struct spect_ref
{
	AHardwareBuffer *ahb; //!< NULL: none
	uint32_t w, h;
};

//! What the vsync thread asks the "Quest1 spect" thread to draw
struct spect_request
{
	struct spect_params params;
	struct spect_ref src[SPECT_SOURCES]; //!< (SPECT_PAGE is the panel below)
	bool swap_rb;                        //!< the layer's buffers hold B, G, R, A
	bool keyed, baked, empty;
	int hud_rect[4];
	struct q1d_page_half page; //!< a panel left out of the frame, and its texture; page_tex.id 0: none
	struct q1d_tex page_tex;
	uint32_t page_w, page_h;
	int page_fd; //!< its memory, for the first time; -1
	struct spect_ref ctrls;    //!< the controllers' picture over all of it
	float ctrls_map[3][4];     //!< an output pixel's place in it, and its rows of this eye (spect_draw)
	float ctrls_rows[2];
	int ctrls_rect[4];
};

//! The images of buffers read before, on the spectator's device: four frames, the pictures under them, the overlays over them, panels
#define SPECT_CACHED 23
struct spect_cached
{
	AHardwareBuffer *ahb;
	uint32_t page; //!< or a panel's texture, by its id
	struct spect_image img;
	int64_t used_ns;
};

//! A buffer the video encoder reads
struct spect_given
{
	AHardwareBuffer *ahb;
	struct spect_image img;
};

//! The pictures in a file, for who is not the encoder
struct spect_file
{
	struct spect_image target;
	VkBuffer buf; //!< copied here for the CPU (cached memory)
	VkDeviceMemory mem;
	uint8_t *map;
	bool invalidate; //!< before the CPU reads it
	uint8_t *shm;
	size_t size;
};

struct spect_stats
{
	int64_t since, took;
	double gpu_ms;
	uint32_t n;
};

enum spect_state
{
	SPECT_IDLE = 0, //!< the request is the vsync thread's to fill in
	SPECT_ASKED,    //!< the spectator's thread draws it
};

//! Remote Play spectator (comp_window_mdp_spect.c)
struct direct_spect
{
	pthread_t thread;
	bool running;
	int wake_fd, listen_fd;
	// atomic
	int quit;
	int state;       //!< enum spect_state
	int ready;       //!< there is a device, and a buffer for the next picture
	int hold;        //!< 1 + the layer's image that is read, 0 none: not given back until then
	int hold_ctrls;  //!< ... and the one of the controllers' picture (mdp_direct::ctrls)
	int hold_pic;    //!< ... and the stream buffer of a picture that came by itself (mdp_direct::picture)
	int forget;      //!< the layer is gone: its buffers with it
	int page_failed; //!< panels cannot be read: vrcompositor draws them while the spectator runs
	int64_t want_ns; //!< the last vsync that wanted pictures

	struct spect_request req;
	// the vsync thread's
	struct spect_pace pace;
	int64_t woken_ns;
	// the spectator's thread's
	struct spect_gpu gpu;
	int64_t failed_ns; //!< as direct_vk's
	int64_t first_ns;  //!< since when pictures are wanted, 0 not
	struct spect_pool pool;
	struct spect_given given[SPECT_POOL];
	struct spect_cached cache[SPECT_CACHED];
	struct spect_file file;
	struct spect_stats stats;
};

struct mdp_direct_stats
{
	int64_t since_ns;
	uint32_t warp_commits, fresh_warped, raw_commits, no_set, angle_n, skipped;
	uint32_t wild; //!< frames shown as rendered: delta a jump of the tracking (quest1_warp_jump.h)
	double gpu_ms_sum, gpu_ms_max, cpu_ms_sum, angle_sum, angle_max;
	double mesh_ms_sum, wait_ms_sum, commit_ms_sum;
	double ax_sum, ay_sum, az_sum; //!< |delta| about the head's x / y / z axes (deg)
	double oe_sum, oe_max;         //!< how far each new o estimate is from the running o (deg)
	uint32_t oe_n;
	double age_ms_sum, age_ms_min, age_ms_max; //!< new frames: display time - the time their pose was predicted for
	uint32_t age_n;
	uint32_t age_early, age_late; //!< ... of those, half a period and more before that time, and after it
	uint32_t waited; //!< ticks that a frame waited at for its own vsync (quest1_frame_hold.h)
	uint32_t late;      //!< commits that returned after the next vsync: that vsync showed the previous image again
	uint32_t late_skips; //!< ticks without a commit after one that waited in the kernel and came late (commit_late)
	uint32_t gaps;      //!< vsync events never seen (the thread woke more than a period late)
	double wake_ms_max; //!< vsync event -> this thread running
	uint32_t received;   //!< frames of the layer received
	uint32_t hud;        //!< of them, with head-locked overlays apart (Q1D_FRAME's hud)
	uint32_t composed;   //!< of them, with Steam Link VR's picture to put under them (Q1D_FRAME's stream)
	uint32_t superseded; //!< frames replaced by a newer one before a tick took them: never on the panels
	uint32_t queued;     //!< ticks that showed `pend`, a frame a newer one had come after
	uint32_t pictures, pic_over; //!< Steam Link VR's pictures that came by themselves (Q1D_PICTURE) and were shown; those a newer one replaced before
	uint32_t pic_gpu_waits;      //!< warps that waited on the GPU for their picture's copy
	double pic_wait_ms_sum;      //!< from their coming to the tick that took them
	uint32_t ctrls, ctrls_old, ctrls_over; //!< the controllers' pictures: new ones shown, ticks that showed one again, never shown
	uint32_t ctrls_moved;        //!< of the new ones, those with a hand elsewhere than in the one before
	double ctrls_wait_ms_sum;    //!< as pic_wait_ms_sum
	uint32_t caught_up;  //!< of the superseded: `pend` skipped so that the frames after it are not late (queue)
	//! when the frames came, in 2 ms steps after the last tick (7 buckets; fewer are used at the higher rates): a frame that comes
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
	struct direct_page page[Q1D_PAGES];
	//! Steam Link VR's newest picture, that came by itself (Q1D_PICTURE; quest1_picture.h): under every frame that is `live`
	struct direct_picture
	{
		bool valid;
		bool fresh; //!< not taken by a tick yet
		uint32_t buf, baked;
		int fence; //!< its copy's sync file, -1: done
		int64_t came_ns;
		struct
		{
			float uv[4], inside[4], place[4], tile[4], clip[12];
		} half[2];
	} picture;
	//! The one before it that no tick has shown yet, if there is one: they come close to the tick when the GPU is full, now before it, now after, two in a
	//! period and none in the next. As vrcompositor's frames (`pend`, quest1_frame_queue.h)
	struct direct_picture pic_wait;
	struct q1_frame_queue pic_queue;
	uint32_t pic_held; //!< the stream buffers that such pictures came in and that the layer has not got back, a bit each
	int pic_fence;     //!< the copy's of the picture that the warps read now, -1: done
	int pic_read[2];   //!< those the last two warps read, -1 none: the GPU may not be done with them
	//! The newest picture of the controllers and their laser (Q1D_CTRLS; quest1_ctrls.h), over every frame that leaves them out
	struct direct_ctrls
	{
		bool valid;
		bool fresh; //!< not taken by a tick yet
		bool moved; //!< a hand is elsewhere than in the one before
		uint32_t buf;
		int fence; //!< its sync file, -1: done
		int64_t came_ns;
		float q[4]; //!< how the head was turned that they were drawn for (LOCAL)
		uint64_t cells[2][Q1D_CELL_ROWS];
	} ctrls;
	bool ctrls_show;   //!< this tick's frame has them over it
	int ctrls_read[2]; //!< the buffers that the last two warps read them from, -1 none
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
		int64_t first_ns; //!< when the tick after it came would have it on the panels (0: not known)
		float q[4];
		bool pose_valid;
		int hud;             //!< the set of `hud` holding its head-locked overlays, -1 when they are in the frame
		uint32_t hud_halves; //!< bit h: half h has some
		float hud_rect[2][4]; //!< where in each half's buffer (u0, v0, u1, v1)
		struct q1d_stream stream; //!< Steam Link VR's picture under the frame (buf -1: none)
		struct q1d_page page;     //!< the panel left out of it (place 0: none)
		bool ctrls;               //!< the controllers are left out of it
	} latest_frame;
	bool fresh;        //!< `latest` was not on the panels yet
	bool need_refresh; //!< the panels came back on: show the latest frame again
	bool lost_now;     //!< the head is not tracked at this tick: commits show MDP_LOST_COLOR (head_lost)
	bool lost_shown;   //!< ... and the panels show it
	float lift;        //!< the lift of the darkest levels for this tick (q1_black_lift), 0 none
	float lift_shown;  //!< ... and of the warp on the panels

	//! A frame not on the panels yet when a newer one came (`latest` was still fresh): the next tick shows it, the one
	//! after shows the newer one. vrcompositor needs ~13.2 ms of a 13.9 ms period for a frame: when its frames come
	//! close to our tick, one can land just before it and the next just after the one after, two in a period and none
	//! in the next. Showing only the newest skipped the first and showed the second twice: a jump each time, in bursts
	//! (2026-11-09). A frame of delay instead, until vrcompositor misses a vsync and the queue empties without a
	//! repeat, or until the waiting one is skipped, at once when late frames are rare (quest1_frame_queue.h). At most
	//! one frame waits (a third one in a period skips the oldest). -1 none.
	int pend;
	struct q1_frame_queue queue;
	struct q1_pose_age pose_age; //!< what driver_quest1 is told of the frames' delay
	struct direct_frame pend_frame;
	//! The frame on the panels while the one after it waits for its own vsync (quest1_frame_hold.h), -1 none: the layer gets it back after that
	int keep;
	struct direct_frame keep_frame;
	struct q1_frame_hold hold;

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
		uint32_t hz; //!< the rate scan_ms and display_delay_ms are for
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
	bool alone;             //!< the frame shown last is Steam Link VR's picture and nothing else
	uint32_t alone_n;       //!< for how many vsyncs (quest1_tick_lead.h)
	int64_t tick_offset_ns; //!< how long after its vsync the vsync thread meant to tick (the lead's sleep); less than 0: before it
	int64_t early_until_ns; //!< the ticks come early until then (q1_tick_early)
	int64_t tick_took_ns;   //!< from the last tick to its commit's end, less the commit's wait in the kernel; 0: no commit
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
	int64_t fade_ns; //!< since when the brightness comes up after the boot logo, 0: it does not. Protected by vsync_thread's mutex.
	bool fade_dark;  //!< ... it is held black until the panels run at SteamVR's rate; fade_ns is then the takeover. Same.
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


//! The panels' textures the warp can read (q1d_vsync::pages), set by warp_pages
static uint32_t mdp_pages[Q1D_PAGES];
//! The warp can show the controllers' picture (q1d_vsync::ctrls)
static uint32_t mdp_ctrls;
//! q1d_vsync::warp_us and late
static uint32_t mdp_warp_us, mdp_late;

#include "comp_window_mdp_refresh.c"
#include "comp_window_mdp_panels.c"
#include "comp_window_mdp_direct.c"
#include "comp_window_mdp_warp.c"
#include "comp_window_mdp_warp_render.c"
#include "comp_window_mdp_spect.c"
#include "comp_window_mdp_tick.c"

/*
 *
 * Vsync.
 *
 */

//! The vsync thread's publication of the panels' real vsync (struct q1d_vsync, read by the layer of vrcompositor and by
//! driver_quest1).
struct vsync_pub
{
	struct q1d_vsync *page; //!< NULL until mapped
	bool failed;            //!< mapping it failed (logged once)
	uint32_t seq;
	struct q1_vsync_est est; //!< the rate and its period, as measured
	uint64_t count;          //!< vsyncs so far (q1d_vsync::count)
};

//! The rates the panels take, as the files thread has them now, and the panels' textures
static void
vsync_page_rates(struct vsync_pub *v)
{
	for (int i = 0; i < Q1D_PAGES; i++) {
		__atomic_store_n(&v->page->pages[i], __atomic_load_n(&mdp_pages[i], __ATOMIC_RELAXED), __ATOMIC_RELAXED);
	}
	__atomic_store_n(&v->page->shown_us, (uint32_t)(mdp_of_period(MDP_DISPLAY_DELAY_DEFAULT_MS) * 1e3f), __ATOMIC_RELAXED);
	__atomic_store_n(&v->page->warp_us, __atomic_load_n(&mdp_warp_us, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
	__atomic_store_n(&v->page->late, __atomic_load_n(&mdp_late, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
	__atomic_store_n(&v->page->ctrls, __atomic_load_n(&mdp_ctrls, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
	for (int i = 0; i < Q1D_RATES; i++) {
		__atomic_store_n(&v->page->rates[i], __atomic_load_n(&mdp_refresh.rates[i], __ATOMIC_RELAXED), __ATOMIC_RELAXED);
	}
}

//! Maps the page, if it is not yet, with the rates the panels take: driver_quest1 and the layer read those as SteamVR
//! starts, maybe before the first vsync.
static bool
vsync_page(struct vsync_pub *v)
{
	if (v->page == NULL) {
		if (v->failed) {
			return false;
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
			return false;
		}
		v->page = p;
		v->seq = __atomic_load_n(&v->page->seq, __ATOMIC_RELAXED) & ~1u;
		v->count = __atomic_load_n(&v->page->count, __ATOMIC_RELAXED); // goes on from the last run's
		// the last run's estimate when there is one: driver_quest1 reads it at once for SteamVR's display frequency
		q1_vsync_start(&v->est, __atomic_load_n(&mdp_refresh.hz, __ATOMIC_RELAXED),
		               __atomic_load_n(&v->page->period_ns, __ATOMIC_RELAXED));
		__atomic_store_n(&v->page->period_ns, (int64_t)v->est.period, __ATOMIC_RELAXED);
		__atomic_store_n(&v->page->hz, v->est.hz, __ATOMIC_RELAXED);
		vsync_page_rates(v);
	}
	return true;
}

static void
vsync_publish(struct vsync_pub *v, int64_t ts, int64_t lead_ns)
{
	if (!vsync_page(v)) {
		return;
	}
	const uint32_t hz = v->est.hz;
	v->count += q1_vsync_add(&v->est, ts, mdp_refresh.r.rates);
	if (v->est.hz != hz) {
		U_LOG_W("mdp: refresh rate: the panels run at %.2f Hz", 1e9 / v->est.period);
		__atomic_store_n(&mdp_refresh.hz, v->est.hz, __ATOMIC_RELAXED);
	}
	__atomic_store_n(&v->page->seq, v->seq + 1, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	__atomic_store_n(&v->page->vsync_ns, ts, __ATOMIC_RELAXED);
	__atomic_store_n(&v->page->period_ns, (int64_t)llround(v->est.period), __ATOMIC_RELAXED);
	__atomic_store_n(&v->page->count, v->count, __ATOMIC_RELAXED);
	__atomic_store_n(&v->page->lead_us, (uint32_t)(lead_ns / 1000), __ATOMIC_RELAXED);
	__atomic_store_n(&v->page->hz, v->est.hz, __ATOMIC_RELAXED);
	vsync_page_rates(v);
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

static void
vsync_sleep_until(int64_t ns)
{
	struct timespec w = {(time_t)(ns / U_TIME_1S_IN_NS), (long)(ns % U_TIME_1S_IN_NS)};
	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &w, NULL) == EINTR) {
	}
}

static void *
vsync_thread_func(void *ptr)
{
	struct mdp_target *t = ptr;
	os_thread_helper_name(&t->vsync_thread, "Quest1 vsync");
	struct vsync_pub pub = {0};
	int64_t lead_ns = Q1D_TICK_LEAD_NS;
	int64_t ticked = 0; //!< the vsync the last tick was for
	bool early = false;
	vsync_page(&pub);

	// Each vsync this thread warps and commits the next image within one period, 13.9 ms at 72 Hz. As a normal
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
		if (poll(p, 2 + nfences, !t->unblanked && streaming_unworn() ? (int)(mdp_period_ns() / U_TIME_1MS_IN_NS) + 1 : 100) > 0 && p[0].revents != 0) {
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
			lead_ns = q1_tick_lead(&t->direct.alone_n, t->direct.alone, mdp_period_ns());
			if (t->direct.knobs.lead_ms != MDP_TICK_LEAD_DEFAULT_MS) {
				lead_ns = (int64_t)(t->direct.knobs.lead_ms * 1e6);
			}
			const bool was = early;
			early = q1_tick_early(&t->direct.early_until_ns, t->direct.tick_took_ns, lead_ns, mdp_period_ns(), os_monotonic_get_ns());
			if (early) {
				lead_ns = mdp_period_ns() + Q1_TICK_EARLY_NS;
			}
			static unsigned logged;
			if (early != was && logged++ < 40) {
				U_LOG_W("mdp: direct: the ticks come %s (a warp's commit took %.2f ms from its tick)", early ? "early" : "after the vsync again",
				        (double)t->direct.tick_took_ns / 1e6);
			}
			vsync_publish(&pub, ts, lead_ns);
		}
		os_thread_helper_lock(&t->vsync_thread);
		if (ts > 0) {
			t->last_vsync_ns = ts;
		}
		if (__atomic_load_n(&mdp_refresh.repower, __ATOMIC_ACQUIRE) != 0) {
			panels_repower_locked(t);
			__atomic_store_n(&mdp_refresh.repower, 0, __ATOMIC_RELEASE);
		}
		__atomic_store_n(&mdp_refresh.on, t->unblanked, __ATOMIC_RELAXED);
		__atomic_store_n(&mdp_refresh.worn, t->worn, __ATOMIC_RELAXED);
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
			const int64_t period = mdp_period_ns();
			if (lead_ns > 0 && lead_ns < period - 800000) {
				int64_t wake = ts + period - lead_ns;
				if (wake > os_monotonic_get_ns()) {
					vsync_sleep_until(wake);
				}
				t->direct.tick_offset_ns = wake - ts;
			}
		}
		if (ts <= 0 || ts - ticked > mdp_period_ns() / 2) { // (not ticked for early, below)
			direct_tick(t, ts);
			ticked = ts > 0 ? ts : ticked;
		}
		if (ts > 0 && early && t->direct.client_fd >= 0 && t->unblanked) {
			// the next vsync's tick, before that vsync comes. The buffers that this one freed are looked at first
			const int64_t next = ts + mdp_period_ns(), wake = next - Q1_TICK_EARLY_NS;
			if (wake > os_monotonic_get_ns()) {
				vsync_sleep_until(wake);
			}
			nfences = direct_collect_fences(t, p + 2, 2 * DIRECT_COMMITS);
			if (nfences > 0 && poll(p + 2, nfences, 0) > 0) {
				direct_handle_fences(t, p + 2, nfences);
			}
			t->direct.tick_offset_ns = -Q1_TICK_EARLY_NS;
			direct_tick(t, next);
			ticked = next;
		}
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

//! The GPU contexts this thread makes from now on with a high priority go to the top ring (`on`), above everybody's: Meta's own addition to
//! kgsl (IOCTL_KGSL_ALLOW_TID_MAXIMUM_PRIORITY), made for the warp. Vulkan's highest priority that the driver gives (HIGH) is the ring
//! below, which vrcompositor has since 2026-12-24 (src/vklayer-steamvr/quest1_gpu_ring.h).
static void
gpu_top_ring(bool on)
{
	const int fd = open("/dev/kgsl-3d0", O_RDWR | O_CLOEXEC);
	const int32_t tid = on ? (int32_t)syscall(SYS_gettid) : -1;
	if (fd < 0 || ioctl(fd, _IOW(0x09, 0x57, int32_t), &tid) != 0) {
		U_LOG_W("mdp: no top GPU ring for the warp (%s): next to vrcompositor", strerror(errno));
	}
	if (fd >= 0) {
		close(fd);
	}
}

static bool
target_init_pre_vulkan(struct comp_target *ct)
{
	gpu_top_ring(true);
	return true;
}

static bool
target_init_post_vulkan(struct comp_target *ct, uint32_t preferred_width, uint32_t preferred_height)
{
	gpu_top_ring(false);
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
	// No frame of ours: keep the panels and the GPU clock as if we were presenting. Panels that are dark, or hold the boot animation's last
	// picture, are lit by the layer's first frame (direct_tick) once the layer is connected: lit here, they were black until it came, 3.5 s
	// at a start with the headset on (2026-12-26, issue #227).
	os_thread_helper_lock(&t->vsync_thread);
	if (t->worn && (t->unblanked || t->direct.client_fd < 0)) {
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
	const int64_t vsync_period = mdp_period_ns();
	int64_t period = worn ? vsync_period : vsync_period * MDP_IDLE_PERIODS;

	// First vsync that leaves the compositor its render budget, and never the
	// same one twice.
	const int64_t after = now + MDP_RENDER_BUDGET_NS > t->last_display_ns + 1 ? now + MDP_RENDER_BUDGET_NS : t->last_display_ns + 1;
	int64_t target = q1_vsync_from(vsync + vsync_period, period, after);
	t->last_display_ns = target;

	*out_frame_id = ++t->frame_id;
	*out_wake_up_time_ns = target - MDP_RENDER_BUDGET_NS;
	*out_desired_present_time_ns = target;
	*out_present_slop_ns = U_TIME_HALF_MS_IN_NS;
	// The commit is latched at that vsync and scanned out during the next period.
	*out_predicted_display_time_ns = target + vsync_period / 2;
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
	refresh_init();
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
	spect_start(t);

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
