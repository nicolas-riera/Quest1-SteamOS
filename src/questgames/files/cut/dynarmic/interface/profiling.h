// What the engine's log and timeline ask of Venture's ARM translator, which is not in this program: nothing is ever
// translated here (docs/quest-games.md). Same names, so that Venture's files compile unchanged.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace Dynarmic {
inline constexpr std::size_t compile_phase_count = 1;
inline constexpr std::array<std::string_view, compile_phase_count> compile_phase_names = {"none"};
struct CompileTiming {
  std::uint64_t guest_pc = 0, begin_ns = 0, end_ns = 0, location_descriptor = 0;
  std::array<std::uint64_t, compile_phase_count> phase_ns{};
  bool a32 = false, completed = false;
};
using CompileTimingCallback = void (*)(const CompileTiming&) noexcept;
inline void SetCompileTimingCallback(CompileTimingCallback) {}
using CodeRegistrationCallback = void (*)(const void*, const void*, std::string_view);
inline void SetCodeRegistrationCallback(CodeRegistrationCallback) {}
inline void SetCompileMarker(std::atomic<std::uint64_t>*) noexcept {}
struct CompileTotals {
  std::uint64_t blocks = 0, ns = 0;
};
inline CompileTotals GetCompileTotals() noexcept { return {}; }
}  // namespace Dynarmic
