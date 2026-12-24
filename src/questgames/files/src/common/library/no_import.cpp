// Venture's import (a file or another headset, queued in the download manager) is not built: an APK the user brings is
// installed by encore/sideload.h, with its own rules. The download manager's path for such imports ends at once.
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
