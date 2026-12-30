// Unit test of model.h and json.h (tests/test_native.py): what Encore does after each answer, with neither window nor account.
#include <cassert>
#include <cstdio>

#include "model.h"
#include "pull.h"

static std::string line(const Command &c)
{
	std::string s;
	for (auto &a : c.args)
		s += (s.empty() ? "" : " ") + a;
	return c.stop ? "STOP" : s;
}
static std::string answer(Model &m, const char *json)
{
	m.line(Json::parse(json));
	return line(m.ended());
}
static const char *Library = R"({"ok":true,"free":5000000000,"games":[
 {"id":"10001","name":"One","install":{"version":"1.0","bytes":700,"complete":true}},
 {"id":"10002","name":"Two","install":{"version":"1.0","bytes":70,"complete":false}},
 {"id":"10003","name":"Three","trial":1800}]})";

static Model listed()
{
	Model m;
	assert(line(m.start()) == "setup check");
	assert(answer(m, R"({"ok":true})") == "cli status");
	assert(answer(m, R"({"ok":true,"account":"A","art":"/a","installed":[{"id":"10001","name":"One","complete":true}]})") == "cli library");
	assert(m.art == "/a" && !m.pictures_due);
	assert(m.page == Page::Library && m.games.size() == 1 && m.games[0].installed); // before Meta answers
	assert(answer(m, Library) == "" && m.pictures_due);
	m.pictures_due = false;
	return m;
}

// The performance reports: the question once, the switch and the reports' number, and what everybody's reports say of a game
static const char *Engine = R"({"ok":true})";
static std::string status(const char *reports)
{
	return std::string(R"({"ok":true,"account":"A","installed":[{"id":"10001","name":"One","package":"a.b","complete":true}])") +
	       (reports ? std::string(R"(,"reports":")") + reports + "\"}" : "}");
}
static Model opened(const char *reports, std::string *next = nullptr, const char *show = "")
{
	Model m;
	m.show_id = show;
	m.start();
	answer(m, Engine);
	const std::string c = answer(m, status(reports).c_str());
	if (next)
		*next = c;
	return m;
}
static void test_reports()
{
	std::string next;
	{ // without a server nothing shows and nothing is asked
		Model m = opened(nullptr, &next);
		assert(m.page == Page::Library && next == "cli library" && m.reports.empty());
		m.about();
		assert(line(m.send_reports(true)) == "" && line(m.answer(true)) == "");
		m.summary(Json::parse(R"({"games":{"a.b":{"sessions":9}}})"));
		assert(!m.tested_of(m.games[0]));
	}
	for (bool yes : {true, false}) { // the question comes before the library, and once answered never again
		Model m = opened("nothing", &next);
		assert(m.page == Page::Ask && next == "" && m.busy.empty() && !m.loading());
		m.back();
		assert(m.page == Page::Ask);
		assert(line(m.answer(yes)) == (yes ? "cli reports on" : "cli reports off"));
		assert(std::string(m.loading()) == "loading" && line(m.answer(!yes)) == "");
		assert(answer(m, yes ? R"({"ok":true,"reports":"yes"})" : R"({"ok":true,"reports":"no"})") == "cli library");
		assert(m.page == Page::Library && m.reports == (yes ? "yes" : "no"));
	}
	{ // an answer that could not be kept does not hold the window
		Model m = opened("nothing");
		m.answer(true);
		assert(answer(m, R"({"error":"stopped"})") == "cli library" && m.page == Page::Library && m.reports == "nothing");
	}
	assert((opened("no", &next).page == Page::Library && next == "cli library"));
	assert(opened("nothing", &next, "10001").page == Page::Game); // why a game did not run comes first
	{ // the switch, and the number the project removes reports by: it stays when they are off
		Model m = opened("yes");
		answer(m, R"({"ok":true,"games":[{"id":"10001","name":"One","package":"a.b"}]})");
		m.about();
		assert(line(m.send_reports(false)) == "cli reports off");
		assert(answer(m, R"({"ok":true,"reports":"no","report_id":"0123456789abcdef0123456789abcdef"})") == "");
		assert(m.reports == "no" && m.page == Page::About && m.report_id.size() == 32);
		assert(grouped(m.report_id) == "0123 4567 89ab cdef 0123 4567 89ab cdef" && grouped("").empty());
		assert(line(m.send_reports(true)) == "cli reports on");
	}
	{ // "Tested": by the game's package, never for an APK that was brought
		Model m = opened("yes");
		m.summary(Json::parse(R"({"ok":true,"games":{"a.b":{"sessions":12,"fps_mean":70.9,"fps_low1":null,"crash_percent":8},"c.d":{"sessions":0}}})"));
		const Tested *t = m.tested_of(m.games[0]);
		assert(t && t->sessions == 12 && t->fps == 70.9 && t->low < 0 && t->crashes == 8 && m.tested.size() == 1);
		m.games[0].local = true;
		assert(!m.tested_of(m.games[0]));
		m.summary(Json::parse(R"({"ok":true})")); // no news is not an empty summary
		assert(m.tested.size() == 1);
	}
}

int main()
{
	test_reports();
	// a page pulled by a laser: a press that trembles is a press, a pull scrolls and presses nothing
	Pull p;
	assert(p.move(300, 40, 500) == 40 && !p.release()); // nothing held
	p.press(300, 40);
	assert(p.move(308, 40, 500) == 40 && p.release());
	p.press(300, 40);
	assert(p.move(280, 40, 500) == 40 && p.move(230, 40, 500) == 90); // it starts where it was, without a jump
	assert(p.move(900, 90, 500) == 0 && p.move(-900, 0, 500) == 500 && p.move(-900, 0, 0) == 0);
	assert(!p.release() && p.move(100, 90, 500) == 90);
	// JSON: what the programs write, and what they do not
	Json j = Json::parse(R"({"a":[1,2.5,-3],"b":{"c":"é\u00e9\ud83c\udfb2\n\"\\"},"d":true,"e":null})");
	assert(j["a"].items.size() == 3 && j["a"].items[1].number == 2.5 && j["b"]["c"].text == "éé🎲\n\"\\" && bool(j["d"]) && !bool(j["e"]));
	assert(!bool(j["none"]["deeper"]));
	for (const char *bad : {"", "{", "{\"a\":}", "[1,]", "{\"a\":1} x", "\"\\u12\"", "a message of some program", "{\"a\" 1}"})
		assert(Json::parse(bad).kind == Json::Null);
	assert(Json::parse(std::string(5000, '[')).kind == Json::Null); // deep: refused, not a crash

	// the first start: engine, then account, then library
	Model m;
	m.start();
	assert(answer(m, R"({"error":"engine"})") == "" && m.page == Page::Engine && m.error.empty());
	assert(line(m.get_engine()) == "setup get");
	m.line(Json::parse(R"({"done":5,"total":10})"));
	assert(m.done == 5 && m.total == 10);
	assert(line(m.cancel()) == "STOP" && m.cancel().none()); // once
	assert(line(m.ended()) == "" && m.page == Page::Engine && m.error.empty()); // stopped by the user: no error
	m.get_engine();
	assert(answer(m, R"({"error":"offline"})") == "" && m.error == "offline");
	m.get_engine();
	assert(answer(m, R"({"ok":true})") == "cli status");
	assert(answer(m, R"({"ok":true,"installed":[]})") == "" && m.page == Page::Library && m.listed && m.refresh().none());
	m.sign_in();
	assert(m.page == Page::SignIn);
	m.line(Json::parse(R"({"url":"https://auth.meta.com/x"})"));
	assert(m.url == "https://auth.meta.com/x");
	assert(answer(m, R"({"ok":true,"account":"B"})") == "cli library" && m.url.empty() && m.account == "B" && m.page == Page::Library);

	// a game that is installed plays; one that is not cannot, and one thing at a time
	m = listed();
	assert(m.games[1].partial && !m.games[1].installed && m.games[2].trial == 1800);
	assert(m.open(0).none() && m.page == Page::Game); // installed: nothing to ask of Meta
	assert(m.install().none() && line(m.play()) == "cli play 10001");
	assert(!m.front_due);
	assert(m.remove().none() && m.refresh().none() && m.sign_out().none() && m.play().none());
	m.line(Json::parse(R"({"started":true})"));
	assert(m.playing);
	assert(answer(m, R"({"error":"not-owned"})") == "" && m.current()->error == "not-owned" && m.current()->installed);
	assert(m.front_due); // SteamVR closed the dashboard for the game: the window that says why comes back
	m.front_due = false;
	m.play(), m.cancel(), answer(m, R"({"error":"stopped"})");
	assert(!m.front_due); // the user closed it here
	m.play();
	assert(m.current()->error.empty()); // the last one's is gone
	assert(line(m.ended()) == "" && m.current()->error == "stopped"); // it died without a word

	// install, stop, resume, remove
	m.back();
	assert(line(m.open(2)) == "cli details 10003");
	answer(m, R"({"ok":true,"bytes":900})");
	assert(m.current()->size == 900 && m.play().none());
	m.back();
	assert(m.open(2).none()); // asked once
	m.install();
	m.cancel();
	assert(answer(m, R"({"error":"cancelled"})") == "" && m.current()->partial && m.current()->error.empty());
	m.install();
	answer(m, R"({"ok":true,"bytes":901,"version":"2"})");
	assert(m.current()->installed && !m.current()->partial && m.current()->version == "2");
	assert(m.steam_due); // its entry in Steam comes by itself, and goes with it
	m.steam_due = false;
	assert(m.remove().none() && m.sure && line(m.remove()) == "cli remove 10003"); // the second press does it
	answer(m, R"({"ok":true})");
	assert(!m.current()->installed && m.play().none() && m.steam_due && m.pictures_due);

	// the library again: the open game stays open, or its page closes when the account has it no more
	m.refresh();
	answer(m, Library);
	assert(m.page == Page::Game && m.current()->id == "10003" && m.current()->checked);
	m.refresh();
	answer(m, R"({"ok":true,"games":[]})");
	assert(m.page == Page::Library && !m.current());

	// Meta no longer takes the token: the sign-in page, whatever was asked
	m = listed();
	m.open(0), m.play();
	assert(answer(m, R"({"error":"signed-out"})") == "" && m.page == Page::Library && m.account.empty() && m.error == "signed-out");

	// started from Steam, it did not run: the window opens on that game and says why, and keeps saying it once Meta answered
	m = Model();
	m.show_id = "10001", m.show_error = "not-owned";
	m.start(), answer(m, R"({"ok":true})");
	answer(m, R"({"ok":true,"account":"A","installed":[{"id":"10001","name":"One","complete":true}]})");
	assert(m.page == Page::Game && m.current()->error == "not-owned");
	answer(m, Library);
	assert(m.page == Page::Game && m.current()->id == "10001" && m.current()->error == "not-owned");

	// no network at the start: what is installed is still there
	m = Model();
	m.start(), answer(m, R"({"ok":true})");
	answer(m, R"({"ok":true,"account":"A","installed":[{"id":"10001","name":"One","complete":true}]})");
	answer(m, R"({"error":"offline"})");
	assert(m.games.size() == 1 && m.error == "offline" && m.page == Page::Library);
	// an APK, without any account: the list of files, the installation, the app's page, its removal
	m = Model();
	m.start(), answer(m, R"({"ok":true})");
	answer(m, R"({"ok":true,"installed":[]})");
	assert(line(m.pick()) == "setup files" && m.page == Page::Files);
	answer(m, R"({"ok":true,"files":[{"path":"/srv/a.apk","name":"Downloads/a.apk","size":5}]})");
	assert(m.files.size() == 1 && m.add(1).none() && line(m.add(0)) == "cli add /srv/a.apk");
	m.line(Json::parse(R"({"done":1,"total":5})"));
	m.back();
	assert(m.page == Page::Files && m.done == 1); // not while it installs
	assert(line(m.cancel()) == "STOP");
	assert(line(m.ended()) == "" && m.error.empty() && m.page == Page::Files);
	m.add(0);
	assert(answer(m, R"({"error":"sign-in-first"})") == "" && m.error == "sign-in-first" && m.page == Page::Files);
	m.add(0);
	answer(m, R"({"ok":true,"id":"org.example.port","name":"Port","version":"1","bytes":5})");
	assert(m.page == Page::Game && m.current()->id == "org.example.port" && m.current()->installed && m.current()->local && m.steam_due);
	assert(line(m.play()) == "cli play org.example.port");
	answer(m, R"({"ok":true,"exit":0})");
	m.remove();
	assert(line(m.remove()) == "cli remove org.example.port");
	answer(m, R"({"ok":true})");
	assert(m.games.empty() && m.page == Page::Library);
	// signing out keeps what was brought
	m = listed();
	assert(line(m.sign_out()) == "cli sign-out");
	assert(answer(m, R"({"ok":true})") == "cli status");
	assert(answer(m, R"({"ok":true,"installed":[{"id":"org.example.port","name":"Port","local":true,"complete":true}]})") == "");
	assert(m.page == Page::Library && m.games.size() == 1 && m.games[0].local && m.account.empty());

	// the wheel and a pull on a page that does not scroll: the library keeps its place
	assert(wheel(400, 90, 500) == 490 && wheel(400, 900, 500) == 500 && wheel(40, -90, 500) == 0 && wheel(400, 90, 0) == 400);
	p.press(300, 400);
	assert(p.move(200, 400, 0) == 400 && p.move(100, 400, 0) == 400 && !p.release());

	// the downloads since the start: under way first, then how each ended
	m = listed();
	assert(m.downloads.empty());
	m.open(2), answer(m, R"({"ok":true,"bytes":900})");
	m.install();
	assert(m.downloads.size() == 1 && m.downloads[0].state == Download::Active && m.downloads[0].name == "Three");
	m.line(Json::parse(R"({"done":1,"total":9})"));
	assert(m.downloads[0].done == 1 && m.downloads[0].total == 9);
	m.show_downloads(), m.back();
	assert(m.page == Page::Game);
	m.show_downloads();
	assert(answer(m, R"({"error":"space"})") == "" && m.page == Page::Downloads);
	assert(m.downloads[0].state == Download::Failed && m.downloads[0].error == "space");
	assert(m.open_download(0).none() && m.page == Page::Game && m.current()->id == "10003");
	m.back();
	assert(m.page == Page::Downloads); // where its page was opened from
	m.back();
	assert(m.page == Page::Library); // and not round to that page again
	m.open(2), m.install(), m.cancel();
	answer(m, R"({"error":"cancelled"})");
	assert(m.downloads.size() == 1 && m.downloads[0].state == Download::Stopped); // the same game once
	m.install();
	answer(m, R"({"ok":true,"bytes":901})");
	assert(m.downloads[0].state == Download::Done && m.downloads[0].bytes == 901);
	m.remove(), m.remove();
	answer(m, R"({"ok":true})");
	assert(m.downloads.empty()); // uninstalled: it is not "installed" there either
	// an APK has its name from the file, then its own; who watches it from the downloads is not moved
	m.back();
	m.pick(), answer(m, R"({"ok":true,"files":[{"path":"/srv/a.apk","name":"Downloads/a.apk","size":5}]})");
	m.add(0);
	assert(m.downloads.size() == 1 && m.downloads[0].name == "Downloads/a.apk");
	m.show_downloads(), m.back();
	assert(m.page == Page::Files);
	m.show_downloads();
	answer(m, R"({"ok":true,"id":"org.example.port","name":"Port","bytes":5})");
	assert(m.page == Page::Downloads && m.downloads[0].name == "Port" && m.downloads[0].id == "org.example.port");
	m.back();
	assert(m.page == Page::Library);
	// signed out by Meta in the middle of one: it failed
	m = listed();
	m.open(2), m.ended(), m.install();
	answer(m, R"({"error":"signed-out"})");
	assert(m.downloads[0].state == Download::Failed);

	// one more is asked for while one is under way (#287): it waits, and starts when that one ends, however it ends
	m = Model(), m.start(), answer(m, R"({"ok":true})"), answer(m, R"({"ok":true,"account":"x","installed":[]})");
	answer(m, R"({"ok":true,"games":[{"id":"1","name":"A"},{"id":"2","name":"B"},{"id":"3","name":"C"},{"id":"4","name":"D"}]})");
	assert(m.games.size() == 4 && m.busy.empty());
	auto ask = [&](int i) {
		if (!m.open(i).none())
			assert(answer(m, R"({"ok":true,"bytes":9})") == "");
		return m.install();
	};
	assert(!ask(0).none() && m.busy_id == "1" && !m.waiting());
	assert(ask(1).none() && ask(2).none() && ask(3).none() && m.busy_id == "1" && m.waiting() == 3 && m.waits("2"));
	assert(m.install().none() && m.waiting() == 3 && !m.can_install(m.games[3])); // once each
	assert(m.open(0).none() && !m.can_install(m.games[0]) && m.install().none() && m.waiting() == 3);
	m.line(Json::parse(R"({"done":1,"total":9})"));
	assert(m.downloads[0].id == "1" && m.downloads[0].done == 1 && m.downloads[1].id == "2" && m.downloads[2].id == "3" && m.downloads[3].id == "4");
	m.leave("3"), m.show_downloads();
	assert(m.waiting() == 2 && !m.waits("3"));
	assert(answer(m, R"({"error":"space"})") == "cli install 2"); // the first one failed
	assert(m.busy_id == "2" && m.downloads[0].id == "2" && m.downloads[0].state == Download::Active);
	assert(m.downloads[1].id == "4" && m.downloads[1].state == Download::Waiting && m.downloads[2].id == "1" && m.downloads[2].state == Download::Failed);
	assert(m.cancel().stop);
	assert(answer(m, R"({"error":"cancelled"})") == "cli install 4"); // that one alone is cancelled
	assert(m.downloads[0].id == "4" && m.downloads[1].id == "2" && m.downloads[1].state == Download::Stopped);
	assert(answer(m, R"({"ok":true,"bytes":9})") == "");
	assert(m.busy.empty() && !m.waiting() && m.downloads[0].state == Download::Done && m.games[3].installed);
	// signed out by Meta: what waits does not start
	ask(1), ask(2);
	assert(m.waiting() == 1 && answer(m, R"({"error":"signed-out"})") == "");
	assert(!m.waiting() && m.downloads[1].state == Download::Stopped);

	// each page has its own place; the library's is found again
	{
		Places places;
		assert(places.turn(3, 3, 0) == 0);
		assert(places.turn(3, 3, 250) == 250);
		assert(places.turn(7, 3, 250) == 0);
		assert(places.turn(4, 3, 60) == 0);
		assert(places.turn(3, 3, 0) == 250);
	}

	// the stick's notches: the page goes there over time, without a step, and stops
	{
		auto run = [](double dt, double &worst) { // three notches 0.1 s apart, drawn every dt
			Glide g;
			double at = 0, time = 0, next = 0;
			int notches = 0;
			worst = 0;
			do {
				if (notches < 3 && time >= next - 1e-9)
					g.push(at, 90, 1000), notches++, next += .1;
				const double to = g.step(at, dt);
				assert(to >= at - 1e-9 && to <= 270 + 1e-9); // never back, never past
				worst = std::max(worst, to - at), at = to, time += dt;
				assert(time < 2);
			} while (g.on || notches < 3);
			assert(at == 270);
			return time;
		};
		double worst60, worst20;
		const double fast = run(1.0 / 60, worst60), slow = run(.05, worst20);
		assert(worst60 < 30);                    // a notch was 90 at once
		assert(std::abs(fast - slow) < .15);     // the same move on a slow headset, in fewer drawings
		Glide g;
		g.push(0, -90, 500);
		assert(!g.on && g.step(0, 1) == 0); // at the top already
		g.push(400, 90, 0);
		assert(!g.on); // a page that does not scroll keeps the library's place
		g.push(0, 900, 500);
		assert(g.to == 500 && g.step(0, 10) == 500 && !g.on); // a long stall ends where it was going
		g.push(0, 90, 500);
		double at = g.step(0, .05);
		g.push(at, -90, 500); // back: the goal moves, the page follows
		for (int i = 0; i < 200 && g.on; i++)
			at = g.step(at, 1.0 / 60);
		assert(!g.on && at == 0);
	}

	// "Get" pressed twice before the page was drawn again starts one program
	m = Model();
	m.start(), answer(m, R"({"error":"engine"})");
	assert(line(m.get_engine()) == "setup get" && m.get_engine().none());

	// encore-cli dies at its first question: said, and "Try again" asks again
	m = Model();
	m.start(), answer(m, R"({"ok":true})");
	assert(line(m.ended()) == "" && m.error == "stopped" && m.page == Page::Library);
	assert(line(m.refresh()) == "cli status" && m.error.empty());

	// the size of a game that did not come is asked again; a refusal of Meta's is not
	m = listed();
	assert(line(m.open(2)) == "cli details 10003");
	answer(m, R"({"error":"offline"})");
	m.back();
	assert(line(m.open(2)) == "cli details 10003" && m.current()->error.empty());
	answer(m, R"({"error":"no-version"})");
	m.back();
	assert(m.open(2).none() && m.current()->error == "no-version");
	// nor is one for another processor: said on its page, before it is downloaded
	m = listed();
	m.open(2);
	answer(m, R"({"error":"cpu"})");
	assert(m.current()->refused() && !m.current()->partial);
	m.back();
	assert(m.open(2).none() && m.current()->error == "cpu");

	// the library did not come and there is nothing to show: the error, not "Loading" for ever
	m = Model();
	m.start(), answer(m, R"({"ok":true})");
	answer(m, R"({"ok":true,"account":"A","installed":[]})");
	assert(m.says_what_is_listed()); // loading
	answer(m, R"({"error":"offline"})");
	assert(!m.says_what_is_listed());
	m.refresh();
	assert(m.says_what_is_listed());

	// the filters: a download that stopped half way is not installed, and the choice is found again
	m = listed();
	assert(m.shown() == std::vector<int>({0, 1, 2}));
	m.filter = Filter::Installed;
	assert(m.shown() == std::vector<int>({0}));
	m.filter = Filter::NotInstalled;
	assert(m.shown() == std::vector<int>({1, 2}));
	const std::string kept = "test_model.filter.d/encore/filter";
	assert(load_filter(kept) == Filter::All);
	save_filter(kept, Filter::NotInstalled);
	assert(load_filter(kept) == Filter::NotInstalled);
	save_filter(kept, Filter::Installed);
	assert(load_filter(kept) == Filter::Installed);
	std::ofstream(kept) << "games of another version";
	assert(load_filter(kept) == Filter::All);
	std::filesystem::remove_all("test_model.filter.d");

	// whatever a page waits for, it says so until it is there or failed
	auto waits = [](const Model &mm, const char *word) { return mm.loading() && std::string(mm.loading()) == word; };
	m = Model();
	m.start();
	assert(waits(m, "loading"));
	answer(m, R"({"ok":true})");
	assert(waits(m, "loading")); // where the account is
	answer(m, R"({"ok":true,"account":"A","installed":[]})");
	assert(waits(m, "loading")); // the library
	answer(m, Library);
	assert(!m.loading());
	m.open(2);
	assert(waits(m, "loading")); // the game's page
	m.line(Json::parse(R"({"error":"offline"})"));
	assert(line(m.ended()) == "" && !m.loading()); // failed: said, not turned for ever, not asked again by itself
	assert(line(m.install()) == "cli install 10003" && waits(m, "installing"));
	m.line(Json::parse(R"({"done":1,"total":9})"));
	assert(!m.loading()); // the bar says it now
	answer(m, R"({"ok":true})");
	m.play();
	assert(waits(m, "starting"));
	m.line(Json::parse(R"({"started":true})"));
	assert(!m.loading());
	answer(m, R"({"ok":true})");
	m.remove(), m.remove();
	assert(waits(m, "removing"));
	answer(m, R"({"ok":true})");
	assert(!m.loading());
	// a game opened while another one's size is asked: it waits, and is asked when that one ends
	m = listed();
	m.games.push_back(m.games[2]), m.games[3].id = "10004";
	assert(line(m.open(2)) == "cli details 10003");
	m.back();
	assert(m.open(3).none() && waits(m, "loading"));
	assert(answer(m, R"({"ok":true,"bytes":5})") == "cli details 10004" && waits(m, "loading"));
	assert(answer(m, R"({"ok":true,"bytes":6})") == "" && m.current()->size == 6 && !m.loading());
	// the same while the library is on its way
	m = listed();
	m.refresh();
	assert(waits(m, "loading"));
	assert(m.open(2).none() && waits(m, "loading"));
	assert(answer(m, Library) == "cli details 10003");

	bool big;
	assert(size_number(0, big) == "0" && !big && size_number(812000000, big) == "812" && !big);
	assert(size_number(1430000000, big) == "1.4" && big);
	puts("ok");
	return 0;
}
