// language.h: the language that the headset is in, which is Steam's (docs/headset-languages.md), for the games.
//
// A Quest game asks the system for its language, and a Quest answers with the one it is set to. Steam keeps its own in registry.vdf and leaves
// the system's locale alone, en_US on every headset: each game started in English, whatever language Steam was in (worn, 2026-12-29).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace encore {
// Steam's name of a language as the tag that Horizon OS has for it; empty: one that it does not have, or none of Steam's.
inline std::string_view language_tag(std::string_view steam) {
  static constexpr std::array<std::pair<std::string_view, std::string_view>, 32> kTags{{
      {"english", "en-US"},    {"arabic", "ar-SA"},     {"bulgarian", "bg-BG"},  {"czech", "cs-CZ"},      {"danish", "da-DK"},
      {"german", "de-DE"},     {"greek", "el-GR"},      {"spanish", "es-ES"},    {"latam", "es-MX"},      {"finnish", "fi-FI"},
      {"french", "fr-FR"},     {"hungarian", "hu-HU"},  {"indonesian", "id-ID"}, {"italian", "it-IT"},    {"japanese", "ja-JP"},
      {"koreana", "ko-KR"},    {"malay", "ms-MY"},      {"norwegian", "nb-NO"},  {"dutch", "nl-NL"},      {"polish", "pl-PL"},
      {"portuguese", "pt-PT"}, {"brazilian", "pt-BR"},  {"romanian", "ro-RO"},   {"russian", "ru-RU"},    {"swedish", "sv-SE"},
      {"thai", "th-TH"},       {"turkish", "tr-TR"},    {"ukrainian", "uk-UA"},  {"vietnamese", "vi-VN"}, {"schinese", "zh-CN"},
      {"sc_schinese", "zh-CN"}, {"tchinese", "zh-TW"},
  }};
  for (const auto& [name, tag] : kTags)
    if (name == steam) return tag;
  return {};
}

// HKCU/Software/Valve/Steam/language of a registry.vdf (src/q1lang/q1lang.py reads the same one); empty when it is not in there.
inline std::string steam_language(std::string_view text) {
  const auto lower = [](std::string s) {
    for (auto& c : s) c = c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    return s;
  };
  std::vector<std::string> path;
  std::string key;
  bool has_key = false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '{') {
      path.push_back(lower(key));
      has_key = false;
    } else if (text[i] == '}') {
      if (!path.empty()) path.pop_back();
      has_key = false;
    } else if (text[i] == '"') {
      std::string word;
      for (++i; i < text.size() && text[i] != '"'; ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) ++i;
        word += text[i];
      }
      if (!has_key) {
        key = word;
        has_key = true;
        continue;
      }
      has_key = false;
      const auto n = path.size();
      if (n >= 4 && lower(key) == "language" && path[n - 1] == "steam" && path[n - 2] == "valve" && path[n - 3] == "software" && path[n - 4] == "hkcu")
        return lower(word);
    }
  }
  return {};
}

// The tag for the games of whoever's home this is; empty: the system's own language.
inline std::string game_language(const std::filesystem::path& home) {
  std::ifstream in(home / ".steam/registry.vdf", std::ios::binary);
  return std::string(language_tag(steam_language(std::string(std::istreambuf_iterator<char>(in), {}))));
}
}  // namespace encore
