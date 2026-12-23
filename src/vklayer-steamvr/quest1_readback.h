// quest1_readback: may a copy of an image into a buffer be a blit into a linear image laid over the buffer's memory
// (quest1_vkshim.c, "Readbacks of compressed images")? Only when the rows of both fall on the same bytes.
#ifndef QUEST1_READBACK_H
#define QUEST1_READBACK_H

#include <stdbool.h>
#include <stdint.h>

struct q1_readback {
	uint32_t w, h;          //!< the region copied, in pixels of 4 bytes
	uint32_t row_length;    //!< VkBufferImageCopy::bufferRowLength (0: w)
	uint32_t image_height;  //!< VkBufferImageCopy::bufferImageHeight (0: h)
	uint64_t offset;        //!< of the region's first byte in the buffer's memory
	uint64_t memory_size;   //!< of the whole allocation
};

//! `pitch`, `size`, `align`: what the driver says of a linear image of w x h
static inline bool q1_readback_direct(const struct q1_readback *r, uint64_t pitch, uint64_t size, uint64_t align)
{
	const uint64_t row = (uint64_t)(r->row_length ? r->row_length : r->w) * 4;
	return r->w && r->h && pitch == row && (!r->image_height || r->image_height >= r->h) && align &&
	       r->offset % align == 0 && r->offset <= r->memory_size && size <= r->memory_size - r->offset;
}

#endif
