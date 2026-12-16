// Where steamwebhelper frees an overlay's texture holder (quest1_overlayholder.c), found by its instructions: the place
// moves with each client update (0x246ac4 in build 1794536281, 0x2aac94 in 1797451042, the same code). Plain C, tested
// by test_holder_code.c.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define HOLDER_WORDS 13 //!< from the first instruction looked at to the one the free returns to

//! Whether c[0..HOLDER_WORDS) is: mov w0, #1 (glDeleteTextures' count) within the 8 instructions before a blr; then mov
//! x1, #12; mov x0, <saved register>; bl <operator delete(void *, size_t)>; mov x0, <saved register>
static inline int holder_code_at(const uint32_t *c)
{
	if (c[9] != 0xd2800181 || (c[8] & 0xfffffc1f) != 0xd63f0000 || c[11] >> 26 != 0x25)
		return 0;
	for (int i = 10; i <= 12; i += 2) { // mov x0, x19..x28
		const uint32_t from = c[i] >> 16 & 31;
		if ((c[i] & 0xffe0ffff) != 0xaa0003e0 || from < 19 || from > 28)
			return 0;
	}
	for (int i = 0; i < 8; i++)
		if (c[i] == 0x52800020)
			return 1;
	return 0;
}

//! The instruction the holder's free returns to, or NULL: not found, or found more than once (then nothing is known)
static inline const uint32_t *holder_code_find(const uint32_t *text, size_t words)
{
	const uint32_t *found = NULL;
	for (size_t i = 0; i + HOLDER_WORDS <= words; i++)
		if (text[i + 9] == 0xd2800181 && holder_code_at(text + i)) {
			if (found)
				return NULL;
			found = text + i + 12;
		}
	return found;
}
