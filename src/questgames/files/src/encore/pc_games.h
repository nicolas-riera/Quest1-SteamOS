// The PC (Rift) versions of the games an account owns in Meta's store, for the window "Meta PC games" (src/metapc, docs/meta-pc-games.md): encore-cli with
// ENCORE_PC=1. What Meta lists for the account, the newest build of a game, its files piece by piece, and Meta's own small libraries that a game
// wants to see. Nothing here says that a game is owned: Meta is asked, each time (owned).
// The names of Meta's documents and the two addresses of its delivery server are those that RiftLift uses too (github.com/Villagers654/RiftLift,
// GPL-3.0): the manifest and the pieces of a build, and the package of the PC runtime.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <curl/curl.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <unistd.h>
#include <zlib.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "common/file_ops.h"
#include "common/http/client.h"
#include "common/log.h"
#include "common/meta/store.h"
#include "common/paths.h"
#include "encore/pc_rules.h"
#include "encore/rules.h"

namespace encore::pc {
using namespace venture;

struct Refusal : std::runtime_error {
  Refusal(const char* word, const std::string& text) : std::runtime_error(text), word(word) {}
  const char* word;
};

// What is known of an installed game: games/ID.json beside its folder games/ID. `complete` is written last.
struct Installed {
  std::string id, name, build, version, program, arguments;
  std::uint64_t bytes = 0;
  bool complete = false;
};
inline fs::path folder(const fs::path& data, const std::string& id) { return data / "games" / id; }
inline fs::path record(const fs::path& data, const std::string& id) { return data / "games" / (id + ".json"); }
inline void note(const fs::path& data, const Installed& i) {
  fs::create_directories(data / "games");
  paths::atomic_write(record(data, i.id), Json{{"id", i.id}, {"name", i.name}, {"build", i.build}, {"version", i.version}, {"program", i.program},
                                              {"arguments", i.arguments}, {"bytes", i.bytes}, {"complete", i.complete}}.dump());
}
inline std::vector<Installed> installed(const fs::path& data) {
  std::vector<Installed> all;
  std::error_code none;
  for (const auto& f : fs::directory_iterator(data / "games", none)) try {
      if (f.path().extension() != ".json" || !app_id(f.path().stem().string())) continue;
      const auto j = paths::read_json(f.path());
      Installed i{f.path().stem().string(), str(j, "name"), str(j, "build"), str(j, "version"), str(j, "program"), str(j, "arguments"),
                  number(field(j, "bytes")), field(j, "complete") == true};
      if (fs::is_directory(folder(data, i.id))) all.push_back(std::move(i));
    } catch (const std::exception&) {  // not one of ours, or half written: as if it were not there
    }
  return all;
}

inline Json item(const meta::Store& store, const std::string& id) {
  const Json r = store.query("6549406941839522", {{"itemId", id}, {"hmdType", "RIFT"}});
  return field(field(r, "data"), "item");
}
// Meta's own yes or no for this account, now. Anything else is no answer.
inline std::optional<bool> owned(const Json& item, const std::string& id) {
  const auto& e = field(item, "is_viewer_entitled");
  if (str(item, "id") != id || !e.is_boolean()) return std::nullopt;
  return e.get<bool>();
}
// The number of the account that plays, for a game that asks who is there.
inline std::string who(const Json& item) {
  auto id = str(field(field(field(item, "current_offer"), "viewer"), "user"), "id");
  if (id.empty()) {  // a game that is no longer offered: what is owned is named "ACCOUNT:GAME"
    const auto e = str(field(item, "viewer_entitlement"), "id");
    id = e.substr(0, e.find(':'));
  }
  return app_id(id) ? id : std::string();
}
struct Build {
  std::string id, version;
  std::uint64_t bytes = 0;  // on the storage
};
inline Build latest(const Json& item) {
  const auto& b = field(item, "latest_supported_binary");
  if (str(b, "__typename") != "PCBinary" || !app_id(str(b, "id"))) throw Refusal("no-pc-version", "Meta has no PC version of this game");
  return {str(b, "id"), str(b, "version"), std::max(number(field(b, "total_installed_space")), number(field(b, "size")))};
}

// Every PC game in what Meta lists for the account.
inline std::vector<meta::Game> library(const meta::Store& store) {
  const Json r = store.query("4850747515044496");
  std::vector<meta::Game> games;
  std::set<std::string> seen;
  const std::function<void(const Json&, int)> look = [&](const Json& j, int deep) {
    if (deep > 12) return;
    if (j.is_object()) {
      if (app_id(str(j, "id")) && !str(j, "display_name").empty() && str(j, "platform") == "PC" && seen.insert(str(j, "id")).second) games.push_back(meta::card(j));
      for (const auto& [k, v] : j.items())
        if (v.is_structured()) look(v, deep + 1);
    } else if (j.is_array()) {
      for (const auto& v : j) look(v, deep + 1);
    }
  };
  look(field(r, "data"), 0);
  return games;
}

// --- Meta's delivery server. An address may hold the account's token: it is never logged, and goes to that server alone (delivery, pc_rules.h).
inline std::string fetch(CURL* c, const std::string& address, const std::string& range, long& code) {
  std::string got;
  code = 0;
  if (!delivery(address)) return got;
  curl_easy_reset(c);
  http::use_system_ca(c);
  curl_easy_setopt(c, CURLOPT_URL, address.c_str());
  curl_easy_setopt(c, CURLOPT_WRITEDATA, &got);
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char* p, std::size_t s, std::size_t n, void* to) -> std::size_t {
    auto& all = *static_cast<std::string*>(to);
    if (all.size() + s * n > 128u << 20) return 0;
    all.append(p, s * n);
    return s * n;
  });
  if (!range.empty()) curl_easy_setopt(c, CURLOPT_RANGE, range.c_str());
  curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
  curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
  curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1000L);
  curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
  const auto e = curl_easy_perform(c);
  curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
  if (e == CURLE_COULDNT_RESOLVE_HOST || e == CURLE_COULDNT_CONNECT) code = -1;
  else if (e != CURLE_OK) log::warn("encore", "Meta's delivery server: {}", curl_easy_strerror(e));  // never the address
  return e == CURLE_OK && code == (range.empty() ? 200 : 206) ? got : std::string();
}
inline std::string sha256(std::string_view s) {
  unsigned char d[32];
  unsigned n = 0;
  EVP_Digest(s.data(), s.size(), d, &n, EVP_sha256(), nullptr);
  std::string o;
  for (unsigned i = 0; i < n; ++i) o += "0123456789abcdef"[d[i] >> 4], o += "0123456789abcdef"[d[i] & 15];
  return o;
}
inline std::string sha256_of(const fs::path& file) {
  const int fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return {};
  const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> x(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  EVP_DigestInit_ex(x.get(), EVP_sha256(), nullptr);
  std::vector<char> b(1 << 20);
  for (ssize_t n; (n = read(fd, b.data(), b.size())) > 0;) EVP_DigestUpdate(x.get(), b.data(), std::size_t(n));
  close(fd);
  unsigned char d[32];
  unsigned n = 0;
  EVP_DigestFinal_ex(x.get(), d, &n);
  std::string o;
  for (unsigned i = 0; i < n; ++i) o += "0123456789abcdef"[d[i] >> 4], o += "0123456789abcdef"[d[i] & 15];
  return o;
}
// `bits`: 15 for a piece of a file (zlib), -15 for what is in a ZIP. Empty when it is not that, or more than `most`.
inline std::string inflated(std::string_view z, int bits, std::size_t most) {
  z_stream s{};
  if (inflateInit2(&s, bits) != Z_OK) return {};
  std::string o;
  s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(z.data())), s.avail_in = uInt(z.size());
  int e = Z_OK;
  while (e == Z_OK && o.size() <= most) {  // one byte of room more than it takes: the end is said only after the last one
    const auto had = o.size();
    o.resize(std::min(most + 1, had + (1u << 20)));
    s.next_out = reinterpret_cast<Bytef*>(o.data() + had), s.avail_out = uInt(o.size() - had);
    e = inflate(&s, Z_NO_FLUSH);
    o.resize(o.size() - s.avail_out);
    if (e == Z_OK && o.size() == had) break;
  }
  inflateEnd(&s);
  return e == Z_STREAM_END && o.size() <= most ? o : std::string();
}

inline constexpr const char* kPackage = "https://securecdn.oculus.com/binaries/download/?id=";

// The files of a build and their pieces: a ZIP with one JSON file.
inline Json manifest(CURL* c, const std::string& token, const std::string& build) {
  long code = 0;
  const auto zip = fetch(c, kPackage + build + "&access_token=" + token + "&get_manifest=1", {}, code);
  if (code == -1) throw Refusal("offline", "Meta's server is not reached");
  const auto at = first_in_zip(zip);
  const auto text = at ? inflated(std::string_view(zip).substr(at), -15, 128u << 20) : std::string();
  auto j = Json::parse(text, nullptr, false);
  if (!j.is_object() || !field(j, "files").is_object()) throw Refusal("meta", "The list of the game's files did not come (HTTP " + std::to_string(code) + ")");
  return j;
}

// Meta's own signed libraries (kFronts) into `to`: four files out of its PC runtime, 0.4 MB of 154, each with the checksum it is known by.
inline void fronts(const fs::path& to) {
  fs::create_directories(to);
  const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> c(curl_easy_init(), curl_easy_cleanup);
  for (const auto& f : kFronts) {
    const auto path = to / f.name;
    if (sha256_of(path) == f.sha256) continue;
    long code = 0;
    const auto part = fetch(c.get(), kPackage + std::string(kRuntime), std::to_string(f.at) + "-" + std::to_string(f.at + f.packed + 511), code);
    const auto at = first_in_zip(part);
    const auto whole = at ? inflated(std::string_view(part).substr(at), -15, f.size) : std::string();
    if (sha256(whole) != f.sha256) throw Refusal(code == -1 ? "offline" : "download", std::string("Meta's ") + f.name + " did not come as it is known");
    paths::atomic_write(path, whole);
  }
}

struct Piece {
  std::size_t file;
  std::uint64_t at, size;
  std::string sha;
};
struct Whole {
  fs::path path;
  std::atomic<int> left{0};
};
// The files of `list` into `to`. `go(done, total)`: a few times a second; false stops, and what is whole stays for the next time. Every piece has the
// checksum of the list; a file has its name only once all of it is there. `known`: what is there was made from this same list.
inline void files(const Json& list, const std::string& build, const std::string& token, const fs::path& to, bool known,
                  const std::function<bool(std::uint64_t, std::uint64_t)>& go) {
  std::vector<std::unique_ptr<Whole>> wholes;
  std::vector<Piece> pieces;
  std::uint64_t total = 0, have = 0;
  struct Todo {
    fs::path path;
    std::uint64_t size;
    const Json* of;
  };
  std::vector<Todo> todo;
  for (const auto& [name, f] : field(list, "files").items()) {
    const auto inside = place(name);
    if (inside.empty()) throw Refusal("meta", "The list names a place outside the game's folder");
    const auto size = number(field(f, "size"));
    const auto path = to / inside;
    total += size;
    std::error_code none;
    if (fs::is_regular_file(path, none) && fs::file_size(path, none) == size && (known || sha256_of(path) == str(f, "sha256"))) have += size;
    else todo.push_back({path, size, &f});
  }
  if (!fits(total, have, fs::space(to).available)) throw Refusal("space", "Not enough room: " + gigabytes(total - have) + " are still to be fetched, and that much is not free");
  for (const auto& t : todo) {
    const auto each = number(field(*t.of, "segmentSize"));
    if (t.size && (!each || each > 64u << 20)) throw Refusal("meta", "The list has pieces of an unknown size");
    fs::create_directories(t.path.parent_path());
    const int fd = open((t.path.string() + ".part").c_str(), O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
    const bool made = fd >= 0 && !ftruncate(fd, off_t(t.size));
    if (fd >= 0) close(fd);
    if (!made) throw Refusal("space", "A file cannot be made");
    auto w = std::make_unique<Whole>();
    w->path = t.path;
    std::uint64_t at = 0;
    for (const auto& s : field(*t.of, "segments")) {
      const auto sha = s.is_array() && s.size() > 1 && s[1].is_string() ? s[1].get<std::string>() : std::string();
      if (!checksum(sha) || at >= t.size) throw Refusal("meta", "The list has a piece that is not known");
      const auto size = std::min(each, t.size - at);
      pieces.push_back({wholes.size(), at, size, sha});
      at += size, w->left++;
    }
    if (at != t.size) throw Refusal("meta", "The pieces of a file are not its size");
    if (!w->left) fs::rename(t.path.string() + ".part", t.path);
    wholes.push_back(std::move(w));
  }
  std::atomic<std::size_t> next{0};
  std::atomic<std::uint64_t> done{have};
  std::atomic<bool> stop{false};
  std::atomic<int> working{0};
  std::mutex lock;
  std::condition_variable changed;
  std::string wrong;
  const char* word = "download";
  const auto work = [&] {
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> c(curl_easy_init(), curl_easy_cleanup);
    for (std::size_t n; !stop && (n = next++) < pieces.size();) {
      const auto& p = pieces[n];
      auto& w = *wholes[p.file];
      std::string data;
      long code = 0;
      for (int turn = 0; turn < 5 && !stop && data.empty(); ++turn) {
        for (int i = 0; i < turn * 20 && !stop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const auto z = fetch(c.get(), "https://securecdn.oculus.com/binaries/segment/?access_token=" + token + "&binary_id=" + build + "&segment_sha256=" + p.sha, {}, code);
        data = z.size() == p.size && sha256(z) == p.sha ? z : inflated(z, 15, p.size);
        if (data.size() != p.size || sha256(data) != p.sha) data.clear();
        if (code == 401 || code == 403 || code == 404) break;
      }
      const int fd = data.empty() ? -1 : open((w.path.string() + ".part").c_str(), O_WRONLY | O_CLOEXEC);
      std::size_t put = 0;
      for (ssize_t k; fd >= 0 && put < data.size() && (k = pwrite(fd, data.data() + put, data.size() - put, off_t(p.at + put))) > 0;) put += std::size_t(k);
      if (fd >= 0) close(fd);
      if (put != p.size) {
        const std::lock_guard hold(lock);
        if (stop.exchange(true)) break;
        word = code == -1 ? "offline" : code == 401 ? "signed-out" : data.empty() ? "download" : "space";
        wrong = "A piece of " + w.path.filename().string() + " did not come (HTTP " + std::to_string(code) + ")";
        break;
      }
      if (!--w.left) fs::rename(w.path.string() + ".part", w.path);
      done += p.size;
    }
    --working;
    changed.notify_one();
  };
  {
    std::vector<std::jthread> workers;
    for (int i = 0; i < 4; ++i) ++working, workers.emplace_back(work);
    std::unique_lock hold(lock);
    while (working) {
      changed.wait_for(hold, std::chrono::milliseconds(250));
      hold.unlock();
      if (!go(done, total)) stop = true;
      hold.lock();
    }
  }
  if (!wrong.empty()) throw Refusal(word, wrong);
  if (stop) throw Refusal("cancelled", "Stopped");
}
}  // namespace encore::pc
