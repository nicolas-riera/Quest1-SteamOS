// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// Protocol between the Quest 1 Vulkan layer inside vrcompositor (src/vklayer-steamvr/quest1_scanout.c)
// and Monado's MDP target (comp_window_mdp.c): the layer hands over the gralloc buffers vrcompositor
// renders into and announces every finished frame; Monado puts them on the panels, re-projecting
// them to the head pose of the display time. SOCK_SEQPACKET on Q1D_SOCKET, one struct q1d_msg per
// packet. Both sides are built from this header.
#pragma once
#include <stdint.h>

#define Q1D_SOCKET "/run/monado/quest1_direct"
#define Q1D_MAX_IMAGES 4
//! Sets of buffers of head-locked overlays (see Q1D_BUFFER and Q1D_FRAME's `hud`): one per image, the frame's own
#define Q1D_HUD_SETS Q1D_MAX_IMAGES

enum q1d_msg_type
{
	//! layer -> Monado: describes the buffer (image `index`, half `half`); the next packet is the
	//! AHardwareBuffer itself (AHardwareBuffer_sendHandleToUnixSocket). Half 2 and 3: the head-locked overlays of
	//! half 0 and 1 in set `index` (< Q1D_HUD_SETS), the eye render's size, premultiplied alpha
	Q1D_BUFFER = 1,
	//! layer -> Monado: image `index` holds the finished frame `frame`, rendered with `pose`
	Q1D_FRAME = 2,
	//! Monado -> layer: Monado no longer reads image `index`; with half Q1D_STREAM_HALF, stream buffer `index` (a Q1D_PICTURE's)
	Q1D_RELEASE = 3,
	//! Monado -> layer: frame `frame` is on the panels (time_ns, CLOCK_MONOTONIC)
	Q1D_DISPLAYED = 4,
	//! layer -> Monado: the texture of a panel that Monado is to read itself (struct q1d_page), in place `index` (< Q1D_PAGES):
	//! `tex` says how its image was made, its memory comes with this packet (SCM_RIGHTS). No descriptor: it is gone
	Q1D_PAGE = 5,
	//! layer -> Monado: Steam Link VR's newest picture, in stream buffer `index`: where it lies is in `stream`'s `baked` and each half's `uv`, `inside`,
	//! `place`, `tile` and `clip`. With it comes a sync file (SCM_RIGHTS) when the GPU is still at it. It goes under every frame whose `stream` is `live`, from the next tick on. Monado gives the buffer back with a
	//! Q1D_RELEASE whose half is Q1D_STREAM_HALF.
	Q1D_PICTURE = 6,
	//! layer -> Monado: the controllers and their laser, drawn by the layer for the next tick into stream buffer `index` (from Q1D_CTRLS_BUFS_AT), the
	//! head turned as `pose` says; each half's `cells` are where something was drawn. A sync file comes with it as with a Q1D_PICTURE, and
	//! the buffer goes back the same way. `count` 1: a hand has moved since the last one. They go over every frame that says `ctrls` (quest1_ctrls.h)
	Q1D_CTRLS = 7,
};

//! The panels' real vsync, published by Monado's vsync thread at each one in a shared page (Q1D_VSYNC_FILE, mapped
//! read-only by the layer): the layer ticks vrcompositor's vblanks on it. The panels run at ~71.82 Hz, not 72: on a
//! 72 Hz grid of its own vrcompositor's frames drifted against Monado's tick and crossed it every ~5.5 s, and around
//! each crossing two frames came in one period and none in the next, a burst of jumps (2026-11-09).
#define Q1D_VSYNC_FILE "/run/monado/quest1_vsync"
//! Monado takes the newest frame this long before the vsync that shows it (MDP_TICK_LEAD_DEFAULT_MS, comp_window_mdp.c, where
//! the reason is), less while a stream's picture shows alone (q1d_vsync::lead_us): the layer has vrcompositor's frames ready
//! just before (quest1_vblank_phase.h)
#define Q1D_TICK_LEAD_NS 12500000

//! The rate the panels start at, by its name. They take others, AUO's 60, Samsung's more (quest1_refresh.h): the list is
//! q1d_vsync::rates
#define Q1D_HZ_BASE 72u
#define Q1D_RATES 5
//! What a period of `hz` really is: 13.924 ms at 72 (71.82 Hz), and the same 0.25 % more at any other rate (the DSI PLL
//! spreads its clock downwards by up to 0.5 %)
static inline int64_t
q1d_real_period_ns(uint32_t hz)
{
	return 13924000ll * Q1D_HZ_BASE / hz;
}
//! A period the panels can have, 104 Hz (9.64 ms) to 60 (16.71): q1d_vsync::period_ns is anything else before Monado's first vsync
static inline int
q1d_period_ok(int64_t period_ns)
{
	return period_ns > 9000000 && period_ns < 18000000;
}
//! What the rate `hz` really is, in mHz. SteamVR gets its rates from driver_quest1 and from the layer, and matches them to 0.1 Hz: both take
//! them here. Always the same: as measured, until 2026-12-25, they moved by 0.1 to 0.5 Hz in the first seconds at a rate, the driver wrote each
//! into SteamVR's setting, and vrcompositor took each for a change of rate, with a fade to black and back.
static inline uint32_t
q1d_rate_mhz(uint32_t hz)
{
	const int64_t p = q1d_real_period_ns(hz);
	return (uint32_t)((1000000000000ll + p / 2) / p);
}

//! q1d_vsync::rates from the lowest to the highest, as SteamVR's buttons and Steam's slider show them: `up`. Returns how many
static inline uint32_t
q1d_rates_up(const uint32_t rates[Q1D_RATES], uint32_t up[Q1D_RATES])
{
	uint32_t n = 0;
	for (; n < Q1D_RATES && rates[n] != 0; n++) {
		uint32_t at = n;
		for (; at > 0 && up[at - 1] > rates[n]; at--) {
			up[at] = up[at - 1];
		}
		up[at] = rates[n];
	}
	return n;
}

struct q1d_vsync
{
	uint32_t seq;      //!< odd while Monado writes: read until two equal even values frame the copy
	uint32_t lead_us;  //!< Monado's ticks come this long before a vsync now (quest1_tick_lead.h; 0: Q1D_TICK_LEAD_NS)
	int64_t vsync_ns;  //!< the last vsync, CLOCK_MONOTONIC (the MDP's vsync_event timestamp)
	int64_t period_ns; //!< the measured period
	uint64_t count;    //!< vsyncs since Monado started (missed ones counted)
	uint32_t hz;       //!< the rate the panels run at, by its name (0: an older Monado)
	//! the rates they can be asked for (q1d_msg::hz), Q1D_HZ_BASE first, then the others upwards; 0: no more. One that did not hold is
	//! taken away
	uint32_t rates[Q1D_RATES];
	//! Q1D_PAGE's textures that Monado can show, by place: q1d_msg::tex's id, 0 none. A frame leaves a page out only when its
	//! texture is there; none while the spectator's picture is made, which does not know them
	uint32_t pages[4];
	//! how long after a vsync the panels light, in their middle row, what was committed in the period before it (MDP_DISPLAY_DELAY_DEFAULT_MS)
	uint32_t shown_us;
	uint32_t warp_us; //!< the GPU's time for the last warp, and
	uint32_t late;    //!< ... the commits that came too late for their vsync since Monado started: what the layer's own pictures leave room for
	uint32_t ctrls; //!< 1: Monado can put the controllers' own picture over a frame (Q1D_CTRLS); a frame leaves them out only then
};

//! q1d_stream_half::cells: squares of Q1D_CELL pixels of the frame's buffer, 64 a row, 2048 x 2048 pixels at most
#define Q1D_CELL 32
#define Q1D_CELL_ROWS 64
#define Q1D_COVER_ALL 0xffffffffu

//! Q1D_PAGE's places
#define Q1D_PAGES 4

//! A panel of SteamVR's as one eye sees it, left out of the frame's buffer inside of `rect` for Monado to read its texture there
//! (quest1_page.h)
struct q1d_page_half
{
	float rect[4];     //!< u0, v0, u1, v1 of the frame's buffer; u1 <= u0: none in this eye
	float o[3];        //!< the eye, in the panel's space,
	float d[3][3];     //!< ... and the ray of the NDC (x, y): x * d[0] + y * d[1] + d[2]
	float radius;      //!< of the cylinder it is bent to, 0: flat
	float s[2], t[2];  //!< texture coordinates: s[0] + s[1] * the angle (flat: x), t[0] + t[1] * y
};

struct q1d_msg
{
	uint32_t type;
	uint32_t index;
	uint32_t half; //!< 0: panel at x = 0 of the display image, 1: panel at x = 1440
	uint32_t count;
	uint32_t width, height, stride_px;
	uint32_t bgra; //!< the bytes are B, G, R, A (vrcompositor writes B8G8R8A8 views)
	uint32_t ubwc;
	uint32_t pose_valid;
	uint64_t frame;
	int64_t time_ns;  //!< Q1D_FRAME: time the render pose was predicted for; Q1D_DISPLAYED: when
	float pose[4];    //!< Q1D_FRAME: render orientation x, y, z, w (OpenXR LOCAL space)
	//! Q1D_FRAME: the frame's head-locked overlays (SteamVR's HUD: the volume, the IPD) drawn apart: bits 0-7 are 1 +
	//! the set of buffers holding them (0: none, they are in the frame), bits 8 and 9 the halves that have some. They
	//! are drawn over the re-projected frame without its rotation, so they stay where they were drawn instead of
	//! moving with the frame's prediction error.
	uint32_t hud;
	//! Q1D_FRAME, with `hud`: per half, the part of its buffer the head-locked overlays may cover (u0, v0, u1, v1, in
	//! 0..1 of the buffer, row 0 first): Monado blends them only there
	float hud_rect[2][4];
	//! Q1D_FRAME: Steam Link VR's picture, for Monado to put under the frame (struct q1d_stream)
	struct q1d_stream
	{
		//! the stream buffer holding the picture (Q1D_BUFFER, half Q1D_STREAM_HALF); -1: none, the frame is all there is
		int32_t buf;
		uint32_t key;                   //!< the PC's chroma key colour (1 red ... 6 yellow), 0 none
		float key_lo, key_hi, key_min;  //!< transparent up to lo, opaque from hi; opacity floor
		float scale[3], post[3], floor_; //!< scale in linear light, after the sRGB encoding, the encoded floor
		uint32_t srgb;                  //!< the picture holds sRGB values (else linear)
		uint32_t baked;                 //!< the key is out of the picture already: premultiplied, its alpha what is left of it
		uint32_t trivial;               //!< scale and post 1, floor 0: no colour work where only one layer shows
		//! nothing was drawn into the frame's buffer (vrcompositor ran no eye pass: the dashboard closed and no
		//! overlay): the picture alone, the buffer left unread
		uint32_t empty;
		//! the picture is not this frame's own but the newest that came by itself (Q1D_PICTURE): `world` says where the frame is, the rest of the
		//! halves' places is the picture's. vrcompositor's frames and the stream's pictures then keep their own pace (quest1_live.c)
		uint32_t live;
		//! per half of the display image
		struct q1d_stream_half
		{
			//! the frame buffer's (x, y) in NDC (row 0 at y = +1), as the row (x, y, 1) times h (row-major 3x3), gives
			//! the picture's view's (x, y, w) clip coordinates (vrcompositor's re-projection of the picture)
			float h[9];
			float world[12]; //!< `live`: the frame buffer's (x, y, 1) to the world's (X, Y, Z, W) (quest1_picture.h)
			float clip[12];  //!< Q1D_PICTURE: the world to the picture's (x, y, w); h is the two together
			float uv[4];     //!< the view in the stream buffer: u0, v0, u1, v1 (clip -1..1 -> u0..u1, +1..-1 -> v0..v1)
			float inside[4]; //!< the picture outside this rectangle is black: centre u, v, half width, half height
			float place[4];  //!< the sharp inset over the view: u0, v0, u1, v1 (u1 <= u0: none)
			float tile[4];   //!< the inset, made smaller, in the buffer
			//! 1 + the buffer that holds this half's picture, when each half has its own (the surroundings of SteamVR's home,
			//! src/vklayer-steamvr/quest1_backdrop.c); 0: the one of both, `buf`
			uint32_t own_buf;
			uint32_t none;   //!< this half has no picture: its frame is all there is
			//! 1 + the buffer that holds the room view behind the keyed picture, this half's in the left or right half of it, seen
			//! as the frame is and half as large (quest1_roomview.c); 0: it is in the frame's buffer, or there is none
			uint32_t room;
			//! the cells of the frame's buffer that something was drawn into, a bit each (bit 0 at the left, row 0 at the
			//! top), and how many: the rest is empty, and Monado shows the picture there without reading the frame.
			//! Q1D_COVER_ALL: not known, anywhere
			uint32_t ncover;
			uint64_t cells[Q1D_CELL_ROWS];
		} half[2];
	} stream;
	//! Q1D_FRAME: the refresh rate vrcompositor presents for by its name, 0: it did not say
	uint32_t hz;
	//! Q1D_FRAME: the panel left out of it. `place`: 1 + its texture's (Q1D_PAGE), 0: none
	struct q1d_page
	{
		uint32_t place;
		uint32_t levels; //!< 1: the texture's half-size level is as new as its full size (quest1_page_ring.h)
		struct q1d_page_half half[2];
	} page;
	//! Q1D_PAGE: the image, for Monado to make the same one over the same memory (VkImageCreateInfo's values; the size and type of the
	//! memory). An image made another way than the one who writes it has another layout (docs/steam-gpu.md, 2026-12-15)
	struct q1d_tex
	{
		uint32_t id; //!< not 0, another one for each texture
		uint32_t format, mips, usage, flags, memory_type;
		uint64_t memory_size;
	} tex;
	//! Q1D_FRAME: the controllers and their laser are not in it: the newest Q1D_CTRLS goes over it, whatever the age of the two
	uint32_t ctrls;
};

//! Q1D_BUFFER's half for a stream buffer (index < Q1D_STREAM_BUFS): width x height, R8G8B8A8 holding the copy of a
//! Steam Link VR frame (sRGB values), which Monado puts under the frame's buffers (Q1D_FRAME's `stream`). With the
//! picture composited there, vrcompositor's distortion pass no longer runs while streaming (2026-12-04).
#define Q1D_STREAM_HALF 4
#define Q1D_STREAM_BUFS 16
//! Of them, Steam Link VR's: two that the last warps read, one that waits, the newest, one being copied into (a fifth is made only when
//! no other is free); the others are for the surroundings of SteamVR's home, two an eye (quest1_backdrop.c)
#define Q1D_LINK_BUFS 5
//! ... and from here on for the room view, one for each of the layer's images (quest1_roomview.c)
#define Q1D_ROOM_BUFS_AT 9
//! ... and from here on for the controllers and their laser (Q1D_CTRLS): one that shows, one that is drawn, a third when the spectator's picture
//! holds one. Both eyes, half 0 above half 1, each as large as the frame's buffer
#define Q1D_CTRLS_BUFS_AT 13
#define Q1D_CTRLS_BUFS 3
