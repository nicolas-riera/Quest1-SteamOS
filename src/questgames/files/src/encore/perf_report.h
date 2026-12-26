// perf_report.h: the numbers of a session and the report's text (docs/game-reports.md, which names every key: nothing else is
// ever written here).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

#include "encore/outcome.h"
#include "encore/perf.h"

namespace encore {
// Pictures a second over the slowest `share` of them (one at least).
inline std::optional<double> perf_low(const Perf& p, double share) {
  if (!p.frames) return std::nullopt;
  auto want = std::uint64_t(double(p.frames) * share + 0.999999);
  want = want < 1 ? 1 : want;
  std::uint64_t taken = 0;
  double ns = 0;
  const auto take = [&](std::uint64_t count, double each) {
    const auto n = count < want - taken ? count : want - taken;
    taken += n;
    ns += double(n) * each;
  };
  if (p.over) take(p.over, double(p.over_ns) / p.over);
  for (std::size_t i = std::size(p.coarse); i-- && taken < want;)
    take(p.coarse[i], double(Perf::kFineEnd + i * Perf::kCoarseStep) + Perf::kCoarseStep / 2.0);
  for (std::size_t i = std::size(p.fine); i-- && taken < want;)
    take(p.fine[i], double(i * Perf::kFineStep) + Perf::kFineStep / 2.0);
  if (!taken || ns <= 0) return std::nullopt;
  return 1e9 * double(taken) / ns;
}
inline std::optional<double> perf_mean(const Perf& p) {
  if (!p.frames || !p.sum_ns) return std::nullopt;
  return 1e9 * double(p.frames) / double(p.sum_ns);
}

// How a session ended. `status`: the engine's; `asked`: encore-cli was asked to end it; `for_memory`: q1-memguard did.
inline const char* perf_end(int status, bool asked, bool for_memory) {
  if (for_memory) return "memory";
  if (status == Outcome::kStandsStill) return "still";
  // SIGKILL alone is SteamVR's, after its "Quit" to a game that is still there (encore/ending.h)
  if (!status || asked || status == 128 + SIGKILL) return "closed";
  return "crash";
}

struct ReportFacts {
  std::string package;
  long long version_code = 0;
  std::string system, engine;
  long seconds = 0;
  const char* end = "closed";
  std::optional<bool> spectator, room_view;
};

inline bool report_package(std::string_view s) {
  const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  if (s.size() < 3 || s.size() > 100 || !letter(s[0]) || s.find('.') == s.npos) return false;
  char before = '.';
  for (char c : s) {
    if (c == '.' ? before == '.' : !(letter(c) || (c >= '0' && c <= '9') || c == '_')) return false;
    before = c;
  }
  return before != '.';
}
inline bool report_version(std::string_view s) {
  if (s.empty() || s.size() > 24) return false;
  for (char c : s)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '+' || c == '-')) return false;
  return true;
}
inline bool report_headset(std::string_view s) {
  if (s.size() != 32) return false;
  for (char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

// The report's text, or nothing: a session that is not reported (under a minute without a crash), or a value that the server
// would refuse. `p`: nullptr when no picture was counted.
inline std::optional<std::string> report_text(const std::string& headset, const ReportFacts& f, const Perf* p) {
  const long seconds = (f.seconds < 0 ? 0 : f.seconds > 86400 ? 86400 : f.seconds) / 10 * 10;
  if (seconds < 60 && std::string_view(f.end) != "crash") return std::nullopt;
  if (!report_headset(headset) || !report_package(f.package) || !report_version(f.system) || !report_version(f.engine) ||
      f.version_code < 0 || f.version_code > 2147483647)
    return std::nullopt;
  // (snprintf's decimal point is the C locale's: encore-cli sets no other)
  const auto format = [](const char* form, auto... value) {
    char text[256];
    std::snprintf(text, sizeof(text), form, value...);
    return std::string(text);
  };
  const auto number = [&](std::optional<double> v, double most) {
    return v ? format("%.1f", *v > most ? most : *v) : std::string("null");
  };
  const auto word = [](std::optional<bool> v) { return std::string(v ? *v ? "true" : "false" : "null"); };
  const auto setting = [&](std::uint32_t v, std::uint32_t least, std::uint32_t most) {
    return v >= least && v <= most ? std::to_string(v) : std::string("null");
  };
  const bool counted = p && p->frames;
  std::string stall = "null", late = "null", covered = "null", input = "null";
  if (counted) {
    const auto ms = p->longest_ns / 1'000'000;
    stall = std::to_string(ms > 600000 ? 600000 : ms);
    late = number(100.0 * double(p->late) / double(p->frames), 100);
  }
  if (p && p->last_ns > p->first_ns) {
    const auto share = p->covered_ns * 100 / (p->last_ns - p->first_ns);
    covered = std::to_string(share > 100 ? 100 : share);
  }
  if (p && p->input) input = p->input == 2 ? "\"hands\"" : "\"controllers\"";
  return "{\"format\":1,\"headset\":\"" + headset + "\",\"package\":\"" + f.package +
         "\",\"version_code\":" + std::to_string(f.version_code) + ",\"system\":\"" + f.system + "\",\"engine\":\"" + f.engine +
         "\",\"seconds\":" + std::to_string(seconds) + ",\"fps_mean\":" + number(counted ? perf_mean(*p) : std::nullopt, 200) +
         ",\"fps_low1\":" + number(counted ? perf_low(*p, 0.01) : std::nullopt, 200) +
         ",\"fps_low01\":" + number(counted ? perf_low(*p, 0.001) : std::nullopt, 200) + ",\"stall_ms\":" + stall +
         ",\"late_percent\":" + late + ",\"end\":\"" + f.end + "\",\"settings\":{\"panel_hz\":" + setting(p ? p->panel_hz : 0, 30, 144) +
         ",\"eye_width\":" + setting(p ? p->eye_width : 0, 256, 4096) + ",\"eye_height\":" + setting(p ? p->eye_height : 0, 256, 4096) +
         ",\"spectator\":" + word(f.spectator) + ",\"room_view\":" + word(f.room_view) + ",\"dashboard_percent\":" + covered +
         ",\"input\":" + input + "}}";
}
}  // namespace encore
