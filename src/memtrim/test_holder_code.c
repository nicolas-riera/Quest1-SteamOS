// holder_code.h on the instructions of two Steam clients.
#include "holder_code.h"

#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		int ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

int main(void)
{
	// from 0x246aac (build 1794536281) and 0x2aac7c (1797451042): adrp; mov; mov w0, #1; ldr; ldr; blr; mov x1, #12; ...
	static const uint32_t nov[] = {0xa9400801, 0xaa1403e0, 0x9406b1b0, 0xd0003b82, 0xaa1303e1, 0x52800020, 0xf9447442,
	                               0xf9400042, 0xd63f0040, 0xd2800181, 0xaa1303e0, 0x9411bcb9, 0xaa1403e0};
	static const uint32_t dec[] = {0xa9400801, 0xaa1403e0, 0x9406e118, 0xf00050e2, 0xaa1303e1, 0x52800020, 0xf942c842,
	                               0xf9400042, 0xd63f0040, 0xd2800181, 0xaa1303e0, 0x94169cc9, 0xaa1403e0};
	static uint32_t text[4096];
	CHECK("nothing in an empty text", !holder_code_find(text, 4096) && !holder_code_find(text, 3));
	memcpy(text + 1000, nov, sizeof(nov));
	CHECK("the client of 2026-11", holder_code_find(text, 4096) == text + 1012);
	memcpy(text + 1000, dec, sizeof(dec));
	CHECK("the client of 2026-12", holder_code_find(text, 4096) == text + 1012);
	CHECK("at the very end", holder_code_find(text, 1013) == text + 1012 && !holder_code_find(text, 1012));
	memcpy(text + 2000, dec, sizeof(dec));
	CHECK("twice: unknown, left alone", !holder_code_find(text, 4096));
	text[2000 + 5] = 0xd503201f;
	CHECK("a 12-byte delete after another call is not it", holder_code_find(text, 4096) == text + 1012);
	text[1009] = 0xd2800201;
	CHECK("a 16-byte delete is not it", !holder_code_find(text, 4096));
	return failed != 0;
}
