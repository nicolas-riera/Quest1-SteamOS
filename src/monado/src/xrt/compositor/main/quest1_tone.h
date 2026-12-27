// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The panels' tones, the same at every refresh rate (comp_window_mdp_panels.c; docs/direct-scanout.md "The tones at each rate").
 *
 * Samsung's panels are set at the factory for 72 Hz. The same level gives more light at 60 Hz in the dark and middle tones, less at 80
 * and 90, and at 104, on its faster link, less in the darkest and more from the middle up (issue #273, measured 2026-12-27 with a camera
 * at a lens). Red, green and blue do not move by the same, green the most: greys get a tint too.
 *
 * The display engine's last table (DSPP PGC: 1024 entries a colour, after the brightness and the colour gains, so what it is given is
 * what the panels get) is set at each change of rate: for the level of 72 Hz, the level that gives the same light at this one.
 * It costs nothing: the hardware reads it for every pixel.
 *
 * No Monado in here: test_tone.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define Q1_TONE_LEN 1024
#define Q1_TONE_KNOTS 10

//! The levels (of 255) at which the light was compared
static const float q1_tone_at[Q1_TONE_KNOTS] = {0, 14, 24, 32, 48, 72, 112, 160, 208, 255};

//! What to add to the level at each of them, of 255: red, green, blue
static const struct
{
	uint32_t hz;
	float add[3][Q1_TONE_KNOTS];
} q1_tone_rates[] = {
	{60, {{0, -1, -1, -1, -0.9f, -1, -0.6f, 0, 0, 0},
	      {0, -2, -1.8f, -1.6f, -1.4f, -1.4f, -0.9f, 0, 0, 0},
	      {0, -1.2f, -1.2f, -1, -0.9f, -0.9f, -0.6f, 0, 0, 0}}},
	{80, {{0, 1.1f, 0.9f, 0.8f, 0.6f, 0.6f, 0.7f, 0.5f, 0.3f, 0},
	      {0, 1.9f, 1.3f, 1, 0.9f, 0.8f, 0.8f, 0.6f, 0.4f, 0},
	      {0, 1.2f, 0.9f, 0.8f, 0.7f, 0.7f, 0.7f, 0.6f, 0.4f, 0}}},
	{90, {{0, 2.2f, 1.8f, 1.6f, 1.3f, 1.4f, 1.5f, 1.4f, 0.4f, 0},
	      {0, 3.5f, 2.5f, 2.1f, 1.9f, 1.8f, 1.9f, 1.6f, 0.5f, 0},
	      {0, 2.2f, 1.7f, 1.6f, 1.3f, 1.4f, 1.5f, 1.2f, 0.3f, 0}}},
	{104, {{0, 0.8f, 0.6f, 0.2f, -0.3f, -0.9f, -1.9f, -2.7f, -3.3f, -4},
	      {0, 2.8f, 1.7f, 1.2f, 0.5f, -0.3f, -1.5f, -2.6f, -3.4f, -4.2f},
	      {0, 1.1f, 0.6f, 0.3f, -0.3f, -1.1f, -2.1f, -2.8f, -3.5f, -4.2f}}},
};

//! Are these the panels it was measured on? (fb0/msm_fb_panel_info; AUO's have only 60 besides 72, and nobody measured them)
static inline bool
q1_tone_known(const char *panel_info)
{
	return strstr(panel_info, "panel_name=Dual Samsung ") != NULL;
}

//! The table for a rate: red, green, blue, 0 to 1023. False when the rate needs none (72, or one that was not measured): then
//! it is each level as it is.
static inline bool
q1_tone_table(uint32_t hz, uint32_t table[3][Q1_TONE_LEN])
{
	const float(*add)[Q1_TONE_KNOTS] = NULL;
	for (uint32_t i = 0; i < sizeof(q1_tone_rates) / sizeof(q1_tone_rates[0]); i++) {
		if (q1_tone_rates[i].hz == hz) {
			add = q1_tone_rates[i].add;
		}
	}
	for (int c = 0; c < 3; c++) {
		for (int i = 0, k = 0; i < Q1_TONE_LEN; i++) {
			const float v = (float)i * 255.0f / (Q1_TONE_LEN - 1);
			while (k < Q1_TONE_KNOTS - 2 && v > q1_tone_at[k + 1]) {
				k++;
			}
			float out = v;
			if (add != NULL) {
				const float s = (v - q1_tone_at[k]) / (q1_tone_at[k + 1] - q1_tone_at[k]);
				out += add[c][k] + s * (add[c][k + 1] - add[c][k]);
			}
			const float e = out * (Q1_TONE_LEN - 1) / 255.0f + 0.5f;
			table[c][i] = e < 0 ? 0 : e > Q1_TONE_LEN - 1 ? Q1_TONE_LEN - 1 : (uint32_t)e;
		}
	}
	return add != NULL;
}
