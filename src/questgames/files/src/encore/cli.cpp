// encore-cli: the account, the library, the downloads and the start of a game, for the app Encore (src/encore), which has
// no code of Venture's and speaks to this program: a command, then one JSON object a line on stdout (docs/quest-games.md).
//
//   encore-cli status                     the account, the games installed
//   encore-cli sign-in                    {"url"}: Meta's page; then the oculus:// address it ends on, as a line on stdin
//   encore-cli sign-out
//   encore-cli library                    what the account owns, asked of Meta now
//   encore-cli details ID                 the version for the Quest 1 and its size
//   encore-cli install ID                 {"done","total"} until the end; stops at the end of stdin
//   encore-cli prepare [ID]               does now what the first start would do, for all the games without one; an installation and a new
//                                         engine start it by themselves
//   encore-cli remove ID                  the game's files, pictures and logs; its saves stay
//   encore-cli add PATH [OBB...]          installs an APK the user brought (a file, a folder or a ZIP with its OBBs):
//                                         {"done","total"}, then {"id","name"}; its ID is its package name from then on.
//                                         No account is needed, unless Meta's store sells the app
//   encore-cli art                        fetches pictures: on stdin a line for each game, "ID" (one for the library's page) or
//                                         "ID all" (every kind); {"art": ID} when one came, {"looked": ID} when done with it
//   encore-cli play ID [--log-level N]    asks Meta whether the account owns it, starts it, waits; stops it at SIGTERM
//   encore-cli reports [on|off|send|summary]
//                                         the performance reports (docs/game-reports.md): the user's yes or no and the number
//                                         of the headset's reports, what waits to be sent, and everybody's numbers.
//                                         {"available": false} and nothing done while there is no server's address
//
// With ENCORE_PC=1 it is the program of the window "Meta PC games" (src/metapc, docs/meta-pc-games.md): the same words for the account's PC (Rift)
// games, with an account and a folder of their own. `play` is Steam's there; these are added:
//   encore-cli owned ID                   {"entitled": true or false}: Meta's answer now, for a game that asks (src/metapc/metapc-run.c)
//   encore-cli who ID                     {"who": "..."}: the number of the account, for the same
//   encore-cli fronts FOLDER              Meta's four signed libraries into FOLDER
//
// The last line has "ok": true, or "error" (a word of kErrors, which the app translates) and "text" (English, for the log).
// The account's token is never printed, never on a command line, and stays in files of mode 0600 (common/secret_store.h).
// SPDX-License-Identifier: GPL-3.0-or-later
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>

#include "common/download/asset_files.h"
#include "common/download/manager.h"
#include "common/file_ops.h"
#include "common/http/client.h"
#include "common/launch_details.h"
#include "common/library/library.h"
#include "common/library/trial.h"
#include "common/log.h"
#include "common/meta/accounts.h"
#include "common/meta/auth.h"
#include "common/meta/store.h"
#include "common/process.h"
#include "common/saves_migration.h"
#include "encore/apk_end.h"
#include "encore/ending.h"
#include "encore/helper.h"
#include "encore/kernel.h"
#include "encore/language.h"
#include "encore/leftovers.h"
#include "encore/logs.h"
#include "encore/outcome.h"
#include "encore/pc_games.h"
#include "encore/perf_play.h"
#include "encore/prepare.h"
#include "encore/quit.h"
#include "encore/rules.h"
#include "encore/saves.h"
#include "encore/sideload.h"
#include "hle/ovrplatform/broker.h"

namespace {
using namespace venture;

volatile sig_atomic_t stopping = 0;

struct Failure : std::runtime_error {
  Failure(const char* code, const std::string& text) : std::runtime_error(text), code(code) {}
  const char* code;
};

void say(const Json& line) { std::cout << line.dump(-1, ' ', false, Json::error_handler_t::replace) << std::endl; }

struct Here {
  fs::path data = paths::data_dir();
  fs::path games = data / "games";
  fs::path art = data / "art";  // a folder a game: landscape, hero, square, portrait, logo, icon, as they came
  mutable meta::AccountVault vault{data};

  std::optional<std::pair<std::string, Session>> account() const {
    const auto index = vault.index();
    const auto* a = index.find(index.active);
    if (!a || !a->signed_in || a->needs_reauth) return std::nullopt;
    auto session = vault.load(a->key);
    if (!session || session->access_token.empty()) return std::nullopt;
    return std::pair{a->key, std::move(*session)};
  }
  std::pair<std::string, Session> signed_in() const {
    if (auto a = account()) return std::move(*a);
    throw Failure("signed-out", "No account is signed in");
  }
  std::vector<library::Install> installs() const {
    return fs::exists(games) ? library::scan(games) : std::vector<library::Install>{};
  }
  std::optional<library::Install> installed(const std::string& id) const {
    std::optional<library::Install> newest;
    for (auto& i : installs())
      if (i.plan.app_id == id && (!newest || (i.complete && !newest->complete) ||
                                  (i.complete == newest->complete && number(Json(i.plan.version_code)) >
                                                                         number(Json(newest->plan.version_code)))))
        newest = i;
    return newest;
  }
};

// The number Steam gave the game's entry (encore-setup.py's steam.json, beside the engine's data); 0: it has none.
std::uint32_t steam_entry(const Here& here, const std::string& id) {
  try {
    const auto state = paths::read_json(here.data.parent_path() / "steam.json");
    return std::uint32_t(number(field(state, id)));
  } catch (const std::exception&) {
    return 0;
  }
}

// What went wrong, as a word: a refusal of Meta's, no network, or the rest.
Failure explain(const std::exception& e, const char* otherwise) {
  if (const auto* f = dynamic_cast<const Failure*>(&e)) return *f;
  if (const auto* r = dynamic_cast<const encore::sideload::Refusal*>(&e)) return {r->word, r->what()};
  if (const auto* r = dynamic_cast<const encore::pc::Refusal*>(&e)) return {r->word, r->what()};
  if (dynamic_cast<const meta::RequestError*>(&e)) otherwise = "meta";
  return {encore::error_word(e.what(), otherwise), e.what()};
}

// The line of an app that was brought as an APK: it has no listing of Meta's.
Json local_line(const library::Install& i) {
  return {{"id", i.plan.app_id}, {"name", encore::sideload::label(i.directory, i.plan.package)}, {"local", true},
          {"install", {{"version", i.plan.version}, {"bytes", i.bytes}, {"complete", i.complete}}}};
}

// Who says whose an APK is: the account's library and its answer for one app, both Meta's, and OculusDB for which app of
// Meta's store a package name is and what it costs (only the name is sent to it, without an account).
encore::sideload::Store store_for(const Here& here) {
  encore::sideload::Store s;
  const auto account = here.account();
  const auto token = account ? account->second.access_token : std::string();
  s.signed_in = account.has_value();
  s.library = [token](const std::string& package) -> std::optional<std::string> {
    try {
      for (const auto& g : meta::Store(token).library().games)
        if (g.owned && !g.system && !g.trial_seconds && g.package == package) return g.id;
    } catch (const std::exception& e) {
      log::warn("encore", "The library did not come: {}", e.what());
    }
    return std::nullopt;
  };
  s.lookup = [](const std::string& package) {
    try {
      const auto r = http::get_oculusdb_package(package);
      return encore::sideload::listed(r.status, r.body, package);
    } catch (const std::exception& e) {
      log::warn("encore", "OculusDB cannot be asked: {}", e.what());
      return encore::sideload::Listed{};
    }
  };
  s.owns = [token](const std::string& id) {
    const auto listing = meta::Store(token).owned_listing(id);
    return !listing.games.empty() && !listing.games.front().trial_seconds ? encore::sideload::Owned::yes : encore::sideload::Owned::no;
  };
  return s;
}

int add(const Here& here, const std::vector<fs::path>& picked) {
  std::unique_ptr<FileLock> lock;
  encore::sideload::Hooks hooks;
  hooks.lock = [&](const std::string& package) {
    try {
      lock = std::make_unique<FileLock>(here.data / "locks" / ("game-" + package + ".lock"), false);
    } catch (const std::exception&) {
      throw Failure("running", "The app runs");
    }
  };
  auto said = std::chrono::steady_clock::time_point{};
  hooks.progress = [&](std::uint64_t done, std::uint64_t total) {
    if (const auto now = std::chrono::steady_clock::now(); done >= total || now - said > std::chrono::milliseconds(250)) {
      said = now;
      say({{"done", done}, {"total", total}});
    }
    // as for a download: the app closes our stdin to stop
    pollfd in{STDIN_FILENO, POLLIN, 0};
    char c;
    return !stopping && !(poll(&in, 1, 0) > 0 && read(STDIN_FILENO, &c, 1) <= 0);
  };
  const auto a = encore::sideload::add(here.data, here.games, picked, store_for(here), hooks);
  say({{"ok", true}, {"id", a.id}, {"name", a.label}, {"version", a.version}, {"bytes", a.bytes},
       {"free", fs::space(here.data).available}});
  encore::spawn_alone(paths::executable().string(), {"prepare", a.id});
  return 0;
}

Json game_line(const meta::Game& g, const library::Install* install) {
  Json j{{"id", g.id}, {"name", g.name}, {"publisher", g.publisher}};
  if (g.trial_seconds) j["trial"] = g.trial_seconds;
  if (!g.package.empty()) j["package"] = g.package;  // what the reports' summary knows a game by
  if (install) j["install"] = {{"version", install->plan.version}, {"bytes", install->bytes}, {"complete", install->complete}};
  return j;
}

// What the window knows of the reports: nothing without a server's address.
void say_reports(Json& out, const encore::Reporting& reporting) {
  const char* word = reporting.word();
  if (!word) return;
  out["reports"] = word;
  if (const auto id = reporting.reports().id()) out["report_id"] = *id;
}

int status(const Here& here) {
  Json games = Json::array();
  std::map<std::string, meta::Game> known;
  for (auto& g : library::load(here.data / "library.json")) known[g.id] = g;
  for (const auto& i : here.installs()) {
    if (i.plan.local) {
      const auto line = local_line(i);
      games.push_back({{"id", i.plan.app_id}, {"name", line["name"]}, {"local", true}, {"package", i.plan.package},
                       {"version", i.plan.version}, {"bytes", i.bytes}, {"complete", i.complete}});
      continue;
    }
    const auto g = known.find(i.plan.app_id);
    games.push_back({{"id", i.plan.app_id}, {"name", g == known.end() ? i.plan.package : g->second.name},
                     {"package", i.plan.package}, {"version", i.plan.version}, {"bytes", i.bytes}, {"complete", i.complete}});
  }
  Json out{{"ok", true}, {"installed", games}, {"free", fs::space(here.data).available}, {"art", here.art.string()}};
  if (auto a = here.account())
    out["account"] = a->second.display_name.empty() ? a->second.alias : a->second.display_name;
  say_reports(out, encore::Reporting(here.data));
  say(out);
  return 0;
}

int sign_in(const Here& here) {
  meta::Auth auth;
  say({{"url", auth.begin()}});
  std::string line;
  while (std::getline(std::cin, line)) {
    const auto callback = meta::find_callback(line);
    if (callback.empty() || !auth.accepts(callback)) {
      say({{"refused", true}});  // another address, or one of an earlier sign-in: the page may be tried again
      continue;
    }
    auto session = auth.complete(callback);
    const auto who = meta::Store(session.access_token).identity();
    session.account_id = who.account_id;
    session.alias = who.alias;
    session.display_name = who.display_name;
    here.vault.set_active(here.vault.upsert(session));
    say({{"ok", true}, {"account", who.display_name.empty() ? who.alias : who.display_name}});
    return 0;
  }
  throw Failure("cancelled", "No address came");
}

int sign_out(const Here& here) {
  for (const auto& a : here.vault.index().accounts) here.vault.sign_out(a.key);
  std::error_code ignored;
  fs::remove(here.data / "library.json", ignored);
  fs::remove(here.data / "pictures.json", ignored);
  // the account's pictures go, those of an APK stay with it
  for (const auto& folder : fs::directory_iterator(here.art, ignored))
    if (encore::app_id(folder.path().filename().string())) fs::remove_all(folder.path(), ignored);
  say({{"ok", true}});
  return 0;
}

// Which of the account's games have a version for the Quest 1. The library's answer does not say it, and most newer games have none
// (2026-12-24: their tiles could only end in an error). Each game's page does, asked as this headset: once, then kept for a month,
// or until the game has a new version. A game that Meta did not answer for stays in the list.
std::set<std::string> not_for_this_headset(const Here& here, const std::string& token, const std::vector<meta::Game>& games) {
  const auto file = here.data / "compatible.json";
  Json known = Json::object();
  try {
    if (fs::exists(file)) known = paths::read_json(file);
  } catch (const std::exception&) {
  }
  if (!known.is_object()) known = Json::object();
  const auto now = std::uint64_t(time(nullptr));
  Json kept = Json::object();
  std::vector<const meta::Game*> ask;
  for (const auto& g : games) {
    const auto& k = field(known, g.id);
    if (encore::answer_holds(str(k, "live"), number(k, "at"), g.live_version_code, now)) kept[g.id] = k;
    else ask.push_back(&g);
  }
  std::mutex lock;
  std::atomic<std::size_t> next{0}, done{0};
  {
    std::vector<std::jthread> workers;
    for (int i = 0; i < 6; ++i)
      workers.emplace_back([&] {
        const meta::Store store(token);
        for (std::size_t n; (n = next++) < ask.size() && !stopping;) {
          std::optional<bool> has;
          try {
            has = store.for_headset(ask[n]->id);
          } catch (const std::exception& e) {
            log::warn("encore", "Meta did not say whether {} is for this headset: {}", ask[n]->id, e.what());
          }
          std::lock_guard hold(lock);
          if (has) kept[ask[n]->id] = {{"has", *has}, {"at", now}, {"live", ask[n]->live_version_code}};
          say({{"done", ++done}, {"total", ask.size()}});
        }
      });
  }
  if (!ask.empty()) paths::atomic_write(file, kept.dump());
  std::set<std::string> none;
  for (const auto& [id, k] : kept.items())
    if (field(k, "has") == false) none.insert(id);
  return none;
}

int list(const Here& here) {
  const auto [key, session] = here.signed_in();
  auto snapshot = meta::Store(session.access_token).library();
  std::erase_if(snapshot.games, [](const meta::Game& g) { return !g.owned || g.system; });
  std::ranges::sort(snapshot.games, {}, &meta::Game::name);
  library::save(here.data / "library.json", snapshot.games);
  const auto installs = here.installs();
  Json pictures = Json::object();
  for (const auto& g : snapshot.games) pictures[g.id] = g.pictures;
  paths::atomic_write(here.data / "pictures.json", pictures.dump());
  // the pictures of a game that is neither the account's any more nor installed
  std::error_code none;
  for (const auto& folder : fs::directory_iterator(here.art, none))
    if (const auto id = folder.path().filename().string();
        snapshot.complete && !pictures.contains(id) && std::ranges::none_of(installs, [&](const auto& i) { return i.plan.app_id == id; }))
      fs::remove_all(folder.path(), none);
  Json games = Json::array();
  const auto none_for_it = not_for_this_headset(here, session.access_token, snapshot.games);
  for (const auto& g : snapshot.games) {
    auto i = std::ranges::find(installs, g.id, [](const auto& x) { return x.plan.app_id; });
    if (i == installs.end() && none_for_it.contains(g.id)) continue;
    games.push_back(game_line(g, i == installs.end() ? nullptr : &*i));
  }
  for (const auto& i : installs)
    if (i.plan.local) games.push_back(local_line(i));
  say({{"ok", true}, {"games", games}, {"complete", snapshot.complete}, {"free", fs::space(here.data).available}});
  return 0;
}

meta::Plan plan_for(const Session& session, const std::string& id) {
  // Meta answers for this account and for a Quest 1 (main); it refuses here a game that the account does not own
  // For a game with hundreds of add-ons (Beat Saber's songs) Meta fails to list the files with what each one costs. The plan then has the game
  // itself, its APK and expansion, and nothing else is ever fetched from it: what may have to be bought is not known (meta::File::base).
  return meta::Store(session.access_token).owned_plan(id);
}

// Refuses a game without ARM code before anything of it is downloaded. One whose APK cannot be asked is not held up by that.
void must_run_here(const Session& session, const meta::Plan& plan) {
  const auto apk = std::ranges::find(plan.files, std::string("apk"), &meta::File::kind);
  if (apk == plan.files.end() || !apk->size) return;
  std::optional<encore::sideload::Code> code;
  try {
    const auto url = meta::Store(session.access_token).download_url(*apk);
    code = encore::code_of_apk(apk->size, [&](std::uint64_t offset, std::uint64_t length) { return http::delivery_range(url, offset, length); });
    if (!code) log::warn("encore", "The end of {}'s APK is not a ZIP's", plan.package);
  } catch (const std::exception& e) {
    log::warn("encore", "The end of {}'s APK did not come: {}", plan.package, e.what());
  }
  if (const auto* word = code ? code->refusal() : nullptr) throw Failure(word, "No ARM code in the APK");
}

int details(const Here& here, const std::string& id) {
  const auto session = here.signed_in().second;
  const auto plan = plan_for(session, id);
  must_run_here(session, plan);
  say({{"ok", true}, {"version", plan.version}, {"bytes", plan.size()}, {"free", fs::space(here.data).available}});
  return 0;
}

int install(const Here& here, const std::string& id) {
  auto [key, session] = here.signed_in();
  const auto plan = plan_for(session, id);
  must_run_here(session, plan);
  fs::create_directories(here.games);
  std::uint64_t have = 0;
  if (auto partial = here.installed(id)) have = partial->bytes;
  if (!encore::fits(plan.size(), have, fs::space(here.games).available))
    throw Failure("space", "Not enough room: the game needs " + encore::pc::gigabytes(plan.size()));
  std::string name = plan.package;
  for (const auto& g : library::load(here.data / "library.json"))
    if (g.id == id) name = g.name;
  download::Manager manager(here.data, [] {}, {}, false);
  manager.set_account(key);
  manager.enqueue(id, name, here.games, session.access_token, key);
  for (std::uint64_t said = ~0ull;;) {
    const auto job = download::base_job(manager.snapshot(), id);
    if (!job) throw Failure("download", "The download is gone");
    if (job->state == download::State::failed) throw Failure(encore::error_word(job->error, "download"), job->error);
    if (job->state == download::State::complete) break;
    if (job->done != said) say({{"done", said = job->done}, {"total", job->total ? job->total : plan.size()}});
    // the app closes our stdin to stop; what came stays, and the next install goes on from there
    pollfd in{STDIN_FILENO, POLLIN, 0};
    char c;
    if (stopping || (poll(&in, 1, 250) > 0 && read(STDIN_FILENO, &c, 1) <= 0)) {
      manager.cancel_all();
      throw Failure("cancelled", "Stopped");
    }
  }
  const auto done = here.installed(id);
  if (!done || !done->complete) throw Failure("download", "The files are not complete");
  say({{"ok", true}, {"version", done->plan.version}, {"bytes", done->bytes}, {"package", done->plan.package}});
  encore::spawn_alone(paths::executable().string(), {"prepare", id});
  return 0;
}

// What the first start of a game would do, done now (encore/prepare.h). install and add start it on its own, and nothing waits for it.
void prepare_one(const Here& here, const std::string& id, bool wanted) {
  const auto may = [&] { return (wanted || encore::nobody_wears()) && encore::may_prepare(id); };
  const auto account = here.account();
  for (;; std::this_thread::sleep_for(std::chrono::seconds(5))) {
    const auto game = here.installed(id);
    if (!game || !game->complete) throw Failure("not-installed", "The game is not installed");
    if (stopping) throw Failure("cancelled", "Stopped");
    if (!may()) continue;
    // one at a time; not held while this one waits for nobody to look: a game that is installed meanwhile goes first
    const FileLock turn(here.data / "locks" / "prepare.lock");
    if (!may()) continue;
    Process process;
    process.spawn(paths::executable().parent_path() / "encore-engine",
                  encore::prepare_words(game->directory, game->plan.package, account ? account->first : std::string(), here.data, getpid()),
                  "/dev/null", false);
    bool goes_on = true;
    while (!process.wait(1000)) {
      if (goes_on && !stopping && may() && fs::exists(game->directory)) continue;
      if (goes_on) process.request_stop(), encore::end_the_others();
      else encore::kill_engine(getpid());  // it had a second
      goes_on = false;
    }
    if (goes_on) break;
    if (!fs::exists(game->directory) && !here.installed(id)) {  // removed meanwhile: what this wrote since goes too
      std::error_code none;
      fs::remove_all(here.data / "cache" / game->plan.package / game->directory.filename(), none);
      encore::remove_leftovers(here.data, here.games, game->plan.package);
    }
  }
}
int prepare(const Here& here, const std::string& id) {
  fs::create_directories(here.data / "logs");
  std::set<std::string> ids;
  if (id.empty())
    for (const auto& i : here.installs()) ids.insert(i.plan.app_id);
  else
    ids.insert(id);
  for (const auto& one : ids) try {
      prepare_one(here, one, !id.empty());
    } catch (const Failure& e) {
      if (!id.empty() || stopping) throw;
      log::warn("encore", "{} is not made ready: {}", one, e.what());  // uninstalled since, or half downloaded
    }
  say({{"ok", true}});
  return 0;
}

int remove(const Here& here, const std::string& id) {
  bool any = false;
  for (const auto& i : here.installs())
    if (i.plan.app_id == id) {
      FileLock lock(here.data / "locks" / ("game-" + i.plan.package + ".lock"), false);  // not while it runs
      library::uninstall(here.games, i);
      any = true;
      const auto left = here.installs();
      if (std::ranges::none_of(left, [&](const auto& o) { return o.plan.package == i.plan.package; }))
        encore::remove_leftovers(here.data, here.games, i.plan.package);
    }
  if (!any) throw Failure("not-installed", "The game is not installed");
  std::error_code none;
  fs::remove_all(here.art / id, none);
  say({{"ok", true}, {"free", fs::space(here.data).available}});
  return 0;
}

// One game's pictures. Nothing waits for them, and one that does not come is no error: the next look asks again, a kind that
// Meta does not have a week later.
void look(const Here& here, const Json& addresses, const std::string& id, bool all) {
  const auto folder = here.art / id;
  fs::create_directories(folder);
  const auto has = [&](const std::string& kind) { return fs::exists(folder / kind); };
  const auto given_up = [&](const std::string& kind) {
    std::error_code none;
    const auto when = fs::last_write_time(folder / (kind + ".none"), none);
    return !none && fs::file_time_type::clock::now() - when < std::chrono::days(7);
  };
  // no token and no name of the account's goes with these requests (common/http/client.cpp, get_image)
  const auto fetch = [&](const std::string& kind, const std::string& url) {
    if (!encore::picture_address(url)) return;
    try {
      const auto bytes = http::get_image(url);
      if (!encore::picture_bytes(bytes)) return;
      const auto part = folder / (kind + "." + std::to_string(current_process_id()));
      paths::atomic_write(part, bytes);
      fs::rename(part, folder / kind);
      say({{"art", id}, {"kind", kind}});
    } catch (const std::exception& e) {
      log::warn("encore", "The {} picture of {} did not come: {}", kind, id, e.what());
    }
  };
  const auto& mine = field(addresses, id);
  for (const auto& [key, name] : encore::kPictures) {
    const std::string kind(name);
    if ((all || kind == "landscape") && !has(kind)) fetch(kind, str(mine, kind));
  }
  // The library's answer often lacks the wide ones; the game's public page has them (asked without the account).
  const bool landscape = !has("landscape") && !given_up("landscape"), hero = all && !has("hero") && !given_up("hero");
  if (landscape || hero) try {
      const auto page = http::get_public("https://www.meta.com/experiences/" + id + "/");
      for (const auto& [wanted, kind, url] : {std::tuple{landscape, "landscape", meta::cover_from_page(page)},
                                              std::tuple{hero, "hero", encore::page_hero(page)}}) {
        if (wanted && url.empty()) paths::atomic_write(folder / (std::string(kind) + ".none"), "");
        if (wanted) fetch(kind, url);
      }
    } catch (const std::exception& e) {
      log::warn("encore", "The store page of {} did not come: {}", id, e.what());
    }
  // the page of the library takes what there is
  for (const std::string kind : {"hero", "square"})
    if (!all && !has("landscape") && !has("hero") && !has("square")) fetch(kind, str(mine, kind));
}

// `pictures`: who knows a game's, when the library's answer had none (Meta's for PC games).
int art(const Here& here, const std::function<Json(const std::string&)>& pictures = {}) {
  Json addresses = Json::object();
  if (const auto file = here.data / "pictures.json"; fs::exists(file)) addresses = paths::read_json(file);
  for (std::string line; !stopping && std::getline(std::cin, line);) {
    const auto id = line.substr(0, line.find(' '));
    if (!encore::app_id(id)) {
      if (encore::sideload::local_id(id)) say({{"looked", id}});  // an APK's pictures are its own
      continue;
    }
    try {
      if (pictures && !fs::exists(here.art / id / "hero")) addresses[id] = pictures(id);
      look(here, addresses, id, line.ends_with(" all"));
    } catch (const std::exception& e) {
      log::warn("encore", "Pictures of {}: {}", id, e.what());
    }
    say({{"looked", id}});
  }
  say({{"ok", true}});
  return 0;
}

int reports(const Here& here, const std::string& word) {
  const encore::Reporting reporting(here.data);
  const encore::Post post = [](const std::string& url, const fs::path& file) { return encore::curl_post(url, file); };
  if (!word.empty() && word != "on" && word != "off" && word != "send" && word != "summary") {
    say({{"error", "usage"}, {"text", "reports [on|off|send|summary]"}});
    return 2;
  }
  if (!reporting.available()) {
    say({{"ok", true}, {"available", false}});
    return 0;
  }
  Json out{{"ok", true}, {"available", true}};
  if ((word == "on" || word == "off") && !reporting.say(word == "on")) throw Failure("stopped", "The answer cannot be written");
  if (word == "send") reporting.send(post);
  if (word == "summary") {
    const auto text = reporting.summary([](const std::string& url, const fs::path& file) { return encore::curl_get(url, file); }, time(nullptr));
    if (text) out["games"] = field(Json::parse(*text), "games");
  }
  say_reports(out, reporting);
  say(out);
  return 0;
}

// What a report of this start says beside what the engine counted.
encore::ReportFacts report_facts(const library::Install& install, long seconds, time_t began) {
  encore::ReportFacts facts;
  facts.package = install.plan.package;
  facts.version_code = static_cast<long long>(number(Json(install.plan.version_code)));
  try {
    const auto system = paths::read_json("/usr/lib/quest1/components.json");
    facts.system = encore::system_version(str(system, "release"), str(system, "commit"));
  } catch (const std::exception&) {  // no report without it
  }
  facts.engine = encore::first_word(paths::executable().parent_path() / "encore.stamp");
  facts.seconds = seconds;
  facts.room_view = encore::touched_since("/dev/shm/quest1-roomview.shown", began);
  return facts;
}

// One start of a game at a time. One that still ends (a second start right after "Quit") is waited for.
std::unique_ptr<FileLock> only_start(const fs::path& file) {
  for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);;) {
    try {
      return std::make_unique<FileLock>(file, false);
    } catch (const std::exception&) {
      if (stopping || std::chrono::steady_clock::now() >= until) throw Failure("running", "The game runs already");
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

int play(const Here& here, const std::string& id, const std::string& level) {
  // an APK that was brought needs no account, unless Meta's store sells it
  const bool brought = encore::sideload::local_id(id);
  const auto account = here.account();
  if (!brought && !account) throw Failure("signed-out", "No account is signed in");
  const std::string key = account ? account->first : "local";
  const auto install = here.installed(id);
  if (!install || !install->complete) throw Failure("not-installed", "The game is not installed");
  const auto lock = only_start(here.data / "locks" / ("game-" + install->plan.package + ".lock"));
  // SteamVR shows "Up next" with the game's name and picture from here to its first frame, and ends the app before it (helper.h).
  // encore-run takes that back whatever becomes of this start.
  const auto shortcut = steam_entry(here, id);
  const auto vr_key = encore::vr_key(id, shortcut);
  const auto vr_manifest = (here.data.parent_path() / "encore.vrmanifest").string();
  setenv("ENCORE_VRDASH", "/usr/local/bin/vrdash", 0);
  const auto announced = encore::start_vrdash({"launch", vr_key, vr_manifest});
  // Meta is asked twice over the network, at once (2026-12-24): whether the account owns the game, which nothing below goes past
  // without a yes, and for the game's credentials, which are the account's own and are only handed to the game that starts.
  // An APK's plan has no number of an app of its own.
  const ovrplatform::AppIdentity identity{install->plan.local ? std::string() : install->plan.app_id, install->plan.package, install->plan.binary_id,
                                          std::int64_t(number(Json(install->plan.version_code)))};
  auto broker = std::make_shared<ovrplatform::CredentialBroker>(identity, key, ovrplatform::runtime_secret_store(key),
                                                                ovrplatform::meta_http_transport());
  auto prepared = std::async(std::launch::async, [broker] { return broker->prepare(); });
  // Asked of Meta at each start, whether or not the game itself will ask. An app that is not from the account's library
  // (plan.local) starts by the rule it was installed by (encore/sideload.h). Without an answer no game of the store starts.
  if (install->plan.local) {
    if (const auto* word = encore::sideload::may_start(install->directory, install->plan.package, store_for(here)))
      throw Failure(word, "This app may not start: " + std::string(word));
  } else {
    std::optional<meta::Game> game;
    auto listing = meta::Store(account->second.access_token).owned_listing(id);
    if (!listing.games.empty()) game = listing.games.front();
    if (!game) throw Failure("not-owned", "Meta says that this account does not own this game");
  }
  // a trial's time counts as on a headset (common/library/trial.h)
  Environment environment;
  const auto library = library::load(here.data / "library.json");
  if (auto g = std::ranges::find(library, id, &meta::Game::id); g != library.end() && g->trial_seconds) {
    const auto file = library::trial_file(here.data, key, id);
    if (library::trial_status(*g, library::read_trial(file), std::uint64_t(time(nullptr))).ended)
      throw Failure("trial", "The trial is over");
    environment.push_back({"VENTURE_TRIAL_FILE", file.string()});
    environment.push_back({"VENTURE_TRIAL_SECONDS", std::to_string(g->trial_seconds)});
  }
  if (auto error = prepared.get()) throw Failure("meta", error.message);
  // saves that came from the PC take their place now: the game does not run, and whose it is is known
  try {
    if (encore::saves::take(here.data.parent_path(), account_data_dir(here.data, key, install->plan.package), install->plan.package))
      log::info("encore", "{} has the saves that the PC app put back", install->plan.package);
  } catch (const std::exception& e) {
    log::error("encore", "The saves of {} stay where they are: {}", install->plan.package, e.what());
  }

  const auto log = here.data / "logs" / (install->plan.package + ".log");
  const auto console = here.data / "logs" / (install->plan.package + ".out");
  fs::create_directories(log.parent_path());
  library::rotate_log(log);
  library::rotate_log(console);
  for (auto [name, value] : {
           // the headset is a Quest 1 and says so; it has one screen, no window beside it
           std::pair{"VENTURE_HEADSET", "quest"}, {"VENTURE_MIRROR", "off"},
           // the size of an eye that Horizon OS gave these games, whatever SteamVR's own is: they were tuned for it. The rate is SteamVR's
           {"VENTURE_RESOLUTION", "1216x1344"},
           // textures stay as the game has them (ASTC, ETC2: this GPU's own); Venture packs decoded ones as BC7, which it lacks
           {"VENTURE_TEXTURE_COMPRESSION", "never"},
           // no sampling of every thread of the game for reports nobody reads
           {"VENTURE_HOT_SPOTS", "0"},
           {"VENTURE_LOG_LEVEL", level.c_str()}})
    environment.push_back({name, value});
  // the game is in Steam's language where it has it (encore/language.h)
  if (const char* home = getenv("HOME"))
    if (const auto tag = encore::game_language(home); !tag.empty()) environment.push_back({"VENTURE_LOCALE", tag});
  // The game's own name, for SteamVR (encore/helper.h) and for the stream of its sound
  std::string name = install->plan.package;
  if (auto g = std::ranges::find(library, id, &meta::Game::id); g != library.end() && !g->name.empty()) name = g->name;
  for (auto variable : {"ENCORE_GAME_NAME", "SDL_APP_NAME", "SDL_AUDIO_DEVICE_APP_NAME"}) environment.push_back({variable, name});
  // To SteamVR it is the game's entry in Steam's library, not the one the start came from (Encore's, from its window)
  std::vector<std::string> unset;
  if (shortcut) {
    environment.push_back({"SteamAppId", std::to_string(shortcut)});
    environment.push_back({"SteamGameId", std::to_string(encore::steam_game_id(shortcut))});
    environment.push_back({"SteamOverlayGameId", std::to_string(encore::steam_game_id(shortcut))});
  } else {
    unset = {"SteamAppId", "SteamGameId", "SteamOverlayGameId"};
  }
  environment.push_back({"ENCORE_VR_KEY", vr_key});
  environment.push_back({"ENCORE_VR_MANIFEST", vr_manifest});
  download::Manager assets(here.data, [] {}, {}, false);  // files a game asks for while it runs
  if (account) assets.set_account(key);
  const auto on_demand = download::asset_launcher_handler(assets, here.data, here.games, install->directory, key);
  const auto engine = paths::executable().parent_path() / "encore-engine";
  std::optional<int> exit;
  encore::wait_helper(announced, std::chrono::seconds(9));  // the app before this one ends first
  if (stopping) throw Failure("cancelled", "Stopped");
  const auto began = time(nullptr);
  const encore::Reporting reporting(here.data);
  for (int starts = 1;; ++starts) {
    Process process;
    const auto since = std::chrono::steady_clock::now();
    const auto start_time = time(nullptr);
    // what the engine counts its pictures into, for the report of this start (encore/perf.h); without one it counts nothing
    const auto perf = reporting.begin(install->plan.local, getpid());
    const auto note = here.data / "own-gles.tries";
    const auto noted = encore::note_of(note);
    auto variables = environment;
    auto removed = unset;
    if (perf.empty()) removed.push_back("ENCORE_PERF");
    else variables.push_back({"ENCORE_PERF", perf});
    process.spawn(engine,
                  {"--game", install->directory.string(), "--package", install->plan.package, "--log", log.string(), "--account", key,
                   "--parent-pid", std::to_string(current_process_id())},
                  console, false,
                  [&](const Json& request) {
                    const auto op = str(request, "op");
                    // without Meta's full list, whether a file is paid for is unknown: it is not fetched (docs/quest-games.md, "Ownership")
                    if (op == "asset.download" && (!install->plan.assets_complete || install->plan.local)) return Json{{"ok", false}};
                    if (op.starts_with("asset.")) return on_demand(request);
                    if (op == "launch_details") return Json{{"details", launch_details_json(LaunchDetails{})}};  // from the library, as pressed there
                    if (op == "launch_other_app") return Json{{"success", false}};
                    return broker->handle(request);
                  },
                  variables, removed);
    encore::start_vrdash({"hold", vr_key, std::to_string(getpid())});  // "Up next" to the first frame; ends by itself
    if (starts == 1) say({{"started", true}, {"log", log.string()}});
    std::optional<std::chrono::steady_clock::time_point> asked;
    while (!(exit = process.wait(50))) {
      if (!stopping) continue;
      if (!asked) {
        process.request_stop();
        asked = std::chrono::steady_clock::now();
      } else if (std::chrono::steady_clock::now() - *asked > encore::kKillAfter) {
        venture::log::error("play", "The engine did not end: killed");
        encore::kill_engine(getpid());
      }
    }
    encore::take_back_note({*exit, stopping != 0}, note, noted);
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - since).count();
    if (!perf.empty()) {
      // not the game's end: Meta refused it, or SteamVR itself went away
      const bool games = !library::refused_entitlement(log) && (!*exit || stopping || encore::steamvr_runs());
      if (reporting.end(perf, report_facts(*install, long(seconds), start_time), *exit, stopping != 0,
                        encore::ended_for_memory(start_time), games))
        encore::spawn_alone(paths::executable().string(), {"reports", "send"});
    }
    if (stopping || !encore::Outcome::again(*exit, long(seconds), starts)) break;
    venture::log::warn("play", "The game stood still {} s after its start: started again", seconds);
    library::rotate_log(log);  // the log of the start that failed stays, as the one before
    library::rotate_log(console);
  }
  const auto tail = runtime_failure_tail(log, console);
  if (library::refused_entitlement(log)) throw Failure("not-owned", "The game closed: Meta says that this account does not own it");
  if (const auto* word = encore::ending_word({*exit, stopping != 0, encore::ended_for_memory(began), encore::steamvr_runs()}, tail))
    throw Failure(word, library::runtime_failure(tail, *exit));
  say({{"ok", true}, {"exit", *exit}});
  return 0;
}

// --- the account's PC games (encore/pc_games.h)
namespace pc = encore::pc;
Json pc_line(const pc::Installed& i) {
  return {{"id", i.id}, {"name", i.name}, {"version", i.version}, {"bytes", i.bytes}, {"complete", i.complete}, {"program", i.program}, {"arguments", i.arguments}};
}
int pc_status(const Here& here) {
  Json games = Json::array();
  for (const auto& i : pc::installed(here.data)) games.push_back(pc_line(i));
  Json out{{"ok", true}, {"installed", games}, {"free", fs::space(here.data).available}, {"art", here.art.string()}};
  if (auto a = here.account()) out["account"] = a->second.display_name.empty() ? a->second.alias : a->second.display_name;
  say(out);
  return 0;
}
int pc_library(const Here& here) {
  const auto session = here.signed_in().second;
  auto all = pc::library(meta::Store(session.access_token));
  std::ranges::sort(all, {}, &meta::Game::name);
  const auto here_now = pc::installed(here.data);
  Json games = Json::array();
  for (const auto& g : all) {
    Json line{{"id", g.id}, {"name", g.name}, {"publisher", g.publisher}};
    if (const auto i = std::ranges::find(here_now, g.id, &pc::Installed::id); i != here_now.end()) line["install"] = pc_line(*i);
    games.push_back(line);
  }
  say({{"ok", true}, {"games", games}, {"complete", true}, {"free", fs::space(here.data).available}});
  return 0;
}
int pc_details(const Here& here, const std::string& id) {
  const auto session = here.signed_in().second;
  const auto item = pc::item(meta::Store(session.access_token), id);
  if (pc::owned(item, id) != true) throw Failure("not-owned", "Meta does not say that this account owns this game");
  const auto build = pc::latest(item);
  say({{"ok", true}, {"version", build.version}, {"bytes", build.bytes}, {"free", fs::space(here.data).available}});
  return 0;
}
int pc_install(const Here& here, const std::string& id) {
  const auto session = here.signed_in().second;
  const auto item = pc::item(meta::Store(session.access_token), id);
  if (pc::owned(item, id) != true) throw Failure("not-owned", "Meta does not say that this account owns this game");
  const auto build = pc::latest(item);
  const FileLock turn(here.data / "locks" / ("game-" + id + ".lock"), false);
  pc::Installed mine{id, str(item, "display_name"), build.id, build.version, {}, {}, 0, false};
  bool same = false;
  for (const auto& i : pc::installed(here.data)) same |= i.id == id && i.build == build.id;
  const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> c(curl_easy_init(), curl_easy_cleanup);
  const auto list = pc::manifest(c.get(), session.access_token, build.id);
  mine.program = pc::place(str(list, "launchFile")), mine.arguments = str(list, "launchParameters");
  if (mine.program.empty() || !pc::windows_program(mine.program)) throw Failure("no-pc-version", "Meta's list names no Windows program to start");
  for (const auto& [name, f] : field(list, "files").items()) mine.bytes += number(field(f, "size"));
  fs::create_directories(pc::folder(here.data, id));
  pc::note(here.data, mine);
  pc::files(list, build.id, session.access_token, pc::folder(here.data, id), same, [](std::uint64_t done, std::uint64_t total) {
    static std::uint64_t said = ~0ull;
    if (done != said) say({{"done", said = done}, {"total", total}});
    // the app closes our stdin to stop; what is whole stays, and the next install goes on from there
    pollfd in{STDIN_FILENO, POLLIN, 0};
    char b;
    return !stopping && !(poll(&in, 1, 0) > 0 && read(STDIN_FILENO, &b, 1) <= 0);
  });
  if (!fs::is_regular_file(pc::folder(here.data, id) / mine.program)) throw Failure("download", "The game's program is not among its files");
  pc::fronts(here.data / "fronts");  // small, and the first start needs no network for them
  mine.complete = true;
  pc::note(here.data, mine);
  say({{"ok", true}, {"version", mine.version}, {"bytes", mine.bytes}, {"free", fs::space(here.data).available}});
  return 0;
}
int pc_remove(const Here& here, const std::string& id) {
  const FileLock turn(here.data / "locks" / ("game-" + id + ".lock"), false);  // not while it is installed or runs (metapc-run)
  if (!fs::exists(pc::record(here.data, id))) throw Failure("not-installed", "The game is not installed");
  fs::remove_all(pc::folder(here.data, id));
  fs::remove(pc::record(here.data, id));
  std::error_code none;
  fs::remove_all(here.art / id, none);
  say({{"ok", true}, {"free", fs::space(here.data).available}});  // its saves are in its own Windows folder, which stays (metapc-run)
  return 0;
}
int pc_ask(const Here& here, const std::string& what, const std::string& id) {
  const auto item = pc::item(meta::Store(here.signed_in().second.access_token), id);
  if (what == "who") {
    const auto who = pc::who(item);
    if (who.empty()) throw Failure("meta", "Meta did not say who plays");
    say({{"who", who}});
  } else {
    const auto yes = pc::owned(item, id);
    if (!yes) throw Failure("meta", "Meta did not say whether the game is owned");
    say({{"entitled", *yes}});
  }
  return 0;
}
int pc_main(const Here& here, const std::string& command, const std::string& id, const char*& otherwise) {
  meta::set_store_headset("RIFT");
  if (command == "status") return pc_status(here);
  if (command == "sign-in") return sign_in(here);
  if (command == "sign-out") return sign_out(here);
  if (command == "library") return pc_library(here);
  if (command == "art") {
    const auto account = here.account();
    const meta::Store store(account ? account->second.access_token : std::string());
    return art(here, [&](const std::string& game) { return account ? Json(meta::card(pc::item(store, game)).pictures) : Json::object(); });
  }
  if (command == "fronts" && !id.empty()) return otherwise = "download", pc::fronts(id), say({{"ok", true}}), 0;
  if (command == "reports") return say({{"ok", true}, {"available", false}}), 0;
  if (encore::app_id(id)) {
    if (command == "details") return pc_details(here, id);
    if (command == "install") return otherwise = "download", pc_install(here, id);
    if (command == "remove") return otherwise = "remove", pc_remove(here, id);
    if (command == "owned" || command == "who") return pc_ask(here, command, id);
  }
  say({{"error", "usage"}, {"text", "see the head of src/encore/cli.cpp"}});
  return 2;
}
}  // namespace

int main(int argc, char** argv) {
  umask(077);
  signal(SIGPIPE, SIG_IGN);
  struct sigaction action{};
  action.sa_handler = [](int) { stopping = 1; };
  sigaction(SIGTERM, &action, nullptr);
  sigaction(SIGINT, &action, nullptr);
  const std::string command = argc > 1 ? argv[1] : "", id = argc > 2 ? argv[2] : "";
  const bool needs_id = command == "details" || command == "install" || command == "remove" || command == "play";
  const bool brought = (command == "remove" || command == "play") && encore::sideload::local_id(id);
  if (needs_id && !encore::app_id(id) && !brought) {
    say({{"error", "usage"}, {"text", command + " needs the number of a game"}});
    return 2;
  }
  if (!encore::on_our_kernel()) {
    say({{"error", "kernel"}, {"text", encore::kOtherKernel}});
    return 1;
  }
  const char* otherwise = "meta";
  try {
    Here here;
    fs::create_directories(here.data / "locks");
    if (encore::logs_wanted()) {
      const auto log_file = here.data / "encore-cli.log";  // 1 MB and an older one, as every log here (docs/rootfs-build.md)
      if (std::error_code none; fs::file_size(log_file, none) > (1u << 20) && !none) library::rotate_log(log_file);
      log::set_file(log_file.string());
    }
    if (const char* windows = getenv("ENCORE_PC"); windows && *windows) return pc_main(here, command, id, otherwise);
    // the version made for this headset, not a newer Quest's
    meta::set_store_headset("MONTEREY");
    if (command == "status") return status(here);
    if (command == "reports") return reports(here, id);
    if (command == "sign-in") return sign_in(here);
    if (command == "sign-out") return sign_out(here);
    if (command == "library") return list(here);
    if (command == "art") return art(here);
    if (command == "details") return details(here, id);
    if (command == "add" && argc > 2) return otherwise = "bad-apk", add(here, {argv + 2, argv + argc});
    if (command == "install") return otherwise = "download", install(here, id);
    if (command == "prepare") return otherwise = "stopped", prepare(here, id);
    if (command == "remove") return otherwise = "remove", remove(here, id);
    if (command == "play") {
      otherwise = "stopped";
      return play(here, id, argc > 4 && std::string(argv[3]) == "--log-level" ? argv[4] : "2");
    }
    say({{"error", "usage"}, {"text", "see the head of src/encore/cli.cpp"}});
    return 2;
  } catch (const std::exception& e) {
    const auto f = explain(e, otherwise);
    log::error("encore", "{}: {}", command, f.what());
    say({{"error", f.code}, {"text", f.what()}});
    return 1;
  }
}
