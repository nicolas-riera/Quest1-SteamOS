// The constellation tracker vendored from thaytan's Monado branch (NOTICE.md), compiled into the including C++ file
// (one translation unit: the driver's wmr.cpp, the tests, tools/headset-dev/wmr_replay.cpp). Include it after the
// standard headers: the vendored C files define abs/min/max macros, taken out again at the end.
#pragma once

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-function"

#include <string.h>

#include "blobwatch.h"
#include "camera_model.h"
#include "correspondence_search.h"
#include "pose_metrics.h"
#include "ransac_pnp.h"
#include "tracking/t_led_models.h"

// C in C++: malloc/calloc's void * taken as any pointer, and flags or-ed into their enums
namespace q1_constellation_c {
struct AnyPtr
{
	void *p;
	template <class T> operator T *() const { return (T *)p; }
};
//! qsort_r for platforms without it (MinGW): correspondence_search.c sorts at most MAX_BLOBS_PER_FRAME pointers
inline void QsortR(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *, void *), void *arg)
{
	char *b = (char *)base;
	char tmp[64];
	if (size > sizeof(tmp))
		return;
	for (size_t i = 1; i < n; i++) // insertion sort: stable, n small
		for (size_t j = i; j > 0 && cmp(b + (j - 1) * size, b + j * size, arg) > 0; j--) {
			memcpy(tmp, b + j * size, size);
			memcpy(b + j * size, b + (j - 1) * size, size);
			memcpy(b + (j - 1) * size, tmp, size);
		}
}

} // namespace q1_constellation_c
#define qsort_r q1_constellation_c::QsortR
#define malloc(n) (q1_constellation_c::AnyPtr{malloc(n)})
#define calloc(n, s) (q1_constellation_c::AnyPtr{calloc(n, s)})
inline pose_match_flags &operator|=(pose_match_flags &a, int b) { return a = (pose_match_flags)((int)a | b); }
inline pose_match_flags &operator&=(pose_match_flags &a, int b) { return a = (pose_match_flags)((int)a & b); }
inline correspondence_search_flags &operator|=(correspondence_search_flags &a, int b)
{
	return a = (correspondence_search_flags)((int)a | b);
}

#include "blobwatch.c"
#undef abs
#undef min
#undef max
#include "pose_metrics.c"
#include "t_led_models.c"
#undef DEBUG
#undef DUMP_FULL_DEBUG
#include "correspondence_search.c"
#undef abs
#undef DEBUG
#undef LOG
#undef malloc
#undef calloc
#undef qsort_r
#include "ransac_pnp_q1.h"

#pragma GCC diagnostic pop
