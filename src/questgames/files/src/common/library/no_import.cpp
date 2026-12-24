// Encore installs from the account's own library and from nowhere else: no APK is brought in from a file or from another
// headset. The download manager has a path for such imports; here it ends at once.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "common/library/import.h"

#include <stdexcept>

#include "common/android/adb.h"

namespace venture::android::adb {
std::optional<fs::path> locate(const fs::path&) { return std::nullopt; }  // no other headset is looked for either
}  // namespace venture::android::adb
namespace venture::import {
std::unique_ptr<Source> reopen(std::string_view, std::string_view, const fs::path&, std::stop_token) {
  throw std::runtime_error("Apps are not imported here");
}
Plan plan(const meta::Plan&, const Source&) { throw std::runtime_error("Apps are not imported here"); }
Plan local_plan(const Source&, std::string) { throw std::runtime_error("Apps are not imported here"); }
std::string binary_for(const Json&, std::int64_t) { return {}; }
std::uint64_t Source::bytes() const { return 0; }
std::uint64_t Source::save_bytes() const { return 0; }
}  // namespace venture::import
