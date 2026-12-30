// A 64-bit game's code runs on the headset's CPU (cpu/native_a64.h), a 32-bit game's too with our kernel (cpu/native_a32.h); on another
// one it is translated (cpu/dynarmic_a32_backend.cpp).
// This file takes the place of the translator for 64-bit games and of its cache on the disk, which has no form for arm64: what the
// rest of the engine asks of them has the answer "nothing to do" here.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdexcept>
#include <string>

#include "core/process.h"
#include "core/low_address_space.h"
#include "cpu/a32_backend.h"
#include "cpu/block_list.h"
#include "cpu/native_a32.h"
#include "cpu/native_a64.h"
#include "cpu/portable_cache.h"
#include "cpu/pretranslate.h"

namespace venture {
CpuBackend& cpu_backend() {
  if (process_config().isa() == GuestIsa::a32) return a32_runs_natively() ? native_a32_backend(low32::query) : a32_cpu_backend();
  const auto& choice = process_engine();
  if (choice.engine != CpuEngine::native_a64)
    throw std::runtime_error("This game cannot run here: " + std::string(choice.reason));
  return native_a64_backend();
}

bool JitBlockList::enabled() { return false; }
void JitBlockList::retire(JitBlockList&&) noexcept {}
void JitBlockList::flush() noexcept {}
void JitBlockList::compilation(const Dynarmic::CompileTiming&) noexcept {}
PortableBlockCache* PortableBlockCache::get() { return nullptr; }
bool PortableBlockCache::accepting() const noexcept { return false; }

namespace pretranslate {
void stop() noexcept {}
bool prepare(bool (*)(void*), void*, std::uint64_t, PrepareResult&) noexcept { return true; }
}  // namespace pretranslate
}  // namespace venture
