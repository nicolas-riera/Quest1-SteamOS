// Unit test of vk13_spirv.h: modules in SPIR-V 1.6 brought down to 1.3, looked at word by word. Exit 0: every check passed.
// (The same modules run on a driver in vk13test.c, tests/test_vk13.py; with an argument, a file is rewritten: IN OUT.)
#include <stdio.h>

#include "../vk13_spirv.h"
#include "vk13test_spv.h"

static int bad;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("line %d: %s\n", __LINE__, #c);                                                         \
			bad++;                                                                                         \
		}                                                                                                      \
	} while (0)

static int count(const uint32_t *w, uint32_t n, uint32_t op)
{
	int c = 0;
	for (uint32_t i = 5; i < n; i += w[i] >> 16) {
		if (!(w[i] >> 16)) {
			bad++;
			return -1;
		}
		c += (w[i] & 0xffff) == op;
	}
	return c;
}

#define N(a) (sizeof(a) / 4)

static int file(const char *in, const char *out)
{
	static uint32_t w[1 << 20];
	FILE *f = fopen(in, "rb");
	uint32_t n = f ? (uint32_t)fread(w, 4, N(w), f) : 0, *o = NULL, on = 0;
	const char *e = NULL;
	int r = q1spv_lower(w, n, false, &o, &on, &e);
	if (r < 0) {
		printf("%s: %s\n", in, e);
		return 1;
	}
	f = fopen(out, "wb");
	if (!f)
		return 1;
	fwrite(r ? o : w, 4, r ? on : n, f);
	fclose(f);
	free(o);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 3)
		return file(argv[1], argv[2]);
	uint32_t *o = NULL, n = 0;
	const char *e = NULL;

	// a compute shader with all of it: zeroed shared memory, LocalSizeId, select of a vector, debugPrintf
	CHECK(count(later_comp_spv, N(later_comp_spv), 331) == 1); // LocalSizeId: what the compiler wrote
	CHECK(q1spv_lower(later_comp_spv, N(later_comp_spv), false, &o, &n, &e) == 1);
	if (o) {
		CHECK(o[1] == 0x00010300 && o[3] > later_comp_spv[3]);
		CHECK(count(o, n, 331) == 0 && count(o, n, 16) == 1);  // OpExecutionMode instead
		CHECK(count(o, n, 224) == count(later_comp_spv, N(later_comp_spv), 224) + 1); // one barrier more
		CHECK(count(o, n, 62) == count(later_comp_spv, N(later_comp_spv), 62) + 1);   // and one store: the zeros
		CHECK(count(o, n, 51) == count(later_comp_spv, N(later_comp_spv), 51) + 1);   // WorkgroupSize
		for (uint32_t i = 5; i < n; i += o[i] >> 16) {
			if ((o[i] & 0xffff) == 59 && o[i + 3] == 4)
				CHECK(o[i] >> 16 == 4); // no initializer left
			if ((o[i] & 0xffff) == 11)
				CHECK(strncmp((const char *)&o[i + 2], "NonSemantic", 11) != 0);
		}
		uint32_t *again = NULL, m = 0;
		CHECK(q1spv_lower(o, n, false, &again, &m, &e) == 0 && !again); // nothing left to do
		free(o);
		o = NULL;
	}

	CHECK(count(terminate_frag_spv, N(terminate_frag_spv), 4416) == 1);
	CHECK(q1spv_lower(terminate_frag_spv, N(terminate_frag_spv), false, &o, &n, &e) == 1);
	if (o) {
		CHECK(count(o, n, 4416) == 0 && count(o, n, 252) == 1);
		free(o);
		o = NULL;
	}

	// what cannot be done says so, and what is broken is not read past its end
	CHECK(q1spv_lower(demote_frag_spv, N(demote_frag_spv), false, &o, &n, &e) == -1 && e && !o);
	// with a driver that has the extension it goes through, and a module of 1.6 names the extension it needs in 1.3
	CHECK(q1spv_lower(demote_frag_spv, N(demote_frag_spv), true, &o, &n, &e) == 0 && !o);
	CHECK(q1spv_lower(demote16_frag_spv, N(demote16_frag_spv), true, &o, &n, &e) == 1);
	if (o) {
		CHECK(count(o, n, 5380) == 1 && count(o, n, 10) == 1);
		for (uint32_t i = 5; i < n; i += o[i] >> 16)
			if ((o[i] & 0xffff) == 10)
				CHECK(!strcmp((const char *)&o[i + 1], "SPV_EXT_demote_to_helper_invocation"));
		free(o);
		o = NULL;
	}
	CHECK(q1spv_lower(tri_vert_spv, 3, false, &o, &n, &e) == -1);
	for (uint32_t cut = 5; cut < N(later_comp_spv); cut++) {
		int r = q1spv_lower(later_comp_spv, cut, false, &o, &n, &e);
		if (r == 1)
			free(o);
		o = NULL;
	}
	uint32_t w[N(later_comp_spv)];
	for (uint32_t i = 5; i < N(w); i++) { // every word damaged in turn: any answer, no crash
		memcpy(w, later_comp_spv, sizeof(w));
		w[i] = 0xffffffff;
		if (q1spv_lower(w, N(w), false, &o, &n, &e) == 1)
			free(o);
		memcpy(w, later_comp_spv, sizeof(w));
		w[i] = (w[i] & 0xffff) | 1u << 16;
		if (q1spv_lower(w, N(w), false, &o, &n, &e) == 1)
			free(o);
		o = NULL;
	}
	(void)color_frag_spv, (void)sample1_comp_spv, (void)address_comp_spv, (void)indexing_comp_spv;
	(void)scalar_comp_spv, (void)small_comp_spv;
	printf("%s\n", bad ? "failed" : "ok");
	return bad != 0;
}
