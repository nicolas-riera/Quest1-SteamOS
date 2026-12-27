// Which of a ring's slots a picture is among those that one submission shows of it: 0 for nearly every game, which shows the slot it drew last.
// Venture had a chain of SteamVR's for each slot, and SteamVR makes three pictures a chain: nine for the three slots of an eye texture, 118 MB
// at 1216x1344 for both eyes, where three do (2026-12-27). A second slot of the same ring in one submission still gets a chain of its own: a
// chain shows the picture that was given to it last. tests/test_encore.py compiles this alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <map>
#include <vector>

namespace encore {
class Places {
 public:
  int of(const void* ring, int slot) {
    auto& seen = seen_[ring];
    const auto it = std::find(seen.begin(), seen.end(), slot);
    const int at = int(it - seen.begin());
    if (it == seen.end()) seen.push_back(slot);
    return at;
  }

 private:
  std::map<const void*, std::vector<int>> seen_;
};
}  // namespace encore
