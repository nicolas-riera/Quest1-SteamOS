// quest1_rate.h: the refresh rate vrcompositor asks for (docs/direct-scanout.md, "90 Hz").
//
// SteamVR's refresh rate setting reaches vrcompositor's CVulkanDisplay as a mode of the display: it takes the one whose rate is
// closest among those vkGetDisplayModePropertiesKHR gave it, and names it at each vkQueuePresentKHR in a structure of its own
// (read in 2.19.3's present, 0xc5128: sType 1000002102, pNext, the VkDisplayModeKHR). It makes no new swapchain. So the layer
// reads the mode there and says its rate to Monado with each frame (q1d_msg::hz), and Monado changes the panels' (quest1_refresh.h).
// A SteamVR that does not name one leaves them at their rate.
//
// No Vulkan calls in here: test_rate.c checks it on the PC.
#pragma once
#include <stdint.h>
#include <string.h>

#include "../monado/src/xrt/compositor/main/quest1_direct_proto.h"

#define Q1_STYPE_PRESENT_MODE 1000002102u

struct q1_present_mode_info
{
	uint32_t sType;
	const void *pNext;
	uint64_t mode;
};

//! The mode's handle in a present's pNext chain, 0: none
static inline uint64_t q1_present_mode(const void *chain)
{
	for (const struct q1_present_mode_info *p = chain; p; p = p->pNext)
		if (p->sType == Q1_STYPE_PRESENT_MODE)
			return p->mode;
	return 0;
}

//! The display's modes, one for each rate the panels take. The first is 72 Hz, and there without any word from Monado.
struct q1_modes
{
	uint32_t n;
	uint32_t hz[Q1D_RATES];  //!< by name
	uint32_t mhz[Q1D_RATES]; //!< as they are, in mHz
};

//! `rates` and `period_ns` as in Monado's page (struct q1d_vsync); an older Monado has no list, or something else there
static inline void q1_modes_make(struct q1_modes *m, const uint32_t rates[Q1D_RATES], int64_t period_ns)
{
	memset(m, 0, sizeof(*m));
	m->hz[0] = Q1D_HZ_BASE;
	m->mhz[0] = q1d_rate_mhz(Q1D_HZ_BASE, period_ns);
	m->n = 1;
	if (rates[0] != Q1D_HZ_BASE)
		return;
	// (72 first whatever the others are; those upwards, 0 ends them)
	for (int i = 1; i < Q1D_RATES && rates[i] > (i > 1 ? rates[i - 1] : 0) && rates[i] != Q1D_HZ_BASE &&
	                q1d_period_ok(q1d_real_period_ns(rates[i])); i++) {
		m->hz[m->n] = rates[i];
		m->mhz[m->n++] = q1d_rate_mhz(rates[i], period_ns);
	}
}

//! The rate of the mode a present names, by its place in the list; 0: not one of ours
static inline uint32_t q1_modes_hz(const struct q1_modes *m, uint64_t i) { return i < m->n ? m->hz[i] : 0; }

static inline uint32_t q1_modes_nearest(const struct q1_modes *m, uint32_t mhz)
{
	uint32_t best = 0, off = UINT32_MAX;
	for (uint32_t i = 0; i < m->n; i++) {
		const uint32_t d = mhz > m->mhz[i] ? mhz - m->mhz[i] : m->mhz[i] - mhz;
		if (d < off)
			off = d, best = i;
	}
	return best;
}
