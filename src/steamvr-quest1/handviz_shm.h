// What driver_quest1 (controllers.cpp) tells q1handviz (src/q1handviz) about the tracked hands, and q1handsd
// (src/q1track) which mode it wants, in a small file on the tmpfs: written in place by the driver at its update rate.
// Plain C data, one writer; the same layout for glibc and bionic on aarch64. q1handsd makes the file (the directory
// is root's) at Q1HANDVIZ_FILE_SIZE, never smaller: the driver maps it.
#pragma once
#include <stdint.h>
#define Q1HANDVIZ_PATH "/run/q1track/handviz"
#define Q1HANDVIZ_MAGIC 0x32495648u // "HVI2" (2026-12-01: mesh skinning, the floating button, the mode request)
#define Q1HANDVIZ_FILE_SIZE 16384
struct q1handviz_hand {
	uint32_t tracked;    // the hand is the device now
	uint32_t palmFacing; // the palm faces the user: the floating button shows
	uint32_t pinch;      // thumb and index pinched
	uint32_t buttonDown; // the floating button is pressed (a system pinch)
	float rootRot[4];    // w x y z: the skeleton's root in the device's (pointer) frame
	float rootPos[3];
	float palmDev[3];    // out of the palm, skeleton frame
	float joints[24][3]; // Meta's joints, skeleton frame
	float skin[24][12];  // Meta's hand mesh skinning: bind pose -> skeleton frame, row-major 3x4 (hands.h)
	float button[3];     // the floating button's centre, skeleton frame
	uint32_t sample;     // changes with each new hand sample (q1handviz redraws then)
};
struct q1handviz_shm {
	uint32_t magic;
	volatile uint32_t seq;
	int64_t updateNs; // CLOCK_MONOTONIC
	struct q1handviz_hand hand[2];
	// the driver's mode request for q1handsd: 1 hands (the controllers are put down), 0 controllers; wantNs is
	// CLOCK_MONOTONIC of the last write (a stale request means no SteamVR: q1handsd goes back to the controllers)
	uint32_t wantHands;
	uint32_t pad;
	int64_t wantNs;
	// What the vrlink shim (src/v4l2shim/quest1_vrlink.c) sends to the PC for each hand, in Steam Link VR's hand
	// message (03 17, docs/hand-tracking.md 16): appended here (2026-12-08) so the readers of the fields above keep
	// their offsets. Written once per hand sample, under `seq` like the rest.
	struct q1handviz_link {
		uint32_t active;     // the hand is the device: its raw pose is the held controller vrlink sends
		uint32_t bits;       // 03 17's byte 0x101: 1 << 1 middle, 2 ring, 3 little finger pinch, 4 system, 5 index point
		uint32_t sample;     // changes with each hand sample
		uint32_t pad;
		float bones[31][8];  // OpenVR's hand skeleton, parent space, bone 0 the root in the raw frame: x y z 1, w x y z
		float tip[7];        // /pose/tip in the raw frame: x y z, w x y z
		float grip[7];       // /pose/grip (OpenXR's grip) in the raw frame
	} link[2];
};
#ifdef __cplusplus
static_assert(sizeof(q1handviz_shm) <= Q1HANDVIZ_FILE_SIZE, "handviz file too small");
#endif
