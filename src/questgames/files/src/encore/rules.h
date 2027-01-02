// The decisions of encore-cli that need neither Meta nor a headset: tests/test_questgames.py compiles them alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace encore {
// Every word that "error" can be; the app has a sentence for each, in every language.
inline constexpr std::string_view kErrors[] = {"signed-out", "offline",  "meta",     "not-owned", "not-installed", "no-version",
                                               "space",      "download", "running",  "remove",    "trial",         "memory",
                                               "headset",    "stopped",  "cancelled", "usage",     "kernel",
                                               // an APK the user brought (encore/sideload.h)
                                               "bad-apk",    "bad-archive", "no-apk",  "several-apks", "not-vr", "newer-quest",
                                               "cpu",        "signature",   "certificate", "from-library", "sign-in-first",
                                               // a PC game (encore/pc_games.h)
                                               "no-pc-version"};

// Meta's number of an app: what the store's addresses hold.
constexpr bool app_id(std::string_view id) {
  return id.size() >= 5 && id.size() <= 20 && id.front() != '0' &&
         std::ranges::all_of(id, [](char c) { return c >= '0' && c <= '9'; });
}

// Encore is made for this project's kernel, and runs on no other (encore/kernel.h): `release` is uname's, "4.4.205-monterey-proteus"
// (CONFIG_LOCALVERSION in kernel/steamos.config). That kernel starts on a Quest 1 alone, which is also what Meta's store is told.
constexpr bool our_kernel(std::string_view release) { return release.ends_with("-monterey-proteus"); }

// Whether Meta's answer "this game has a version for this headset", or has none, is still good: a month, and as long as the game's version is
// the one it was given for.
constexpr bool answer_holds(std::string_view given_for, std::uint64_t at, std::string_view live, std::uint64_t now) {
  return at && at <= now && now - at < 30 * 86400 && given_for == live;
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

// --- Vulkan
// Extensions that src/vklayer-steamvr and its shim emulate, for SteamVR's client and for ANGLE. A game must not find them: an engine
// that sees timeline semaphores takes a path that no Quest 1 ever ran, on an emulation.
constexpr bool added_by_our_layer(std::string_view extension) {
  for (std::string_view name : {"VK_KHR_timeline_semaphore", "VK_EXT_shader_viewport_index_layer", "VK_EXT_extended_dynamic_state3",
                                "VK_KHR_image_format_list", "VK_EXT_provoking_vertex"})
    if (extension == name) return true;
  return false;
}

// The names of a list, each once, in their order. Android 10's libvulkan writes past the end of its own list when a name comes twice (its
// CreateInfoWrapper::SanitizeExtensions makes room for as many names as the driver has, and writes one for each that it is given):
// the engine's list and the one that SteamVR adds to it share some, and the heap was spoilt (headset, 2026-12-24).
inline std::vector<const char*> each_once(std::uint32_t count, const char* const* names) {
  std::vector<const char*> out;
  for (std::uint32_t i = 0; i < count; ++i)
    if (names[i] && std::ranges::none_of(out, [&](const char* n) { return std::string_view(n) == names[i]; })) out.push_back(names[i]);
  return out;
}

// --- SteamVR's compositor
// A frame of panels alone needs something for the eyes below them (runtime/xr/backdrop.h). One without layers is left as it is: black already.
constexpr bool wants_black_behind(bool steamvr, bool opaque, std::uint32_t layers, bool has_eyes) {
  return steamvr && opaque && layers && !has_eyes;
}

// --- VrApi's properties
// Meta's runtime keeps each property and each status once, and gives it as a whole number or as a float, whichever a game asks for
// (libvrapiimpl.so, one function behind both getters: fcvtzs, scvtf). Venture had each on one side only: QuakeQuest asks for its field of
// view as a whole number, got 0, and no frame of its reached SteamVR (headset, 2026-12-24). These are the ones that are floats here:
// the refresh rate and the two fields of view; of the statuses, the latencies and the frame counters.
// VRAPI_SYS_PROP_SUGGESTED_EYE_FOV_DEGREES_X and _Y on a Quest 1, before anything of SteamVR's is known: Meta's runtime gives twice the wider
// side of the left eye (libvrapiimpl.so, 0x183484 and 0x1836e8), 52 and 42 degrees left and right, 47 and 53 up and down (docs/quest1-lens.md).
// In a session the engine works out the same from SteamVR's angles, which are those.
inline constexpr float kSuggestedFov[] = {104, 106};
constexpr bool float_property(int property) { return property == 4 || property == 7 || property == 8; }
constexpr bool float_status(int status) { return (status >= 5 && status <= 12) || status == 2 || status == 3; }
// The refresh rate as a game knows it, 72 where the panels' is 71.83: some compare it with their list.
constexpr float nominal_rate(float measured) {
  for (float rate : {60.f, 72.f, 80.f, 90.f, 104.f, 120.f})
    if (measured > rate * .994f && measured < rate * 1.006f) return rate;
  return measured;
}

// --- the games' pictures
// The fields of a game in Meta's answers that hold a picture ({"uri": ...}), the best of a kind first. Seen: the first five in
// Venture's store code (card()), cover_portrait_image and hero_image in the store's public page (2026-12-24: 720x405, 720x720,
// 360x515, 2048x614). The logos' names are Meta's own as others have published them: taken if they are there.
inline constexpr std::pair<std::string_view, std::string_view> kPictures[] = {
    {"cover_landscape_image", "landscape"}, {"medium_landscape_image", "landscape"}, {"hero", "hero"},
    {"cover_square_image", "square"},       {"icon_image", "icon"},                  {"cover_portrait_image", "portrait"},
    {"hero_image", "hero"},                 {"logo_transparent_image", "logo"},      {"logo_image", "logo"}};

// A picture comes from Meta's public delivery servers, over https, and from nowhere else.
constexpr bool picture_address(std::string_view url) {
  constexpr std::string_view https = "https://";
  if (!url.starts_with(https) || url.size() > 4096) return false;
  for (char c : url)
    if (c <= ' ' || c == '"' || c == '\\' || c > '~') return false;
  const auto host = url.substr(https.size(), url.find_first_of("/?#", https.size()) - https.size());
  if (host.find_first_of("@:") != host.npos) return false;
  for (std::string_view of : {std::string_view(".oculuscdn.com"), std::string_view(".fbcdn.net")})
    if (host.size() > of.size() && host.ends_with(of)) return true;
  return false;
}

// What a file starts with when it is one of the pictures the app reads.
constexpr bool picture_bytes(std::string_view b) {
  return (b.size() > 16 && b.starts_with("RIFF") && b.substr(8, 4) == "WEBP") || b.starts_with("\x89PNG\r\n") ||
         b.starts_with("\xff\xd8\xff");
}

// The address of the wide picture in a game's public store page: "hero_image":{"uri":"..."}, a JSON string.
inline std::string page_hero(std::string_view page) {
  constexpr std::string_view mark = R"("hero_image":{"uri":")";
  auto at = page.find(mark);
  if (at == page.npos) return {};
  std::string out;
  for (at += mark.size(); at < page.size() && page[at] != '"' && out.size() < 4096; ++at) {
    if (page[at] != '\\') {
      out += page[at];
      continue;
    }
    if (++at >= page.size()) return {};
    if (page[at] == 'u' && page.substr(at, 5) == "u0026")
      out += '&', at += 4;
    else if (page[at] == '/')
      out += '/';
    else
      return {};
  }
  return picture_address(out) ? out : std::string();
}
// --- SteamVR
// A game's application key, the same as src/encore/encore-setup.py writes into our manifest: its Steam entry's (`shortcut`, the
// number Steam gave it), so that what Steam knows of that entry is shown for it; our own without one.
inline std::string vr_key(std::string_view app, std::uint32_t shortcut) {
  return shortcut ? "steam.app." + std::to_string(shortcut) : "encore.app." + std::string(app);
}
// Steam's SteamGameId of a program that is not one of its own.
constexpr std::uint64_t steam_game_id(std::uint32_t shortcut) { return std::uint64_t(shortcut) << 32 | 0x02000000u; }
}  // namespace encore
