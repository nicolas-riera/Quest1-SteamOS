// What cpu/native_a32.cpp reads in registers and instructions: no kernel, no memory. tests/test_encore_a32.py compiles it alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace venture::a32 {
// AArch32's FPSCR is AArch64's two registers in one (Linux: VFP_FPSCR_CTRL_MASK, VFP_FPSCR_STAT_MASK)
inline constexpr std::uint32_t kControl = 0x07f79f00, kStatus = 0xf800009f;
constexpr std::uint32_t fpcr_of(std::uint32_t fpscr) { return fpscr & kControl; }
constexpr std::uint32_t fpsr_of(std::uint32_t fpscr) { return fpscr & kStatus; }
constexpr std::uint32_t fpscr_of(std::uint32_t fpcr, std::uint32_t fpsr) { return (fpcr & kControl) | (fpsr & kStatus); }

// ESR_EL1 of an abort: its class, and for data whether it was a write
constexpr bool fault_executes(std::uint32_t esr) { return esr >> 26 == 0x20; }
constexpr bool fault_writes(std::uint32_t esr) { return esr >> 26 == 0x24 && (esr & 1u << 6); }

// ARMv6's barriers (mcr p15,0,rX,c7,...): this CPU has them switched off, an old library may still have one
constexpr bool barrier(std::uint32_t word, std::uint32_t cpsr) {
  if (!(cpsr & 0x20) && word >> 28 == 0xf) return false;
  if ((cpsr & 0x20) && word >> 28 != 0xe) return false;
  const auto w = word & 0x0fff0fff;
  return w == 0x0e070fba || w == 0x0e070f9a || w == 0x0e070f95;  // DMB, DSB, ISB
}
constexpr bool breakpoint(std::uint32_t word, std::uint32_t cpsr) {
  return cpsr & 0x20 ? word >> 8 == 0xbe : (word & 0x0ff000f0) == 0x01200070;
}
}  // namespace venture::a32
