// An app's wait for SteamVR to be done with a picture: which one it needs (issue #175).
// vrclient fills a ring of three textures an eye. As the app begins a frame, vrclient submits a wait, with no work of its own, for the
// value that vrcompositor signals once it is done with its first frame that shows the app's last picture, k. The app's queue stands still
// until then, and with it all the app draws: it and vrcompositor never work side by side. Beat Saber (2026-12-24, 72 Hz): a frame whose
// 7 ms of GPU work could only start 3.5 ms after vrcompositor's was too late for the next one, at each frame, so 36 pictures a second, or 24,
// with the GPU half idle.
// The picture it draws next goes in the texture of k-2. vrcompositor always shows the newest, so the end of its first frame with k-1, the
// value before, already says that nobody reads k-2 any more.
// Kept apart from the layer's queues so that tests/test_native.py can check it (test_appring.c).
#ifndef QUEST1_APPRING_H
#define QUEST1_APPRING_H

#include <stdbool.h>
#include <stdint.h>

//! The value a submission's timeline wait needs. `lone`: it waits for that one value and does nothing else; `foreign`: another process'
//! semaphore; `vrclient`: SteamVR's client library submits it. Any other wait stays as it is.
static inline uint64_t q1_app_ring_wait(uint64_t value, bool lone, bool foreign, bool vrclient)
{
	return lone && foreign && vrclient && value > 1 ? value - 1 : value;
}

#endif
