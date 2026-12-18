// An NV12 import whose memory vrcompositor frees: is the same frame buffer still imported by another one?
// vrcompositor imports one of vrlink's buffers again before it frees the older import (a new stream session that keeps
// some of the buffers). While another import of the file is alive, the file stays alive through it, so what the layer
// keeps of the file (each image's own fd, by which it learns which buffer the image is; the fds vrcompositor had of it
// before the import) stays too, and goes when that last import goes (quest1_modifier_export.c qnv_free_take).
// Kept apart from the layer's tables so that tests/test_native.py can check it (test_import_twin.c).
#ifndef QUEST1_IMPORT_TWIN_H
#define QUEST1_IMPORT_TWIN_H

#include <stdbool.h>

//! Of n imports, the first live one other than `gone` whose file is `gone`'s, -1 if none. live(ctx, k): import k is
//! alive; same(ctx, a, b): imports a and b hold the same file.
static inline int q1_import_twin(unsigned n, unsigned gone, const void *ctx, bool (*live)(const void *, unsigned),
                                 bool (*same)(const void *, unsigned, unsigned))
{
	for (unsigned k = 0; k < n; k++)
		if (k != gone && live(ctx, k) && same(ctx, gone, k))
			return (int)k;
	return -1;
}

#endif
