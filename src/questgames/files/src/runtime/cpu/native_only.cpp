// The one CPU engine of this program: the game's arm64 code runs on the headset's CPU (cpu/native_a64.h). This file takes the
// place of Venture's translator: what the rest of the engine asks of it has the answer "nothing to do" here.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdexcept>
#include <string>

#include "cpu/a32_backend.h"
#include "cpu/block_list.h"
#include "cpu/native_a64.h"
#include "cpu/portable_cache.h"
#include "cpu/pretranslate.h"

namespace venture {
CpuBackend& cpu_backend() {
  const auto& choice = process_engine();
  if (choice.engine != CpuEngine::native_a64)
    throw std::runtime_error("This game cannot run here: " + std::string(choice.reason));
  return native_a64_backend();
}
CpuBackend& a32_cpu_backend() { throw std::runtime_error("32-bit games are not supported"); }
void set_a32_memory_query(A32MemoryQuery) {}
void write_jit_code_stats() noexcept {}

bool JitBlockList::enabled() { return false; }
void JitBlockList::retire(JitBlockList&&) noexcept {}
void JitBlockList::flush() noexcept {}
PortableBlockCache* PortableBlockCache::get() { return nullptr; }
bool PortableBlockCache::accepting() const noexcept { return false; }

namespace pretranslate {
void stop() noexcept {}
bool prepare(bool (*)(void*), void*, std::uint64_t, PrepareResult&) noexcept { return true; }
}  // namespace pretranslate
}  // namespace venture
