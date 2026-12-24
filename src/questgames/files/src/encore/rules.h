// The decisions of encore-cli that need neither Meta nor a headset: tests/test_questgames.py compiles them alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace encore {
// Every word that "error" can be; the app has a sentence for each, in every language.
inline constexpr std::string_view kErrors[] = {"signed-out", "offline",  "meta",     "not-owned", "not-installed", "no-version",
                                               "space",      "download", "running",  "remove",    "trial",         "memory",
                                               "headset",    "stopped",  "cancelled", "usage"};

// Meta's number of an app: what the store's addresses hold.
constexpr bool app_id(std::string_view id) {
  return id.size() >= 5 && id.size() <= 20 && id.front() != '0' &&
         std::ranges::all_of(id, [](char c) { return c >= '0' && c <= '9'; });
}

// Room for a download, with 500 MB left to the system: a full disk stops Steam and the updates too.
constexpr bool fits(std::uint64_t size, std::uint64_t have, std::uint64_t free) {
  constexpr std::uint64_t kept = 500'000'000;
  return (size > have ? size - have : 0) + kept <= free;
}

// The word for a message of the engine's, of Meta's store code or of curl's; `otherwise` when it says none of these.
constexpr const char* error_word(std::string_view text, const char* otherwise) {
  struct Rule {
    std::string_view part;
    const char* word;
  };
  constexpr Rule rules[] = {
      {"does not own this game", "not-owned"},
      {"ownership could not be verified", "not-owned"},
      {"No downloadable live Quest release", "no-version"},
      {"Not signed in", "signed-out"},
      // every refusal of Meta's ends with "Try signing in again."; the account is only at fault with these two
      {"HTTP 401", "signed-out"},
      {"code 190", "signed-out"},
      {"failed (HTTP ", "meta"},
      {"resolve host", "offline"},
      {"connect to server", "offline"},
      {"onnection", "offline"},
      {"imed out", "offline"},
      {"No space left", "space"},
      {"free space", "space"},
      {"OUT_OF_DEVICE_MEMORY", "memory"},
      {"OUT_OF_HOST_MEMORY", "memory"},
      {"GL_OUT_OF_MEMORY", "memory"},
      {"OpenXR runtime", "headset"},
      {"reports no headset", "headset"},
  };
  for (const auto& r : rules)
    if (text.find(r.part) != std::string_view::npos) return r.word;
  return otherwise;
}
}  // namespace encore
