/* config_site.h's decoding, on the instructions around the IN_GAMESCOPE call of two Steam clients. */
#include "config_site.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		int ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

static uint32_t bl(int64_t from, int64_t to) { return 0x94000000u | ((uint32_t)((to - from) >> 2) & 0x3ffffff); }

static uint32_t adrp_x16(uint64_t pc, uint64_t page)
{
	const uint64_t imm = ((page >> 12) - (pc >> 12)) & 0x1fffff;
	return 0x90000010u | (uint32_t)(imm & 3) << 29 | (uint32_t)(imm >> 2) << 5;
}

int main(void)
{
	/* 2026-11: 10095f4: bl 471848; 471848: adrp x16, 2504000; ldr x17, [x16, #3888] */
	CHECK("bl, backwards", insn_bl_target(bl(0x10095f4, 0x471848), 0x10095f4) == 0x471848);
	uint32_t plt[2] = {adrp_x16(0x471848, 0x2504000), 0xf9400211u | (3888 / 8) << 10};
	CHECK("the stub's slot", insn_plt_slot(plt, 0x471848) == 0x2504f30);
	/* 2026-12: 10656c4: bl 4a67c0; 4a67c0: adrp x16, 27f4000; ldr x17, [x16, #1672] */
	CHECK("bl, the next client", insn_bl_target(bl(0x10656c4, 0x4a67c0), 0x10656c4) == 0x4a67c0);
	plt[0] = adrp_x16(0x4a67c0, 0x27f4000), plt[1] = 0xf9400211u | (1672 / 8) << 10;
	CHECK("the stub's slot, the next client", insn_plt_slot(plt, 0x4a67c0) == 0x27f4688);
	CHECK("bl, forwards", insn_bl_target(bl(0x1000, 0x5000), 0x1000) == 0x5000);
	plt[0] = adrp_x16(0x27f4000, 0x1000);
	CHECK("a slot before the stub", insn_plt_slot(plt, 0x27f4000) == 0x1688);
	CHECK("tst w0, #0xff is no call", insn_bl_target(0x72001c1f, 0x10095ec) == 0);
	CHECK("a plain branch is no call", insn_bl_target(0x14000004, 0x1000) == 0);
	const uint32_t other[2] = {0xa9bf7bfd, 0x910003fd};
	CHECK("a function's start is no stub", insn_plt_slot(other, 0x1000) == 0);
	return failed != 0;
}
