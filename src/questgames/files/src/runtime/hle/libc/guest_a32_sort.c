/* qsort and bsearch for a 32-bit game, as its own code (guest_a32.S has the rest and the why): the comparison is the game's, and from the engine each
 * one was a way there and back. Creed made the tables of its sounds with it for minutes (2026-12-28). Compiled for the game's kind of ARM; nothing here
 * may need another function, so that it can stand anywhere (tools/codegen/a32_routines.py checks it). tests/test_encore_a32.py runs it.
 * SPDX-License-Identifier: GPL-3.0-or-later */
typedef unsigned char u8;
typedef unsigned int u32;
typedef int (*Compare)(const void *, const void *);
#define INLINE static inline __attribute__((always_inline))

INLINE void swap(u8 *a, u8 *b, u32 size)
{
	if (!(((u32)a | (u32)b | size) & 3)) {
		for (; size; size -= 4, a += 4, b += 4) {
			const u32 x = *(volatile u32 *)a; /* (volatile: a loop that the compiler does not make into a call) */
			*(volatile u32 *)a = *(u32 *)b;
			*(volatile u32 *)b = x;
		}
		return;
	}
	for (; size; size--, a++, b++) {
		const u8 x = *(volatile u8 *)a;
		*(volatile u8 *)a = *b;
		*(volatile u8 *)b = x;
	}
}

/* Where halves come out badly again and again: slower, and never worse than that */
INLINE void heap_sort(u8 *base, u32 n, u32 size, Compare compare)
{
	for (u32 start = n / 2, end = n; end > 1;) {
		if (start) {
			start--;
		} else {
			end--;
			swap(base, base + end * size, size);
		}
		for (u32 root = start, child; (child = 2 * root + 1) < end; root = child) {
			if (child + 1 < end && compare(base + child * size, base + (child + 1) * size) < 0)
				child++;
			if (compare(base + root * size, base + child * size) >= 0)
				break;
			swap(base + root * size, base + child * size, size);
		}
	}
}

void qsort(void *base, u32 n, u32 size, Compare compare)
{
	struct { u8 *at; u32 n, depth; } left[32];
	u32 waiting = 0, depth = 0;
	u8 *at = base;
	if (!size)
		return;
	for (u32 k = n; k; k >>= 1)
		depth += 2;
	for (;;) {
		while (n > 12) {
			if (!depth) {
				heap_sort(at, n, size, compare);
				n = 0;
				break;
			}
			depth--;
			/* the middle one of three goes first, and is what the others are held against */
			u8 *const end = at + n * size, *const last = end - size, *const middle = at + n / 2 * size;
			if (compare(middle, at) < 0)
				swap(middle, at, size);
			if (compare(last, middle) < 0) {
				swap(last, middle, size);
				if (compare(middle, at) < 0)
					swap(middle, at, size);
			}
			swap(at, middle, size);
			u8 *i = at, *j = end;
			for (;;) {
				do i += size; while (i < end && compare(i, at) < 0);
				do j -= size; while (j > at && compare(j, at) > 0);
				if (i >= j)
					break;
				swap(i, j, size);
			}
			if (j != at)
				swap(at, j, size);
			const u32 before = (u32)(j - at) / size, after = n - before - 1;
			/* the larger half waits: never more of them than the size has bits */
			if (before > after) {
				left[waiting].at = at, left[waiting].n = before, left[waiting++].depth = depth;
				at = j + size, n = after;
			} else {
				left[waiting].at = j + size, left[waiting].n = after, left[waiting++].depth = depth;
				n = before;
			}
		}
		for (u32 k = 1; k < n; k++)
			for (u8 *p = at + k * size; p > at && compare(p - size, p) > 0; p -= size)
				swap(p - size, p, size);
		if (!waiting)
			return;
		waiting--;
		at = left[waiting].at, n = left[waiting].n, depth = left[waiting].depth;
	}
}

void *bsearch(const void *key, const void *base, u32 n, u32 size, Compare compare)
{
	const u8 *at = base;
	while (n) {
		const u8 *const middle = at + n / 2 * size;
		const int sign = compare(key, middle);
		if (!sign)
			return (void *)middle;
		if (sign > 0) {
			at = middle + size;
			n -= n / 2 + 1;
		} else {
			n /= 2;
		}
	}
	return 0;
}
