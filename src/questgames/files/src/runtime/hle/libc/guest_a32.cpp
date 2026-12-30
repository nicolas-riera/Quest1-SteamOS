// guest_a32.h. guest_a32.S has the routines and their why.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "hle/libc/guest_a32.h"

#include <algorithm>
#include <atomic>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "core/address_space.h"
#include "core/hle_runtime.h"
#include "core/linker.h"
#include "core/process.h"
#include "core/thread.h"
#include "cpu/native_a32.h"
#include "guest_a32.inc"

namespace venture::hle::libc::guest32 {
namespace {
constexpr std::uint32_t kKeysHere = 0x5453594b;    // KEYS of guest_a32.S
constexpr std::uint64_t kWordsOffset = 0xff0;      // OWNER and TID there
static_assert(GuestThread::kPthreadKeyValuesOffset == 4096 && GuestThread::kPthreadKeyCount == 256);

bool ours() { return process_config().isa() == GuestIsa::a32 && a32_runs_natively(); }

// The keys' counts, in the game's memory
std::uint32_t* keys() {
  static auto* table = [] {
    const auto page = AddressSpace::get().allocate(4096, kProtRead | kProtWrite, "[pthread keys]");
    if (!page) throw std::bad_alloc();
    return g2h<std::uint32_t>(page);
  }();
  return table;
}

void give(HleLibrary& lib, std::string_view routine, std::initializer_list<std::string_view> names, bool goes_on = false) {
  const auto* found = std::ranges::find(kRoutines, routine, [](const auto& r) { return r.name; });
  if (found == std::end(kRoutines)) throw std::logic_error("guest_a32.S has no such routine");
  std::vector<std::uint32_t> code(found->words.begin(), found->words.end());
  std::ranges::replace(code, kKeysHere, static_cast<std::uint32_t>(h2g(keys())));
  if (goes_on) {
    // what it leaves to the engine: the call of the engine's own function (cpu/stubs.cpp: 4 words)
    const auto* call = g2h<const std::uint32_t>(lib.find_symbol(names.begin()[0]));
    code.insert(code.end(), call, call + 4);
  }
  const auto at = code_stub(code, routine);
  for (const auto name : names) lib.add_function(name, at);
}
}  // namespace

void give_libc(HleLibrary& lib) {
  if (!ours()) return;
  give(lib, "memcpy", {"memcpy", "__aeabi_memcpy", "__aeabi_memcpy4", "__aeabi_memcpy8"});
  give(lib, "memmove", {"memmove"}, true);
  give(lib, "memmove", {"__aeabi_memmove", "__aeabi_memmove4", "__aeabi_memmove8"}, true);
  give(lib, "memset", {"memset"});
  give(lib, "aeabi_memset", {"__aeabi_memset", "__aeabi_memset4", "__aeabi_memset8"});
  give(lib, "aeabi_memclr", {"__aeabi_memclr", "__aeabi_memclr4", "__aeabi_memclr8"});
  give(lib, "memcmp", {"memcmp"});
  give(lib, "strlen", {"strlen"});
  for (const std::string_view same : {"qsort", "bsearch", "toupper", "tolower", "pthread_self", "gettid", "pthread_getspecific", "pthread_setspecific"}) give(lib, same, {same});
  for (const std::string_view same : {"towupper", "towlower", "pthread_mutex_lock", "pthread_mutex_unlock"}) give(lib, same, {same}, true);
}
void give_libm(HleLibrary& lib) {
  if (!ours()) return;
  for (const std::string_view same : {"floorf", "ceilf", "floor", "ceil"}) give(lib, same, {same});
}
void thread_words(GuestThread& thread) {
  if (!ours()) return;
  auto* words = g2h<std::uint32_t>(thread.pthread_self + kWordsOffset);
  words[0] = std::uint32_t(thread.mutex_owner_index()) << 16;
  words[1] = static_cast<std::uint32_t>(thread.tid());
}
void key_changed(unsigned key, std::uint64_t count) {
  if (ours()) std::atomic_ref(keys()[key]).store(static_cast<std::uint32_t>(count), std::memory_order_release);
}
}  // namespace venture::hle::libc::guest32
