// guest_a64.h. guest_a64.S has the routines and their why.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "hle/libc/guest_a64.h"

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "core/address_space.h"
#include "core/hle_runtime.h"
#include "core/linker.h"
#include "core/process.h"
#include "core/thread.h"

namespace venture::hle::libc::guest64 {
// In here: the tables of guest_a32.inc have the same names, and the linker would keep one of each
#include "guest_a64.inc"
namespace {
constexpr std::uint64_t kTidOffset = 0xff4;  // TID of guest_a64.S
static_assert(GuestThread::kPthreadKeyValuesOffset == 4096);

bool ours() { return process_config().isa() == GuestIsa::a64; }

void give(HleLibrary& lib, std::string_view routine, std::initializer_list<std::string_view> names, bool goes_on = false) {
  const auto* found = std::ranges::find(kRoutines, routine, [](const auto& r) { return r.name; });
  if (found == std::end(kRoutines)) throw std::logic_error("guest_a64.S has no such routine");
  std::vector<std::uint32_t> code(found->words.begin(), found->words.end());
  if (goes_on) {
    // its last two words: the engine's own function, for what it leaves to it
    const auto own = lib.find_symbol(names.begin()[0]);
    if (!own || code.size() < 4 || code[code.size() - 1] || code[code.size() - 2]) throw std::logic_error("guest_a64.S: " + std::string(routine) + " has nowhere to go on");
    code[code.size() - 2] = static_cast<std::uint32_t>(own);
    code[code.size() - 1] = static_cast<std::uint32_t>(own >> 32);
  }
  const auto at = code_stub(code, routine);
  for (const auto name : names) lib.add_function(name, at);
}
}  // namespace

void give_libc(HleLibrary& lib) {
  if (!ours()) return;
  give(lib, "toupper", {"toupper", "toupper_l"});
  give(lib, "tolower", {"tolower", "tolower_l"});
  give(lib, "isalpha", {"isalpha", "isalpha_l"});
  give(lib, "isdigit", {"isdigit", "isdigit_l"});
  give(lib, "isalnum", {"isalnum", "isalnum_l"});
  give(lib, "isxdigit", {"isxdigit", "isxdigit_l"});
  give(lib, "isspace", {"isspace", "isspace_l"});
  give(lib, "isupper", {"isupper", "isupper_l"});
  give(lib, "islower", {"islower", "islower_l"});
  give(lib, "towupper", {"towupper", "towupper_l"}, true);
  give(lib, "towlower", {"towlower", "towlower_l"}, true);
  give(lib, "iswalpha", {"iswalpha", "iswalpha_l"}, true);
  give(lib, "iswdigit", {"iswdigit", "iswdigit_l"}, true);
  give(lib, "iswalnum", {"iswalnum", "iswalnum_l"}, true);
  give(lib, "iswxdigit", {"iswxdigit", "iswxdigit_l"}, true);
  give(lib, "iswspace", {"iswspace", "iswspace_l"}, true);
  give(lib, "iswupper", {"iswupper", "iswupper_l"}, true);
  give(lib, "iswlower", {"iswlower", "iswlower_l"}, true);
  give(lib, "strchr", {"strchr"}, true);
  give(lib, "wcschr", {"wcschr"}, true);
  give(lib, "gettid", {"gettid"}, true);
  give(lib, "pthread_mutex_lock", {"pthread_mutex_lock"}, true);
  give(lib, "pthread_mutex_trylock", {"pthread_mutex_trylock"}, true);
  give(lib, "pthread_mutex_unlock", {"pthread_mutex_unlock"}, true);
}
void give_libm(HleLibrary& lib) {
  if (!ours()) return;
  give(lib, "isnan", {"isnan", "__isnan"});
  give(lib, "isnanf", {"isnanf", "__isnanf"});
  // guest_a64_math.c: one piece, its constants in it
  const auto math = code_stub(kWhole, "guest sinf, cosf, sincosf");
  for (const auto& [name, word] : kWholeStarts) lib.add_function(name, math + word * 4);
}
void thread_words(GuestThread& thread) {
  if (ours()) *g2h<std::uint32_t>(thread.pthread_self + kTidOffset) = static_cast<std::uint32_t>(thread.tid());
}
}  // namespace venture::hle::libc::guest64
