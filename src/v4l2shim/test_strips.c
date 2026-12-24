// quest1_strips.h: the strips of a copy are the copy: every row once, from where the whole one takes it.
#include "quest1_strips.h"

#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(c) do { if (!(c)) { if (failed++ < 5) printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

// what a copy of rows s0..s1 to d0..d1 writes where: out[row] = its source's
static void copy(int s0, int s1, int d0, int d1, int *out)
{
	const int n = d1 > d0 ? d1 - d0 : d0 - d1;
	for (int i = 0; i < n; i++) {
		const int d = d1 > d0 ? d0 + i : d0 - 1 - i, s = s1 > s0 ? s0 + i : s0 - 1 - i;
		CHECK(out[d] == -1);
		out[d] = s;
	}
}

int main(void)
{
	const int hs[] = {192, 193, 200, 279, 720, 1080, 1088, 1200, 2048};
	for (unsigned k = 0; k < sizeof(hs) / sizeof(hs[0]); k++) {
		const int h = hs[k];
		for (int flip = 0; flip < 4; flip++) {
			int s0 = 0, s1 = h, d0 = 7, d1 = h + 7, whole[2100], cut[2100], a0, a1, b0, b1, n = 0, most = 0;
			if (flip & 1)
				s0 = h, s1 = 0;
			if (flip & 2)
				d0 = h + 7, d1 = 7;
			memset(whole, -1, sizeof(whole)), memset(cut, -1, sizeof(cut));
			copy(s0, s1, d0, d1, whole);
			for (int i = 0; i < Q1_STRIPS && q1_strip(s0, s1, d0, d1, i, &a0, &a1, &b0, &b1); i++, n++) {
				copy(a0, a1, b0, b1, cut);
				const int rows = b1 > b0 ? b1 - b0 : b0 - b1;
				most = rows > most ? rows : most;
			}
			CHECK(memcmp(whole, cut, sizeof(whole)) == 0 && n > 1 && most <= h / Q1_STRIPS + Q1_STRIP_ALIGN + 1);
		}
	}
	int x;
	CHECK(!q1_strip(0, 100, 0, 100, 0, &x, &x, &x, &x));   // small
	CHECK(!q1_strip(0, 1080, 0, 540, 0, &x, &x, &x, &x));  // to another size
	if (!failed)
		printf("ok\n");
	return failed != 0;
}
