// The counting, the report's text and the sending of a game's performance report (docs/game-reports.md), on the PC.
// The text made here must be server/reports/tests/sample-report.json, which the server's tests read too: the two sides are held
// to one another.
#undef NDEBUG
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <cassert>
#include <chrono>
#include <cmath>
#include <set>
#include <thread>

#include "../files/src/encore/perf_play.h"

using namespace encore;
namespace fs = std::filesystem;
constexpr std::uint64_t ms = 1'000'000, period = 13'888'889;  // 72 Hz

static std::string read(const fs::path& file) {
  std::ifstream in(file);
  return {std::istreambuf_iterator<char>(in), {}};
}

// Every key of the text, "settings.x" for those inside.
static std::set<std::string> keys(const std::string& json) {
  std::set<std::string> out;
  std::string inside;
  for (std::size_t i = 0; i < json.size(); ++i) {
    if (json[i] == '}') inside.clear();
    if (json[i] != '"') continue;
    const auto end = json.find('"', i + 1);
    const auto name = json.substr(i + 1, end - i - 1);
    i = end;
    if (json[end + 1] != ':') continue;
    assert(out.insert(inside + name).second);
    if (name == "settings") inside = "settings.";
  }
  return out;
}

// One answer of an HTTP server on 127.0.0.1; what was asked is left in `asked`.
static std::pair<int, std::thread> serve_once(const char* answer, std::string& asked) {
  const int s = socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0 && listen(s, 1) == 0);
  socklen_t n = sizeof(a);
  getsockname(s, reinterpret_cast<sockaddr*>(&a), &n);
  return {ntohs(a.sin_port), std::thread([s, answer, &asked] {
            const int c = accept(s, nullptr, nullptr);
            char buf[4096];
            const char* until = asked == "GET" ? "\r\n\r\n" : "}";
            asked.clear();
            while (asked.find(until) == asked.npos) {
              const auto got = recv(c, buf, sizeof(buf), 0);
              if (got <= 0) break;
              asked.append(buf, std::size_t(got));
            }
            assert(send(c, answer, strlen(answer), 0) > 0);
            close(c);
            close(s);
          })};
}

int main() {
  char made[] = "/tmp/test-perf-XXXXXX";
  const fs::path tmp = mkdtemp(made);

  // the histogram, through its file: 10 s of loading, then 1000 pictures at 72 Hz but for 10 of 40 ms and one of 400 ms
  const auto file = (tmp / "perf").string();
  assert(perf_create(file));
  Perf* p = perf_map(file.c_str());
  assert(p && !perf_map("") && !perf_map((tmp / "none").c_str()));
  std::uint64_t now = 1000 * ms;
  p->frame(now, period, false);
  for (int i = 0; i < 20; ++i) p->frame(now += 500 * ms, period, false);  // loading: 10 s
  assert(p->frames == 1 && p->longest_ns == 500 * ms);                    // (the one that ends it)
  *p = Perf{};
  now = 1000 * ms;
  p->frame(now, period, false);
  p->frame(now += Perf::kLoading, period, false);
  p->frames = p->late = p->sum_ns = p->longest_ns = p->over_ns = 0, p->over = 0;
  for (int i = 0; i < 989; ++i) p->frame(now += period, period, false);
  for (int i = 0; i < 10; ++i) p->frame(now += 40 * ms, period, false);
  p->frame(now += 400 * ms, period, false);
  // the dashboard for 5 s, and the headset off for a minute: neither is a stall nor a late picture
  for (int i = 0; i < 360; ++i) p->frame(now += period, period, true);
  p->frame(now += period, period, false);
  p->pause();
  p->frame(now += 60'000 * ms, period, false);
  assert(p->frames == 1000 && p->late == 11 && p->longest_ns == 400 * ms && p->panel_hz == 72);
  p->eye_width = 1216, p->eye_height = 1344, p->input = 1;
  Perf got;
  assert(perf_take(file, got) && !fs::exists(file) && !perf_take(file, got));
  const double mean = *perf_mean(got);
  assert(std::abs(mean - 1000 / (989 * 13.888889 + 400 + 400) * 1000) < 0.1);
  assert(std::abs(*perf_low(got, 0.01) - 10 / (400 + 9 * 40.125) * 1000) < 0.5);  // the 10 slowest
  assert(std::abs(*perf_low(got, 0.001) - 2.5) < 0.01);                          // the slowest
  assert(!perf_low(Perf{}, 0.01) && !perf_mean(Perf{}));

  // how it ended
  assert(std::string(perf_end(0, false, false)) == "closed");
  assert(std::string(perf_end(1, true, false)) == "closed");
  assert(std::string(perf_end(128 + SIGKILL, false, false)) == "closed");
  assert(std::string(perf_end(128 + SIGKILL, false, true)) == "memory");
  assert(std::string(perf_end(128 + SIGSEGV, false, false)) == "crash");
  assert(std::string(perf_end(Outcome::kNoPicture, false, false)) == "crash");
  assert(std::string(perf_end(Outcome::kStandsStill, false, false)) == "still");

  // the text: these keys and no other
  const std::string headset = "0123456789abcdef0123456789abcdef";
  ReportFacts facts{"com.example.game", 42, "0.1.0", "0.3.3", 1234, "closed", false, std::nullopt};
  const auto text = *report_text(headset, facts, &got);
  const std::set<std::string> allowed{"format", "headset", "package", "version_code", "system", "engine", "seconds", "fps_mean",
      "fps_low1", "fps_low01", "stall_ms", "late_percent", "end", "settings", "settings.panel_hz", "settings.eye_width",
      "settings.eye_height", "settings.spectator", "settings.room_view", "settings.dashboard_percent", "settings.input"};
  assert(keys(text) == allowed);
  assert(text.size() < 2048 && text.find("\"seconds\":1230,") != text.npos && text.find("\"room_view\":null") != text.npos);
  const auto sample = read(fs::path(__FILE__).parent_path() / "../../../server/reports/tests/sample-report.json");
  if (sample != text + "\n") {
    std::printf("not the sample:\n%s\n", text.c_str());
    return 1;
  }
  // no pictures: unknown numbers, the same keys
  facts.seconds = 20, facts.end = "crash";
  const auto empty = *report_text(headset, facts, nullptr);
  assert(keys(empty) == allowed && empty.find("\"fps_mean\":null") != empty.npos);
  facts.end = "closed";
  assert(!report_text(headset, facts, &got));  // under a minute
  facts.seconds = 600;
  for (const char* bad : {"", "game", "com..a", "com.a.", "1com.a", "com.a b", "com.a\"", "/srv/x.y"}) {
    facts.package = bad;
    assert(!report_text(headset, facts, &got));
  }
  facts.package = "com.example.game";
  facts.system = "a b";
  assert(!report_text(headset, facts, &got) && !report_text("abc", {"com.a.b", 1, "1", "1", 600, "closed", {}, {}}, &got));

  // yes, no, one number
  const Reports reports(tmp / "data");
  assert(reports.said() == Said::nothing && !reports.id() && !reports.keep(text));
  assert(reports.say(true) && reports.said() == Said::yes);
  const auto first = *reports.id();
  assert(report_headset(first) && reports.say(true) && *reports.id() == first);
  struct stat st{};
  assert(stat((tmp / "data/reports/id").c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
  // off: what waits goes, the number stays (it is how its reports can be asked to be removed)
  assert(reports.keep(text) && reports.say(false) && reports.said() == Said::no && *reports.id() == first && reports.queue().empty());
  assert(!reports.keep(text));
  assert(reports.say(true) && *reports.id() == first);

  // 20 wait at most; two tries each; nothing without an address
  for (int i = 0; i < 25; ++i) assert(reports.keep(text));
  assert(reports.queue().size() == kWaiting);
  int posts = 0;
  const auto answering = [&](Answer a) { return [&posts, a](const std::string&, const fs::path&) { return ++posts, a; }; };
  reports.send("", answering(Answer::taken));
  assert(posts == 0);
  reports.send("https://x", answering(Answer::later));
  assert(posts == 1 && reports.queue().size() == 20);
  for (int i = 0; i < 40; ++i) reports.send("https://x", answering(Answer::later));
  assert(reports.queue().empty() && posts == 40);  // two tries of each of 20, and then nothing to try
  assert(reports.keep(text) && reports.keep(text));
  posts = 0;
  reports.send("https://x", answering(Answer::refused));
  assert(posts == 2 && reports.queue().empty());

  // curl itself: http is refused unless a test allows it; the answers
  const auto body = tmp / "body";
  assert(write_private(body, text));
  assert(curl_post("http://127.0.0.1:1/v1/report", body) == Answer::later);
  for (const auto& [answer, expected] : {std::pair{"HTTP/1.1 204 No Content\r\n\r\n", Answer::taken},
                                         std::pair{"HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n", Answer::refused},
                                         std::pair{"HTTP/1.1 429 Too Many\r\nContent-Length: 0\r\n\r\n", Answer::later}}) {
    std::string asked;
    auto [port, server] = serve_once(answer, asked);
    const auto result = curl_post("http://127.0.0.1:" + std::to_string(port) + "/v1/report", body, "=http");
    server.join();
    assert(result == expected);
    assert(asked.find("POST /v1/report ") == 0 && asked.find("User-Agent: encore\r\n") != asked.npos);
  }
  assert(spawn_alone("/bin/sh", {"-c", "true"}));

  // encore-cli's part (perf_play.h). The program's address is the project's server, over https: looked at, never asked from here
  assert(std::string(kReportsUrl) == "https://nicalay2.fr/EncoreAPI" && Reporting(tmp / "real").url() == kReportsUrl);
  assert(!fs::exists(tmp / "real"));
  // Without an address nothing is asked, counted, written nor sent, whatever the folder says
  {
    const auto data = tmp / "cli", shm = tmp / "shm";
    fs::create_directories(shm);
    int asked_server = 0;
    const Post never = [&](const std::string&, const fs::path&) { return ++asked_server, Answer::taken; };
    const Get nothing = [&](const std::string&, const fs::path&) { return ++asked_server, false; };
    const Reporting off(data, "");
    assert(!off.available() && !off.word() && !off.say(true) && off.begin(false, 1, shm.string()).empty());
    assert(!off.summary(nothing, 100000));
    off.send(never);
    assert(!fs::exists(data) && !asked_server);
    assert(Reports(data).say(true) && Reports(data).keep(text));  // a yes and a report left from another build
    off.send(never);
    assert(off.begin(false, 1, shm.string()).empty() && !off.word() && !asked_server && fs::is_empty(shm));
    fs::remove_all(data);

    // (an address with a path before /v1)
    const Reporting on(data, "https://x/EncoreAPI");
    assert(on.available() && std::string(on.word()) == "nothing" && on.begin(false, 1, shm.string()).empty());  // not asked yet
    assert(on.say(false) && std::string(on.word()) == "no" && on.begin(false, 1, shm.string()).empty());
    assert(on.say(true) && std::string(on.word()) == "yes");
    assert(on.begin(true, 1, shm.string()).empty());  // an APK that was brought
    const auto run = [&](int status, bool stop, bool memory, bool games) {
      const auto perf = on.begin(false, 7, shm.string());
      Perf* counting = perf_map(perf.c_str());
      assert(counting);
      std::uint64_t at = 1000 * ms;
      for (int i = 0; i < 1000; ++i) counting->frame(at += period, period, false);
      ReportFacts facts{"com.example.game", 42, "0.1.0", "0.3.3", 600};
      const bool kept = on.end(perf, facts, status, stop, memory, games);
      assert(!fs::exists(perf));
      return kept;
    };
    assert(run(0, false, false, true) && on.reports().queue().size() == 1);
    assert(read(on.reports().queue()[0]).find("\"end\":\"closed\"") != std::string::npos);
    assert(!run(1, false, false, false) && on.reports().queue().size() == 1);  // not the game's end
    fs::remove(on.reports().queue()[0]);
    assert(run(128 + SIGKILL, false, true, true) && read(on.reports().queue()[0]).find("\"end\":\"memory\"") != std::string::npos);
    assert(!on.end("", {}, 0, false, false));
    // switched off while the game ran: nothing is kept
    const auto perf = on.begin(false, 8, shm.string());
    assert(on.say(false) && !on.end(perf, {"com.example.game", 1, "1", "1", 600}, 0, false, false) && !fs::exists(perf));
    assert(on.reports().queue().empty());

    // one sender at a time
    assert(on.say(true) && on.reports().keep(text));
    int inside = 0;
    on.send([&](const std::string& url, const fs::path&) {
      assert(url == "https://x/EncoreAPI/v1/report");
      ++inside;
      on.send([&](const std::string&, const fs::path&) { return ++asked_server, Answer::taken; });
      return Answer::taken;
    });
    assert(inside == 1 && !asked_server && on.reports().queue().empty());

    // the summary: asked at most once an hour, the last one kept when the server does not answer
    int gets = 0;
    std::string body = "{\"games\":{}}";
    const Get get = [&](const std::string& url, const fs::path& file) {
      assert(url == "https://x/EncoreAPI/v1/summary");
      ++gets;
      return !body.empty() && write_private(file, body);
    };
    assert(on.say(false) && !on.summary(get, 10000) && gets == 0);  // a no: the server never sees this headset's address
    assert(on.say(true));
    assert(*on.summary(get, 10000) == body && gets == 1);
    body = "{\"games\":{\"a.b\":{}}}";
    assert(*on.summary(get, 10000 + 3599) == "{\"games\":{}}" && gets == 1);
    assert(*on.summary(get, 10000 + 3600) == body && gets == 2);
    body.clear();
    assert(*on.summary(get, 20000) == "{\"games\":{\"a.b\":{}}}" && gets == 3);
    assert(on.summary(get, 20001) && gets == 3);  // a failed try counts too

    assert(system_version("0.1.0", "abcdef0123") == "0.1.0" && system_version("", "abcdef0123") == "abcdef0");
    assert(write_private(tmp / "stamp", "0.3.3 0123abc\n") && first_word(tmp / "stamp") == "0.3.3");
    assert(touched_since((tmp / "stamp").c_str(), time(nullptr) - 5) && !touched_since((tmp / "stamp").c_str(), time(nullptr) + 5));
    assert(!touched_since((tmp / "no").c_str(), 0));
  }

  // curl's GET: the whole answer into the file, and nothing of an error
  {
    const auto into = tmp / "summary";
    for (const auto& [answer, got_it] : {std::pair{"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}", true},
                                         std::pair{"HTTP/1.1 503 Busy\r\nContent-Length: 2\r\n\r\n{}", false},
                                         std::pair{"HTTP/1.1 200 OK\r\nContent-Length: 2000000\r\n\r\n{}", false}}) {
      std::string asked = "GET";
      auto [port, server] = serve_once(answer, asked);
      const bool ok = curl_get("http://127.0.0.1:" + std::to_string(port) + "/v1/summary", into, "=http");
      server.join();
      assert(ok == got_it && fs::exists(into) == got_it && asked.find("GET /v1/summary ") == 0);
      fs::remove(into);
    }
  }

  // curl is the system's: without what a game's start preloads
  {
    fs::create_directories(tmp / "bin");
    assert(write_private(tmp / "bin/curl", "#!/bin/sh\n[ -z \"$LD_LIBRARY_PATH$LD_PRELOAD\" ] && printf 204 || printf 500\n"));
    chmod((tmp / "bin/curl").c_str(), 0700);
    const std::string path = std::getenv("PATH");
    setenv("PATH", ((tmp / "bin").string() + ":" + path).c_str(), 1);
    setenv("LD_LIBRARY_PATH", "/nowhere", 1);
    assert(curl_post("https://x/v1/report", body) == Answer::taken);
    unsetenv("LD_LIBRARY_PATH");
    setenv("PATH", path.c_str(), 1);
  }

  // what one picture's count costs
  Perf cost;
  const auto began = std::chrono::steady_clock::now();
  std::uint64_t t = 1;
  for (int i = 0; i < 10'000'000; ++i) {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    cost.frame(t += period + std::uint64_t(ts.tv_nsec & 1023), period, false);
    asm volatile("" : : "r"(&cost) : "memory");
  }
  const auto took = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - began).count();
  std::printf("a picture's count, the clock's reading with it: %.1f ns; %zu bytes of memory\n", took / 1e7, sizeof(Perf));
  fs::remove_all(tmp);
  return 0;
}
