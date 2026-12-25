// quest1_picture_size.h: the size of a stream's picture before the first one has come (quest1_compose.c; docs/streaming.md, "The headset's frame rate
// while a stream starts").
//
// Monado puts the picture under vrcompositor's frames in buffers of the picture's size. Until the first picture of a SteamVR's life that size was "not
// known", and vrcompositor drew the frames of a stream's start the old way: Steam's page and the surroundings in both eyes, then its distortion pass over
// it all. From vrlink's connection to its first picture, 1 to 7 s, the panels got 50 to 68 new frames a second of 104 (2026-12-25, twelve first
// streams; 88 and 91 in the later ones, which had the size). So the size vrlink's pictures are expected to have is taken, and another one's buffers go
// as soon as the first picture says so.
//
// No Vulkan in here: test_picture_size.c checks it on the PC.
#pragma once
#include <stdbool.h>
#include <stdint.h>

//! vrlink's atlas for the Quest 1 identity: four 1024x1024 views
#define Q1_PICTURE_W 1024
#define Q1_PICTURE_H 4096

//! The size to make the buffers in: the last picture's, or the one expected
static inline void q1_picture_size(uint32_t last_w, uint32_t last_h, uint32_t *w, uint32_t *h)
{
	const bool known = last_w && last_h;
	*w = known ? last_w : Q1_PICTURE_W;
	*h = known ? last_h : Q1_PICTURE_H;
}

//! Whether the buffers go at the next frame rather than after 10 s without one: of another size than the picture's, and none was ever copied into them
//! (a wrong guess: neither the GPU nor Monado has anything to do with them)
static inline bool q1_picture_wrong(bool fits, bool blank) { return !fits && blank; }
