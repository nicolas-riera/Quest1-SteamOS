// test_readback_direct: when a readback may go straight into the buffer (quest1_readback.h). Host test.
#include "quest1_readback.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
	const uint64_t pitch = 7680, size = 7680 * 1080, align = 64;
	struct q1_readback r = {1920, 1080, 1920, 0, 0, 7680 * 1088};
	assert(q1_readback_direct(&r, pitch, size, align));
	r.row_length = 0; // tightly packed: the same rows
	assert(q1_readback_direct(&r, pitch, size, align));
	r.row_length = 1984; // other rows than the driver's
	assert(!q1_readback_direct(&r, pitch, size, align));
	r.row_length = 1920;
	r.offset = 32; // not where the driver takes an image
	assert(!q1_readback_direct(&r, pitch, size, align));
	r.offset = 7680 * 8; // to the last byte
	assert(q1_readback_direct(&r, pitch, size, align));
	r.offset += 64; // past the end of the memory
	assert(!q1_readback_direct(&r, pitch, size, align));
	r.offset = 7680 * 1088 + 64;
	assert(!q1_readback_direct(&r, pitch, size, align));
	r.offset = 0;
	r.image_height = 1000;
	assert(!q1_readback_direct(&r, pitch, size, align));
	puts("ok");
	return 0;
}
