// quest1_registry.h: the layer's tables of live instances and devices, which grow as needed.
//
// 2026-12-18: they were two fixed arrays of 8. vrclient, loaded into Steam's browser process, leaks one VkInstance
// each time it connects to SteamVR (it makes two and destroys one), and that process lives across SteamVR restarts.
// Once the 8 slots were taken, a new instance was not recorded, the layer's vkGetInstanceProcAddr gave NULL for every
// function it does not wrap, and vrclient called vkEnumeratePhysicalDevices through that NULL: Steam's browser
// crashed (SIGSEGV at address 0) about 25 s after the 6th SteamVR restart of a Steam session, three times that night
// (docs/steam-gpu.md).
//
// No Vulkan in here (tests/test_native.py builds test_registry.c on the PC). The caller holds its own lock.
#ifndef QUEST1_REGISTRY_H
#define QUEST1_REGISTRY_H

#include <stdlib.h>

struct q1_registry
{
	void **slot; //!< live entries and NULL holes, in no order
	int cap;
	int live;
};

/// Records p (non-NULL) in a free slot, growing the table when it is full. 0 on success, -1 when out of memory (p is
/// then not recorded and the table is unchanged).
static inline int q1_reg_add(struct q1_registry *r, void *p)
{
	for (int i = 0; i < r->cap; i++)
		if (!r->slot[i]) {
			r->slot[i] = p;
			r->live++;
			return 0;
		}
	int cap = r->cap ? r->cap * 2 : 8;
	void **s = (void **)realloc(r->slot, (size_t)cap * sizeof(*s));
	if (!s)
		return -1;
	for (int i = r->cap; i < cap; i++)
		s[i] = NULL;
	s[r->cap] = p;
	r->slot = s;
	r->cap = cap;
	r->live++;
	return 0;
}

/// Forgets p. 0 when it was recorded, -1 otherwise.
static inline int q1_reg_del(struct q1_registry *r, const void *p)
{
	for (int i = 0; i < r->cap; i++)
		if (r->slot[i] == p) {
			r->slot[i] = NULL;
			r->live--;
			return 0;
		}
	return -1;
}

/// The i-th slot (NULL for a hole), for 0 <= i < r->cap: `for (int i = 0; i < r.cap; i++) if (q1_reg_at(&r, i)) ...`
static inline void *q1_reg_at(const struct q1_registry *r, int i) { return r->slot[i]; }

#endif
