/* Recognise steamui.so's IN_GAMESCOPE call site by what is around it, not by its place, which moves with each client
 * update (2026-12-17: 1009604 -> 10656d4, and the Performance tab was gone). The function that builds the web UI's
 * configuration asks the platform questions in a row: Steam Frame, SteamOS, ShouldUseSteamDeckClientBranch, Gamescope,
 * Chrome OS. It is the only call of Plat_IsGamescope with Plat_ShouldUseSteamDeckClientBranch just before it, of the
 * 57 in the clients of 2026-11 and 2026-12. The decoding alone, tested by test_config_site.c. */
#pragma once
#include <stdint.h>

//! The call before ours is 4 instructions before the return address; a few more are looked at
#define CONFIG_SITE_BACK 9

//! Where the aarch64 `bl` at pc goes, or 0 when insn is another instruction
static inline uintptr_t insn_bl_target(uint32_t insn, uintptr_t pc)
{
	if (insn >> 26 != 0x25)
		return 0;
	return pc + (uintptr_t)((int64_t)((uint64_t)(insn & 0x3ffffff) << 38) >> 36);
}

//! The GOT slot that the PLT stub at pc (adrp x16, page; ldr x17, [x16, #off]) jumps through, or 0
static inline uintptr_t insn_plt_slot(const uint32_t insn[2], uintptr_t pc)
{
	if ((insn[0] & 0x9f00001f) != 0x90000010 || (insn[1] & 0xffc003ff) != 0xf9400211)
		return 0;
	const uint64_t imm = (uint64_t)(insn[0] >> 5 & 0x7ffff) << 2 | (insn[0] >> 29 & 3);
	const uintptr_t page = (pc & ~(uintptr_t)0xfff) + (uintptr_t)((int64_t)(imm << 43) >> 31);
	return page + (uintptr_t)(insn[1] >> 10 & 0xfff) * 8;
}
