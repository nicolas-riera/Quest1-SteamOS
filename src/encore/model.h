// model.h: what Encore shows and what it does next. No window, no process: main.cpp gives it the lines of the programs and
// the user's choices, and starts what it asks for; test_model.cpp drives it alone.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "json.h"

struct Game {
	std::string id, name, publisher;
	uint64_t trial = 0; // seconds of play of a free trial, 0: owned
	bool installed = false, partial = false, checked = false;
	bool local = false; // brought as an APK: known by its package name, no listing of Meta's
	std::string version;
	std::string package; // its Android package: what the reports' summary knows it by
	uint64_t bytes = 0, size = 0; // on the storage; to download, once Meta said it
	std::string error; // why the last thing asked of it did not work: a word of encore-cli's
	//! That was an answer about the game itself: installing it is not offered, and it is not asked again
	bool refused() const { return error == "no-version" || error == "no-pc-version" || error == "not-owned" || error == "cpu"; }
};

enum class Page { Start, Engine, SignIn, Library, Game, About, Files, Downloads, Ask };

//! What everybody's performance reports say of a game (docs/game-reports.md); a number below 0: not known
struct Tested {
	int sessions = 0;
	double fps = -1, low = -1, crashes = -1;
};
//! A number of 32 digits in groups of 4, to be read and copied by hand
inline std::string grouped(const std::string &id)
{
	std::string s;
	for (size_t i = 0; i < id.size(); i += 4)
		s += (i ? " " : "") + id.substr(i, 4);
	return s;
}

//! Which of the games the library shows: one long list was not practical to look through (#219)
enum class Filter { All, Installed, NotInstalled };
static const char *const FilterNames[] = {"all", "installed", "not-installed"}; // as the file keeps the choice

//! The choice is kept from one start to the next; anything else in the file, or no file, is all the games.
inline Filter load_filter(const std::string &file)
{
	std::ifstream f(file);
	std::string name;
	f >> name;
	for (int i = 0; i < 3; i++)
		if (name == FilterNames[i])
			return Filter(i);
	return Filter::All;
}
inline void save_filter(const std::string &file, Filter filter)
{
	std::error_code e; // nowhere to write it: the choice lasts as long as the window
	std::filesystem::create_directories(std::filesystem::path(file).parent_path(), e);
	std::ofstream(file) << FilterNames[int(filter)] << '\n';
}

//! An APK or a ZIP on the headset that can be installed (encore-setup.py files)
struct File {
	std::string path, name;
	uint64_t bytes = 0;
};

//! What was downloaded or installed since the window opened (#219): one program runs at a time, so only the first can be under way. Those that wait
//! for it (#287) come after it, the next one first; then how the others ended, the newest first.
struct Download {
	enum State { Active, Waiting, Done, Failed, Stopped };
	std::string id, name; // an APK has no id until it is installed
	State state = Active;
	std::string error;    // Failed: a word of encore-cli's
	uint64_t done = 0, total = 0, bytes = 0;
};

//! A program to run: main.cpp adds the path. `stop`: end the one that runs.
struct Command {
	std::vector<std::string> args; // args[0]: "setup" or "cli"
	bool stop = false;
	bool none() const { return args.empty() && !stop; }
};

inline const char *window_name(bool pc) { return pc ? "Meta PC games" : "Encore"; }

struct Model {
	//! The window "Meta PC games" (src/metapc): the same pages for the PC versions of an account's games. They are not brought as files
	bool pc = false;
	const char *name() const { return window_name(pc); }
	Page page = Page::Start, before = Page::Library;
	bool engine = false;
	std::string account, url;
	std::string art; // the folder of the games' pictures, encore-cli's
	std::vector<Game> games;
	std::vector<File> files;
	std::vector<Download> downloads; // the one under way, those that wait, the newest first of the others
	Page before_downloads = Page::Library, came = Page::Library; // where "Back" goes: from the downloads, from a game's page
	std::string adding; // the file that is being installed
	int chosen = -1;
	Filter filter = Filter::All;
	uint64_t free = 0;
	bool listed = false; // Meta answered since the start
	std::string error;   // of the page: the engine, the account, the library
	// what runs now: "status", "engine", "sign-in", "sign-out", "library", "details", "install", "remove", "play", "files", "add"
	std::string busy, busy_id;
	uint64_t done = 0, total = 0;
	bool playing = false, stopping = false;
	bool steam_due = false; // what is installed changed or was just read: Steam's library follows (main.cpp)
	bool pictures_due = false; // Meta gave new addresses: those that did not come are asked for again
	std::string show_id, show_error; // a game that Steam started and that did not run: its page, with the reason
	bool front_due = false; // a game did not run, or not to its end: the window that says why is brought in front (main.cpp)
	bool sure = false; // "Uninstall" was pressed once: a laser presses the wrong button easily
	//! The performance reports, as encore-cli says: "yes", "no", "nothing" (not asked yet); empty: there is no server, and
	//! nothing of them shows
	std::string reports;
	//! The number of this headset's reports, once there was a yes: what the project removes them by
	std::string report_id;
	std::map<std::string, Tested> tested; // by package

	//! The answer to the question of the first start
	Command answer(bool yes) { return page == Page::Ask ? send_reports(yes) : Command(); }
	//! On or off, on the About page
	Command send_reports(bool on)
	{
		if (!busy.empty() || reports.empty())
			return {};
		return begin("reports", "", {"cli", "reports", on ? "on" : "off"});
	}
	//! The line of `encore-cli reports summary`
	void summary(const Json &j)
	{
		if (!j.has("games"))
			return;
		tested.clear();
		for (auto &[package, g] : j["games"].fields) {
			auto number = [&g = g](const char *key) { return g[key].kind == Json::Number ? std::clamp(g[key].number, 0.0, 1e6) : -1.0; };
			const Tested t{int(number("sessions")), number("fps_mean"), number("fps_low1"), number("crash_percent")};
			if (t.sessions > 0)
				tested[package] = t;
		}
	}
	//! None for an APK that was brought: its package may be anybody's
	const Tested *tested_of(const Game &g) const
	{
		if (reports.empty() || g.local || g.package.empty())
			return nullptr;
		auto i = tested.find(g.package);
		return i == tested.end() ? nullptr : &i->second;
	}

	//! The games the library shows, by their place in `games`. A download that stopped half way is not installed.
	std::vector<int> shown() const
	{
		std::vector<int> v;
		for (size_t i = 0; i < games.size(); i++)
			if (filter == Filter::All || games[i].installed == (filter == Filter::Installed))
				v.push_back(int(i));
		return v;
	}
	//! What the page waits for, as the key of its word; null when it waits for nothing. The view draws something that turns
	//! there for as long (#219): before, nothing said that anything was on its way. A progress bar that has a total says it itself.
	const char *loading() const
	{
		if (busy.empty())
			return nullptr;
		if (busy == "sign-out" || busy == "reports")
			return "loading";
		switch (page) {
		case Page::Start: return "loading";
		case Page::Engine: return busy == "engine" && !total ? "engineRun" : nullptr;
		case Page::SignIn: return url.empty() ? "loading" : nullptr;
		case Page::Library: return busy == "library" || busy == "status" ? "loading" : nullptr;
		case Page::Files: return busy == "files" ? "loading" : busy == "add" && !total ? "installing" : nullptr;
		case Page::Game: {
			if (chosen < 0 || chosen >= int(games.size()))
				return nullptr;
			const Game &g = games[chosen];
			if (busy_id == g.id && busy == "remove")
				return "removing";
			if (busy_id == g.id && busy == "play")
				return playing ? nullptr : "starting";
			if (busy_id == g.id && busy == "install")
				return total ? nullptr : "installing";
			// its own question, or one that is in the way of it (asked when that one ends)
			return !g.installed && !g.checked && (busy == "details" || busy == "library") ? "loading" : nullptr;
		}
		default: return nullptr;
		}
	}
	//! An empty library says "Loading" or that it is empty; after a failure Meta answered nothing, and it says neither.
	bool says_what_is_listed() const { return listed || error.empty() || busy == "library"; }

	Game *game(const std::string &id)
	{
		for (auto &g : games)
			if (g.id == id)
				return &g;
		return nullptr;
	}
	Game *current() { return chosen >= 0 && chosen < int(games.size()) ? &games[chosen] : nullptr; }

	Command start() { return begin("setup-check", "", {"setup", "check"}); }

	// --- the user
	Command get_engine()
	{
		if (!busy.empty()) // a second press before the page was drawn again: a second program over the first
			return {};
		error.clear();
		return begin("engine", "", {"setup", "get"});
	}
	Command sign_in()
	{
		if (!busy.empty())
			return {};
		error.clear();
		url.clear();
		page = Page::SignIn;
		return begin("sign-in", "", {"cli", "sign-in"});
	}
	Command sign_out() { return busy.empty() ? begin("sign-out", "", {"cli", "sign-out"}) : Command(); }
	Command refresh()
	{
		const bool failed = !error.empty();
		error.clear();
		if (!busy.empty())
			return {};
		if (account.empty()) // nothing to list: an error's "Try again" asks encore-cli where things are
			return failed ? begin("status", "", {"cli", "status"}) : Command();
		return begin("library", "", {"cli", "library"});
	}
	//! The page of the files: with or without an account
	Command pick()
	{
		if (!busy.empty() || pc)
			return {};
		error.clear();
		files.clear();
		page = Page::Files;
		return begin("files", "", {"setup", "files"});
	}
	Command add(int i)
	{
		if (!busy.empty() || i < 0 || i >= int(files.size()))
			return {};
		error.clear();
		adding = files[i].name;
		note("", adding);
		return begin("add", "", {"cli", "add", files[i].path});
	}
	Command open(int i)
	{
		if (i < 0 || i >= int(games.size()))
			return {};
		chosen = i;
		sure = false;
		if (page != Page::Game)
			came = page == Page::Downloads ? page : Page::Library;
		page = Page::Game;
		auto &g = games[i];
		if (!busy.empty() || g.checked || g.installed)
			return {};
		g.error.clear();
		return begin("details", g.id, {"cli", "details", g.id});
	}
	//! At once, or after those that were asked for before it
	Command install()
	{
		auto *g = current();
		if (!g || !can_install(*g))
			return {};
		g->error.clear();
		note(g->id, g->name, busy.empty() ? Download::Active : Download::Waiting);
		return busy.empty() ? begin("install", g->id, {"cli", "install", g->id}) : Command();
	}
	bool can_install(const Game &g) const { return !g.installed && !g.refused() && !waits(g.id) && (busy.empty() || (loads() && busy_id != g.id)); }
	//! A download is under way: another one can be asked for
	bool loads() const { return busy == "install" || busy == "add"; }
	bool waits(const std::string &id) const
	{
		return !id.empty() && std::any_of(downloads.begin(), downloads.end(), [&](const Download &d) { return d.state == Download::Waiting && d.id == id; });
	}
	int waiting() const
	{
		return int(std::count_if(downloads.begin(), downloads.end(), [](const Download &d) { return d.state == Download::Waiting; }));
	}
	//! It waits no more. Nothing of it was downloaded, or what it had before stays.
	void leave(const std::string &id)
	{
		downloads.erase(std::remove_if(downloads.begin(), downloads.end(), [&](const Download &d) { return d.state == Download::Waiting && d.id == id; }), downloads.end());
	}
	Command play()
	{
		auto *g = current();
		if (!g || !busy.empty() || !g->installed)
			return {};
		g->error.clear();
		return begin("play", g->id, {"cli", "play", g->id});
	}
	Command remove()
	{
		auto *g = current();
		if (!g || !busy.empty() || !(g->installed || g->partial))
			return {};
		if (!sure) {
			sure = true;
			return {};
		}
		g->error.clear();
		return begin("remove", g->id, {"cli", "remove", g->id});
	}
	Command cancel()
	{
		if (busy.empty() || stopping ||
		    !(busy == "engine" || busy == "sign-in" || busy == "install" || busy == "play" || busy == "add"))
			return {};
		stopping = true;
		return {{}, true};
	}
	void back()
	{
		if (page == Page::About)
			page = before;
		else if (page == Page::Downloads)
			page = before_downloads == Page::Game && !current() ? Page::Library : before_downloads;
		else if (page == Page::Game && came == Page::Downloads)
			page = came, came = Page::Library;
		else if (page == Page::Game || (page == Page::Files && busy != "add"))
			page = Page::Library, error.clear();
	}
	void show_downloads()
	{
		if (page != Page::Downloads)
			before_downloads = page;
		page = Page::Downloads;
	}
	//! The game of an entry in the downloads, when the library still has it: its page
	Command open_download(int i)
	{
		if (i < 0 || i >= int(downloads.size()))
			return {};
		for (size_t g = 0; g < games.size(); g++)
			if (games[g].id == downloads[i].id) {
				// "Back" from there comes here, and from here must not lead to a game's page again, round and round
				if (before_downloads == Page::Game)
					before_downloads = Page::Library;
				return open(int(g));
			}
		return {};
	}
	void about()
	{
		if (page != Page::About)
			before = page;
		page = Page::About;
	}

	// --- the programs
	void line(const Json &j)
	{
		if (j.has("free"))
			free = uint64_t(j["free"].number);
		if (j.has("url"))
			url = j["url"].text;
		if (j.has("total")) {
			done = uint64_t(j["done"].number), total = uint64_t(j["total"].number);
			if (busy == "install" || busy == "add")
				downloads.front().done = done, downloads.front().total = total;
		}
		if (j.has("started"))
			playing = true;
		if (j.has("ok") || j.has("error"))
			last = j;
	}
	//! The program ended. What to run next, if anything.
	Command ended()
	{
		const std::string id = busy_id;
		const bool stopped = stopping;
		Command c = answered();
		// a game's page opened while another question ran has not asked its own yet, and waited for nothing for ever
		if (c.none() && !stopped && page == Page::Game)
			if (const Game *g = current(); g && g->id != id && !g->installed && !g->checked && g->error.empty() && !waits(g->id))
				return open(chosen);
		return c.none() && busy.empty() ? next() : c;
	}

private:
	//! The next of those that wait: also after one that failed or was cancelled
	Command next()
	{
		for (size_t i = 0; i < downloads.size(); i++) {
			if (downloads[i].state != Download::Waiting)
				continue;
			Game *g = game(downloads[i].id);
			if (account.empty() || !g || g->installed) { // signed out meanwhile, or no longer in the library
				downloads.erase(downloads.begin() + long(i--));
				continue;
			}
			downloads[i].state = Download::Active;
			std::stable_sort(downloads.begin(), downloads.end(), [](const Download &a, const Download &b) {
				return std::min(a.state, Download::Done) < std::min(b.state, Download::Done); // (the first is the one under way)
			});
			g->error.clear();
			return begin("install", g->id, {"cli", "install", g->id});
		}
		return {};
	}
	Command answered()
	{
		const std::string what = busy, id = busy_id;
		Json j = last;
		const bool ok = bool(j["ok"]), stopped = stopping || j["error"].text == "cancelled";
		const std::string word = ok || stopped ? "" : j["error"].text.empty() ? "stopped" : j["error"].text;
		if (what == "install" || what == "add") {
			if (what == "add" && ok)
				forget(j["id"].text); // the same app, installed again
			Download &d = downloads.front();
			d.state = ok ? Download::Done : stopped ? Download::Stopped : Download::Failed;
			d.error = word;
			d.bytes = uint64_t(j["bytes"].number);
			if (what == "add" && ok)
				d.id = j["id"].text, d.name = j["name"].text;
		}
		busy.clear(), busy_id.clear(), url.clear();
		done = total = 0;
		playing = stopping = false;
		last = Json();
		if (word == "signed-out" && what != "sign-in" && what != "add") {
			account.clear();
			page = Page::Library;
			chosen = -1, listed = true;
			for (auto &d : downloads)
				if (d.state == Download::Waiting)
					d.state = Download::Stopped;
			error = word;
			return {};
		}
		if (what == "setup-check" || what == "engine") {
			engine = ok;
			error = what == "engine" ? word : "";
			if (!ok) {
				page = Page::Engine;
				return {};
			}
			return begin("status", "", {"cli", "status"});
		}
		if (what == "status") {
			error = word;
			art = j["art"].text;
			account = j["account"].text;
			reports = j["reports"].text;
			report_id = j["report_id"].text;
			// once, as the window opens; a game that did not run says why first, and the question waits for the next time
			const bool ask = reports == "nothing" && show_id.empty() && (page == Page::Start || page == Page::Engine);
			// what is installed can be seen before Meta answers, and without an account
			games.clear();
			chosen = -1;
			for (auto &i : j["installed"].items)
				merge(i, i["complete"]);
			listed = account.empty();
			if (page == Page::Start || page == Page::Engine)
				page = Page::Library;
			steam_due = true;
			for (size_t i = 0; i < games.size(); i++)
				if (!show_id.empty() && games[i].id == show_id)
					chosen = int(i), page = Page::Game, games[i].error = show_error, front_due = true;
			show_id.clear();
			if (ask) {
				page = Page::Ask;
				return {};
			}
			return account.empty() ? Command() : begin("library", "", {"cli", "library"});
		}
		if (what == "reports") {
			if (ok && j.has("reports"))
				reports = j["reports"].text, report_id = j["report_id"].text;
			if (page != Page::Ask)
				return {};
			page = Page::Library; // answered, or the answer could not be written: asked again at the next start
			return account.empty() ? Command() : begin("library", "", {"cli", "library"});
		}
		if (what == "sign-in") {
			error = word;
			page = Page::Library;
			if (!ok)
				return {};
			account = j["account"].text;
			return begin("library", "", {"cli", "library"});
		}
		if (what == "sign-out") {
			account.clear(), games.clear();
			chosen = -1;
			page = Page::Library;
			return begin("status", "", {"cli", "status"}); // what was brought as APKs stays
		}
		if (what == "files") {
			error = word;
			for (auto &i : j["files"].items)
				files.push_back({i["path"].text, i["name"].text, uint64_t(i["size"].number)});
			return {};
		}
		if (what == "add") {
			error = word;
			if (!ok)
				return {};
			const std::string added = j["id"].text;
			if (!game(added))
				games.push_back({});
			Game &g = game(added) ? *game(added) : games.back();
			g = Game();
			g.id = added, g.name = j["name"].text, g.version = j["version"].text;
			g.bytes = uint64_t(j["bytes"].number);
			g.installed = g.local = true;
			for (size_t i = 0; i < games.size(); i++)
				if (games[i].id == added) {
					chosen = int(i);
					// who looks at the downloads stays there, and does not come back to the list of files
					if (page == Page::Downloads)
						before_downloads = Page::Library;
					else
						page = Page::Game, came = Page::Library;
				}
			steam_due = pictures_due = true;
			return {};
		}
		if (what == "library") {
			error = word;
			if (!ok)
				return {};
			pictures_due = true;
			const std::string open = current() ? current()->id : "";
			std::vector<Game> old;
			old.swap(games);
			for (auto &i : j["games"].items) {
				merge(i, i["install"]["complete"]);
				auto &g = games.back();
				g.partial = i.has("install") && !g.installed;
				g.version = i["install"]["version"].text;
				g.bytes = uint64_t(i["install"]["bytes"].number);
				for (auto &o : old)
					if (o.id == g.id)
						g.checked = o.checked, g.size = o.size, g.error = o.error;
			}
			listed = true;
			chosen = -1;
			for (size_t i = 0; i < games.size(); i++)
				if (games[i].id == open)
					chosen = int(i);
			if (chosen < 0 && page == Page::Game)
				page = Page::Library;
			return {};
		}
		if (auto *g = game(id)) {
			g->error = word;
			front_due |= what == "play" && !word.empty();
			if (what == "details" && !stopped) {
				// an answer about the game is kept; without one (no network, a program that died) it is asked again
				g->checked = ok || g->refused();
				if (ok)
					g->size = uint64_t(j["bytes"].number);
			} else if (what == "install") {
				g->partial = !ok;
				if (ok)
					g->installed = true, g->bytes = uint64_t(j["bytes"].number), g->version = j["version"].text;
			} else if (what == "remove" && ok) {
				g->installed = g->partial = false;
				g->bytes = 0;
				pictures_due = true; // they went with it; its tile has one again
				forget(id);          // it is not "installed" any more
				if (g->local) {      // nothing lists it any more
					games.erase(games.begin() + (g - games.data()));
					chosen = -1;
					page = Page::Library;
					steam_due = true;
					return {};
				}
			}
			steam_due |= ok && (what == "install" || what == "remove");
		}
		return {};
	}

	Json last;

	//! Forgets what an earlier download of that game said; the one under way and those that wait stay
	void forget(const std::string &id)
	{
		for (size_t i = downloads.size(); i--;)
			if (!id.empty() && downloads[i].id == id && downloads[i].state > Download::Waiting)
				downloads.erase(downloads.begin() + i);
	}
	void note(const std::string &id, const std::string &name, Download::State state = Download::Active)
	{
		forget(id);
		Download d;
		d.id = id, d.name = name, d.state = state;
		auto at = downloads.begin();
		while (state == Download::Waiting && at != downloads.end() && at->state <= Download::Waiting)
			++at;
		downloads.insert(at, d);
	}
	Command begin(const char *what, const std::string &id, std::vector<std::string> args)
	{
		busy = what, busy_id = id;
		done = total = 0;
		stopping = playing = sure = false;
		last = Json();
		return {std::move(args), false};
	}
	void merge(const Json &i, const Json &complete)
	{
		Game g;
		g.id = i["id"].text, g.name = i["name"].text, g.publisher = i["publisher"].text;
		g.trial = uint64_t(i["trial"].number);
		g.installed = bool(complete);
		g.local = bool(i["local"]);
		g.package = i["package"].text;
		g.bytes = uint64_t(i["bytes"].number);
		games.push_back(std::move(g));
	}
};

//! As the shops and Steam count, in thousands: the number for "{0} GB", or for "{0} MB" (`big` false).
inline std::string size_number(uint64_t bytes, bool &big)
{
	char b[32];
	big = bytes >= 1000000000;
	if (big)
		snprintf(b, sizeof(b), "%.1f", bytes / 1e9);
	else
		snprintf(b, sizeof(b), "%.0f", bytes ? std::max(1.0, bytes / 1e6) : 0.0);
	return b;
}
