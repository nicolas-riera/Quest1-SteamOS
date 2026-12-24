// An APK that its owner brings (docs/quest-games.md, "An APK file"): ALVR, WiVRn, ports of old games. It is read from the
// file itself, refused when it cannot run on a Quest 1 or when Meta's store sells it and the account does not own it, and
// installed beside the store's games, as an import of Venture's kind (plan.json "source": "import"), so that the engine,
// the list and the uninstall are the ones of every game. Meta, the public database and the account are given by the caller.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "common/android/archive.h"
#include "common/android/axml.h"
#include "common/android/manifest.h"
#include "common/json.h"
#include "common/paths.h"
#include "encore/rules.h"
#include "encore/sideload_rules.h"
#include "encore/signature.h"

namespace encore::sideload {
namespace fs = std::filesystem;
using venture::Json;

struct Refusal : std::runtime_error {
  Refusal(const char* word, const std::string& text) : std::runtime_error(text), word(word) {}
  const char* word;
};

// What the APK says of itself.
struct Apk {
  std::string package, label, version, devices;
  std::int64_t version_code = 0;
  std::int32_t min_sdk = 0, target_sdk = 0;
  bool vr = false, arm64 = false, arm32 = false, other_cpu = false, platform_library = false;
};

inline Apk read(const fs::path& file) {
  namespace android = venture::android;
  Apk a;
  try {
    const auto m = android::read_apk(file);
    a.package = m.package, a.label = m.label, a.version = m.version_name, a.version_code = m.version_code;
    a.min_sdk = m.min_sdk, a.target_sdk = m.target_sdk;
    const android::Archive zip(file);
    for (const auto& e : zip.entries()) {
      if (!e.name.starts_with("lib/") || !e.name.ends_with(".so")) continue;
      const auto abi = e.name.substr(4, e.name.find('/', 4) - 4);
      (abi == "arm64-v8a" ? a.arm64 : abi.starts_with("armeabi") ? a.arm32 : a.other_cpu) = true;
      const auto so = e.name.substr(e.name.rfind('/') + 1);
      if (so == "libovrplatformloader.so") a.platform_library = true;
      if (so == "libvrapi.so" || so == "libopenxr_loader.so") a.vr = true;
    }
    const auto* manifest = zip.find("AndroidManifest.xml");
    if (!manifest) throw std::runtime_error("no manifest");
    const auto document = android::axml::parse(zip.read(*manifest));
    const std::function<void(const android::axml::Node&)> walk = [&](const android::axml::Node& n) {
      const auto value = [&](const char* name, std::uint32_t id) {
        const auto* at = n.attribute(id, name);  // by its number, else by its name (a manifest without the map)
        if (!at) at = n.attribute(0, name);
        return at ? android::axml::text(*at) : std::string();
      };
      const auto name = value("name", 0x01010003), v = value("value", 0x01010024);
      if (n.name == "category" &&
          (name == "com.oculus.intent.category.VR" || name == "org.khronos.openxr.intent.category.IMMERSIVE_HMD"))
        a.vr = true;
      if (n.name == "uses-feature" && name == "android.hardware.vr.headtracking") a.vr = true;
      if (n.name == "meta-data" && name == "com.samsung.android.vr.application.mode" && v == "vr_only") a.vr = true;
      if (n.name == "meta-data" && name == "com.oculus.supportedDevices") a.devices = v;
      for (const auto& child : n.children) walk(child);
    };
    walk(document.root);
  } catch (const std::exception& e) {
    throw Refusal("bad-apk", std::string("Not a readable APK: ") + e.what());
  }
  if (a.version_code <= 0 || !local_id(a.package) || !venture::paths::safe_package(a.package))
    throw Refusal("bad-apk", "The APK names no usable package and version");
  if (a.label.empty() || a.label.size() > 120) a.label = a.package;
  return a;
}

// Refuses what cannot run here.
inline void must_run_here(const Apk& a) {
  if (const auto* word = cpu_refusal(a.arm64, a.arm32, a.other_cpu)) throw Refusal(word, "No arm64 code in the APK");
  if (!for_quest1(a.min_sdk, a.devices))
    throw Refusal("newer-quest", "Made for a newer headset: minSdkVersion " + std::to_string(a.min_sdk) + ", supportedDevices \"" +
                                     a.devices + "\"");
  if (!a.vr) throw Refusal("not-vr", "Not a VR app");
}

struct Listed {
  Listing kind = Listing::unreachable;
  std::string id;  // Meta's number of the app, when the store knows it
};
// The answer of OculusDB's package lookup (status 0: none). Anything about the price that is not clearly nothing is paid.
inline Listed listed(long status, std::string_view body, std::string_view package) {
  if (status == 404) return {Listing::unknown, {}};
  if (status != 200) return {};
  const Json j = Json::parse(body, nullptr, false);
  if (j.is_discarded()) return {};
  for (const auto& app : j.is_array() ? j : Json::array({j})) {
    const auto id = venture::str(app, "id");
    if (venture::str(app, "packageName") != package || !venture::digits(id, 5)) continue;
    bool told = false, paid = false;
    const auto amount = [&](const Json& price, const char* key) {
      if (const auto& v = venture::field(price, key); v.is_number()) told = true, paid |= v.get<double>() != 0;
    };
    amount(app, "priceOffsetNumerical");
    for (const char* offer : {"current_offer", "baseline_offer"}) {
      const auto& o = venture::field(app, offer);
      amount(venture::field(o, "price"), "offset_amount_numerical");
      amount(venture::field(o, "strikethrough_price"), "offset_amount_numerical");
    }
    return {paid || !told ? Listing::paid : Listing::free, id};
  }
  return {Listing::unknown, {}};
}

// Who can say whose an app is. `library` and `lookup` answer without throwing; `owns` may throw, as Meta's store code does.
struct Store {
  bool signed_in = false;
  std::function<std::optional<std::string>(const std::string& package)> library;  // Meta's number of the account's game
  std::function<Listed(const std::string& package)> lookup;
  std::function<Owned(const std::string& id)> owns;
};

struct Hooks {
  std::function<void(const std::string& package)> lock = [](const std::string&) {};  // throws while that app runs
  std::function<bool(std::uint64_t done, std::uint64_t total)> progress = [](std::uint64_t, std::uint64_t) { return true; };
};

struct Added {
  std::string id, label, version;
  std::uint64_t bytes = 0;
};

namespace detail {
inline Json read_json(const fs::path& file) {
  try {
    return fs::exists(file) ? venture::paths::read_json(file) : Json();
  } catch (const std::exception&) {
    return Json();
  }
}
inline void write(const fs::path& file, std::string_view bytes) { venture::paths::atomic_write(file, bytes); }

// A file to install, from the disk or from a ZIP.
struct Source {
  std::string name;
  std::uint64_t size = 0;
  fs::path file;                                                // on the disk, or
  const venture::android::Archive::Entry* member = nullptr;      // in `zip`
};

inline void copy(const Source& s, const venture::android::Archive* zip, const fs::path& to, const Hooks& hooks, std::uint64_t& done,
                 std::uint64_t total) {
  std::ofstream out(to, std::ios::binary | std::ios::trunc);
  if (!out) throw Refusal("space", "Cannot write " + to.string());
  const auto put = [&](const char* data, std::size_t n) {
    out.write(data, std::streamsize(n));
    if (!out) throw Refusal("space", "Cannot write " + to.string());
    done += n;
    if (!hooks.progress(done, total)) throw Refusal("cancelled", "Stopped");
  };
  if (s.member) {
    try {
      zip->extract(*s.member, [&](std::span<const std::uint8_t> part) { put(reinterpret_cast<const char*>(part.data()), part.size()); });
    } catch (const Refusal&) {
      throw;
    } catch (const std::exception& e) {
      throw Refusal("bad-archive", e.what());
    }
  } else {
    std::ifstream in(s.file, std::ios::binary);
    std::string buffer(1 << 20, 0);
    while (in.read(buffer.data(), std::streamsize(buffer.size())), in.gcount() > 0) put(buffer.data(), std::size_t(in.gcount()));
    if (in.bad() || !in.eof()) throw Refusal("bad-apk", "Cannot read " + s.file.string());
  }
  out.close();
  if (!out || fs::file_size(to) != s.size) throw Refusal("bad-apk", "A file changed while it was copied: " + s.name);
}

struct Gone {  // the folder the files are put together in, gone whatever happens
  fs::path folder;
  ~Gone() {
    std::error_code none;
    fs::remove_all(folder, none);
  }
};

inline std::string lower_extension(const fs::path& p) {
  auto e = p.extension().string();
  for (auto& c : e) c = char(c | 32);
  return e;
}
}  // namespace detail

// The APKs and OBBs that `picked` holds, one APK and its expansion files installed into games/<package>/<version code>.
// `picked`: an APK, a folder, or a ZIP, then more OBB files.
inline Added add(const fs::path& data, const fs::path& games, const std::vector<fs::path>& picked, const Store& store,
                 const Hooks& hooks = {}) {
  using detail::Source;
  namespace android = venture::android;
  if (picked.empty() || !fs::exists(picked.front())) throw Refusal("no-apk", "No such file");
  const auto staging = games / (".add-" + std::to_string(::getpid()));
  fs::create_directories(games);
  fs::remove_all(staging);
  const detail::Gone gone{staging};
  fs::create_directories(staging);
  const auto room = [&](std::uint64_t bytes) {
    if (!encore::fits(bytes, 0, fs::space(games).available))
      throw Refusal("space", "Not enough room for " + std::to_string(bytes) + " bytes");
  };

  std::optional<android::Archive> zip;
  std::vector<Source> apks, obbs;
  const auto file_source = [](const fs::path& p) { return Source{p.filename().string(), fs::file_size(p), p, nullptr}; };
  const auto sort_in = [&](const Source& s, const fs::path& name) {
    const auto e = detail::lower_extension(name);
    if (e == ".apk") apks.push_back(s);
    else if (e == ".obb") obbs.push_back(s);
  };
  const auto first = picked.front();
  if (fs::is_directory(first)) {
    int seen = 0;
    for (auto i = fs::recursive_directory_iterator(first, fs::directory_options::skip_permission_denied);
         i != fs::recursive_directory_iterator() && seen < 20000; ++i, ++seen) {
      if (i.depth() >= 3) i.disable_recursion_pending();
      if (i->is_regular_file()) sort_in(file_source(i->path()), i->path());
    }
  } else if (detail::lower_extension(first) == ".zip") {
    try {
      zip.emplace(first);
    } catch (const std::exception& e) {
      throw Refusal("bad-archive", e.what());
    }
    for (const auto& e : zip->entries()) {
      // a member that climbs out of its folder: the whole file is not to be trusted
      if (!safe_member(e.name)) throw Refusal("bad-archive", "Unsafe path in the archive: " + e.name);
      const fs::path name(e.name);
      sort_in({name.filename().string(), e.size, {}, &e}, name);
    }
  } else {
    apks.push_back(file_source(first));
  }
  if (apks.empty()) throw Refusal("no-apk", "No APK in " + first.string());
  if (apks.size() > 1) throw Refusal("several-apks", "More than one APK in " + first.string());

  // the APK is read where it is; one in a ZIP has to come out first
  Source apk = apks.front();
  std::uint64_t done = 0;
  if (apk.member) {
    room(apk.size);
    const auto out = staging / "app.apk";
    detail::copy(apk, &*zip, out, hooks, done, apk.size);
    apk = {apk.name, apk.size, out, nullptr};
  }
  const auto facts = read(apk.file);
  must_run_here(facts);
  hooks.lock(facts.package);

  // an APK on its own: its expansion files are beside it, as downloads lay them
  if (!zip && !fs::is_directory(first)) {
    const auto beside = first.parent_path();
    for (const auto& folder : {beside / facts.package, beside / "Android" / "obb" / facts.package, beside / "obb" / facts.package, beside}) {
      std::error_code none;
      for (const auto& f : fs::directory_iterator(folder, none))
        if (f.is_regular_file(none) && expansion_of(f.path().filename().string(), facts.package)) obbs.push_back(file_source(f.path()));
    }
  }
  for (std::size_t i = 1; i < picked.size(); ++i) {
    if (!fs::is_regular_file(picked[i]) || !expansion_of(picked[i].filename().string(), facts.package))
      throw Refusal("bad-apk", "Not an expansion file of " + facts.package + ": " + picked[i].string());
    obbs.push_back(file_source(picked[i]));
  }
  std::map<std::string, Source> expansions;
  for (const auto& o : obbs)
    if (expansion_of(o.name, facts.package)) expansions.try_emplace(o.name, o);

  // what is installed of this package
  const auto home = games / facts.package;
  std::vector<fs::path> versions;
  std::string signed_by;
  std::error_code none;
  for (const auto& v : fs::directory_iterator(home, none)) {
    const auto plan = detail::read_json(v.path() / "plan.json");
    if (plan.is_object() && venture::str(plan, "source") != "import")
      throw Refusal("from-library", facts.package + " is installed from the account's library");
    if (plan.is_object()) signed_by = venture::str(detail::read_json(v.path() / "encore.json"), "certificate");
    versions.push_back(v.path());
  }

  // whose it is (sideload_rules.h); the package's name alone goes to the public database
  const auto found = store.lookup(facts.package);
  const auto mine = store.signed_in ? store.library(facts.package) : std::nullopt;
  auto owned = Owned::unreachable;
  if (!mine && found.kind == Listing::paid && store.signed_in) owned = store.owns(found.id);
  if (const auto* word = refusal(found.kind, mine.has_value(), store.signed_in, owned, looks_sold(facts.package, facts.platform_library)))
    throw Refusal(word, "Meta's store: " + facts.package + " may not be installed from a file (" + word + ")");
  // of a title that is sold, every start asks Meta again
  std::string sold;
  if (found.kind == Listing::paid) sold = mine ? *mine : found.id;
  else if (mine && found.kind == Listing::unreachable) sold = *mine;

  std::uint64_t total = apk.size;
  for (const auto& [name, s] : expansions) total += s.size;
  room(total - done);
  const auto code = std::to_string(facts.version_code);
  const auto made = staging / code;
  fs::create_directories(made);
  const auto apk_file = made / (facts.package + ".apk");
  if (done) fs::rename(apk.file, apk_file);
  else detail::copy(apk, nullptr, apk_file, hooks, done, total);
  std::string certificate;
  try {
    certificate = signature::certificate(apk_file);
  } catch (const std::exception& e) {
    throw Refusal("signature", e.what());
  }
  if (!signed_by.empty() && certificate != signed_by)
    throw Refusal("certificate", facts.package + " is installed and was signed by another");

  Json files = Json::array();
  const auto listed_file = [&](const std::string& name, std::uint64_t size, const char* kind) {
    files.push_back({{"id", ""}, {"name", name}, {"size", size}, {"kind", kind}, {"required", true}, {"asset_type", ""},
                     {"metadata", ""}, {"language", nullptr}, {"iap_item", nullptr}});
  };
  listed_file(facts.package + ".apk", fs::file_size(apk_file), "apk");
  for (const auto& [name, s] : expansions) {
    detail::copy(s, zip ? &*zip : nullptr, made / name, hooks, done, total);
    listed_file(name, s.size, "obb");
  }
  // an update without expansion files keeps those it has, as on Android
  if (expansions.empty())
    for (const auto& v : versions)
      for (const auto& f : fs::directory_iterator(v, none)) {
        const auto name = f.path().filename().string();
        if (!f.is_regular_file(none) || !expansion_of(name, facts.package) || fs::exists(made / name)) continue;
        fs::create_hard_link(f.path(), made / name);
        listed_file(name, f.file_size(), "obb");
        total += f.file_size();
      }

  const Json plan = {{"appId", ""},       {"binaryId", ""},   {"package", facts.package},
                     {"version", facts.version.empty() ? code : facts.version}, {"versionCode", facts.version_code},
                     {"files", files},    {"installedAddons", Json::array()},   {"source", "import"}};
  const Json side = {{"label", facts.label}, {"certificate", certificate}, {"sold", sold},
                     {"checked", found.kind != Listing::unreachable}};
  detail::write(made / "encore.json", side.dump(-1, ' ', false, Json::error_handler_t::replace));
  detail::write(made / "plan.json", plan.dump(2, ' ', false, Json::error_handler_t::replace));

  // the APK's own pictures, where the store's games have theirs (the app and Steam's entry take them from there)
  const auto art = data / "art" / facts.package;
  fs::remove_all(art, none);
  try {
    const auto p = venture::android::read_presentation(apk_file);
    for (const auto& [kind, bytes] : {std::pair{"icon", &p.icon}, std::pair{"square", &p.icon}, std::pair{"landscape", &p.banner}}) {
      const std::string_view b(reinterpret_cast<const char*>(bytes->data()), bytes->size());
      if (!encore::picture_bytes(b)) continue;
      fs::create_directories(art);
      detail::write(art / kind, b);
    }
  } catch (const std::exception&) {  // no picture: its name on a colour
  }

  fs::create_directories(home);
  const auto target = home / code;
  if (fs::exists(target)) fs::rename(target, staging / "old");
  fs::rename(made, target);
  for (const auto& v : versions)
    if (v != target) fs::remove_all(v, none);
  return {facts.package, facts.label, facts.version.empty() ? code : facts.version, total};
}

// Before a start of an installed APK: nullptr, or the word of the refusal. One that the store sells is asked about each
// time, as its games are; one that could not be looked up is looked up again, and starts while that does not work.
inline const char* may_start(const fs::path& install, std::string_view package, const Store& store) {
  auto side = detail::read_json(install / "encore.json");
  if (!side.is_object()) return "not-installed";
  auto sold = venture::str(side, "sold");
  if (sold.empty()) {
    if (venture::field(side, "checked") == true) return nullptr;
    const auto found = store.lookup(std::string(package));
    if (found.kind == Listing::unreachable) return nullptr;
    side["checked"] = true;
    if (found.kind == Listing::paid) side["sold"] = sold = found.id;
    detail::write(install / "encore.json", side.dump(-1, ' ', false, Json::error_handler_t::replace));
    if (sold.empty()) return nullptr;
  }
  const auto owned = store.signed_in ? store.owns(sold) : Owned::no;
  return refusal(Listing::paid, false, store.signed_in, owned, false);
}

// The name of an installed APK, for the lists.
inline std::string label(const fs::path& install, std::string_view otherwise) {
  const auto l = venture::str(detail::read_json(install / "encore.json"), "label");
  return l.empty() ? std::string(otherwise) : l;
}
}  // namespace encore::sideload
