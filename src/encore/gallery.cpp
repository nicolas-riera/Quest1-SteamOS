// gallery: Encore's pages with made-up contents, as pictures: no headset, no window, no account (as app/examples/gallery).
//   gallery FOLDER WORDS.json [WIDTHxHEIGHT] [page...]
#include <cairo.h>

#include <cmath>
#include <cstdio>
#include <functional>
#include <map>

#include "view.h"

static Model with(std::vector<const char *> lines, std::function<Command(Model &)> then = {})
{
	Model m;
	m.start();
	for (const char *l : lines) {
		if (std::string(l) == "END") {
			m.ended();
			continue;
		}
		m.line(Json::parse(l));
	}
	if (then)
		then(m);
	return m;
}

//! Covers of games that do not exist: hills under a sun, in colours of the name's.
static cairo_surface_t *made_up(const Game &g)
{
	static std::map<std::string, cairo_surface_t *> kept;
	auto &s = kept[g.id];
	if (s || g.id == "10005") // one without any picture
		return s;
	unsigned n = 7;
	for (unsigned char c : g.name)
		n = n * 31 + c;
	s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 800, 450);
	cairo_t *cr = cairo_create(s);
	const double hue = n % 97 / 97.0;
	auto paint = [&](double k, double dark) {
		cairo_set_source_rgb(cr, dark * (.5 + .5 * std::cos(6.28 * (hue + k))), dark * (.5 + .5 * std::cos(6.28 * (hue + k + .33))),
				     dark * (.5 + .5 * std::cos(6.28 * (hue + k + .67))));
	};
	paint(0, .95), cairo_paint(cr);
	paint(.15, 1), cairo_arc(cr, 200 + n % 400, 150, 70, 0, 6.29), cairo_fill(cr);
	for (int hill = 0; hill < 3; hill++) {
		paint(.35 + hill * .1, .75 - hill * .2);
		cairo_move_to(cr, 0, 450);
		for (int x = 0; x <= 800; x += 10)
			cairo_line_to(cr, x, 240 + hill * 60 + 40 * std::sin(x / (90.0 - hill * 20) + n % 13 + hill * 2));
		cairo_line_to(cr, 800, 450), cairo_fill(cr);
	}
	cairo_destroy(cr);
	return s;
}

int main(int argc, char **argv)
{
	if (argc < 3)
		return fprintf(stderr, "gallery FOLDER WORDS.json [WIDTHxHEIGHT] [page...]\n"), 2;
	int w = 1280, h = 800;
	if (argc > 3)
		sscanf(argv[3], "%dx%d", &w, &h);
	// games that do not exist, of nobody
	const char *status = R"({"ok":true,"account":"Alex","installed":[],"free":31200000000})";
	const char *library =
	    R"({"ok":true,"complete":true,"free":31200000000,"games":[
	    {"id":"10001","name":"Paper Lanterns","publisher":"Example Studio","install":{"version":"1.4.2","bytes":812000000,"complete":true}},
	    {"id":"10002","name":"Harbour Pilot","publisher":"Example Studio","install":{"version":"2.0","bytes":1430000000,"complete":true}},
	    {"id":"10003","name":"The Clockmaker's Attic","publisher":"Sample Games"},
	    {"id":"10004","name":"Orbit Choir","publisher":"Sample Games","trial":1800},
	    {"id":"10005","name":"Low Tide","publisher":"Example Studio"},
	    {"id":"10006","name":"Northern Kites","publisher":"Nobody & Sons"},
	    {"id":"10007","name":"Glasshouse","publisher":"Nobody & Sons"},
	    {"id":"10008","name":"A Very Long Name for a Very Small Game About Trains","publisher":"Sample Games"}]})";
	std::map<std::string, std::function<Model()>> pages;
	pages["1-engine"] = [] { return with({R"({"error":"engine"})", "END"}); };
	pages["2-engine-download"] = [] {
		Model m = with({R"({"error":"engine"})", "END"});
		m.get_engine();
		m.line(Json::parse(R"({"done":28000000,"total":67427092})"));
		return m;
	};
	pages["3-sign-in"] = [] { return with({R"({"ok":true})", "END", R"({"ok":true,"installed":[],"free":31200000000})", "END"}); };
	pages["4-sign-in-page"] = [] {
		Model m = with({R"({"ok":true})", "END", R"({"ok":true,"installed":[],"free":31200000000})", "END"});
		m.sign_in();
		m.line(Json::parse(R"({"url":"https://example.invalid/"})"));
		return m;
	};
	auto listed = [=] { return with({R"({"ok":true})", "END", status, "END", library, "END"}); };
	pages["5-library"] = listed;
	pages["6-game"] = [=] {
		Model m = listed();
		m.open(2);
		m.line(Json::parse(R"({"ok":true,"version":"1.1","bytes":967000000,"free":31200000000})"));
		m.ended();
		return m;
	};
	pages["7-installing"] = [=] {
		Model m = listed();
		m.open(2), m.ended(), m.install();
		m.line(Json::parse(R"({"done":551000000,"total":967000000})"));
		return m;
	};
	pages["8-installed"] = [=] {
		Model m = listed();
		m.open(0);
		return m;
	};
	pages["9-running"] = [=] {
		Model m = listed();
		m.open(0), m.play();
		m.line(Json::parse(R"({"started":true})"));
		return m;
	};
	pages["10-not-owned"] = [=] {
		Model m = listed();
		m.open(1), m.play();
		m.line(Json::parse(R"({"error":"not-owned","text":""})"));
		m.ended();
		return m;
	};
	pages["11-offline"] = [=] {
		Model m = listed();
		m.refresh();
		m.line(Json::parse(R"({"error":"offline","text":""})"));
		m.ended();
		return m;
	};
	pages["12-about"] = [=] {
		Model m = listed();
		m.about();
		return m;
	};
	pages["13-signed-out"] = [] { return with({R"({"ok":true})", "END", R"({"ok":true,"installed":[],"free":31200000000})", "END"}); };
	const char *found = R"({"ok":true,"files":[
	    {"path":"a","name":"Downloads/wivrn-client.apk","size":38000000},
	    {"path":"b","name":"Downloads/a_port_of_an_old_shooter_v2.zip","size":1240000000},
	    {"path":"c","name":"Downloads/Paper Plane/paper-plane.apk","size":412000000},
	    {"path":"d","name":"streaming.apk","size":52000000}]})";
	auto picking = [=] {
		Model m = listed();
		m.pick();
		m.line(Json::parse(found));
		m.ended();
		return m;
	};
	pages["14-files"] = picking;
	pages["15-adding"] = [=] {
		Model m = picking();
		m.add(1);
		m.line(Json::parse(R"({"done":551000000,"total":1240000000})"));
		return m;
	};
	pages["16-add-refused"] = [=] {
		Model m = picking();
		m.add(2);
		m.line(Json::parse(R"({"error":"sign-in-first","text":""})"));
		m.ended();
		return m;
	};
	pages["17-no-files"] = [=] {
		Model m = listed();
		m.pick();
		m.line(Json::parse(R"({"ok":true,"files":[]})"));
		m.ended();
		return m;
	};
	pages["18-installed-only"] = [=] {
		Model m = listed();
		m.filter = Filter::Installed;
		return m;
	};
	pages["19-nothing-installed"] = [] {
		Model m = with({R"({"ok":true})", "END", R"({"ok":true,"account":"Alex","installed":[],"free":31200000000})", "END",
				R"({"ok":true,"games":[{"id":"10003","name":"The Clockmaker's Attic"}]})", "END"});
		m.filter = Filter::Installed;
		return m;
	};
	pages["20-loading-start"] = [] { return with({}); };
	pages["21-loading-library"] = [=] { return with({R"({"ok":true})", "END", status, "END"}); };
	pages["22-loading-more"] = [=] {
		Model m = listed();
		m.refresh();
		m.line(Json::parse(R"({"done":40,"total":100})"));
		return m;
	};
	pages["23-loading-game"] = [=] {
		Model m = listed();
		m.open(2);
		return m;
	};
	pages["24-starting"] = [=] {
		Model m = listed();
		m.open(0), m.play();
		return m;
	};
	pages["25-downloads"] = [=] {
		Model m = listed();
		m.open(2), m.ended(), m.install();
		m.line(Json::parse(R"({"ok":true,"bytes":967000000})")), m.ended();
		m.games.push_back({}), m.games.back().id = "10009", m.games.back().name = "A Very Long Name for a Very Small Game About Trains";
		m.open(int(m.games.size()) - 1), m.ended(), m.install();
		m.line(Json::parse(R"({"error":"space"})")), m.ended();
		m.open(3), m.ended(), m.install(), m.cancel(), m.ended();
		m.open(4), m.ended(), m.install();
		m.line(Json::parse(R"({"done":551000000,"total":967000000})"));
		m.show_downloads();
		return m;
	};
	// one under way and two that wait for it (#287): the list, a game that waits, the library
	auto queue = [=] {
		Model m = listed();
		m.open(2), m.ended(), m.install();
		m.open(3), m.install(), m.open(4), m.install();
		m.line(Json::parse(R"({"done":551000000,"total":967000000})"));
		return m;
	};
	pages["27a-queue"] = [=] {
		Model m = queue();
		m.show_downloads();
		return m;
	};
	pages["27b-game-waits"] = [=] { return queue(); };
	pages["27c-library-queue"] = [=] {
		Model m = queue();
		m.back();
		return m;
	};
	pages["26-no-downloads"] = [=] {
		Model m = listed();
		m.show_downloads();
		return m;
	};
	pages["27-library-downloading"] = [=] {
		Model m = listed();
		m.open(2), m.ended(), m.install();
		m.line(Json::parse(R"({"done":551000000,"total":967000000})"));
		m.back();
		return m;
	};
	// the performance reports: what a server's address brings
	const char *unasked = R"({"ok":true,"account":"Alex","installed":[],"free":31200000000,"reports":"nothing"})";
	auto said = [=](const char *yes_no) {
		Model m = listed();
		m.reports = yes_no;
		m.report_id = "3f9c0a5e7b1d4c2e8a6f0b9d1c3e5a7f";
		m.summary(Json::parse(R"({"games":{"com.example.lanterns":{"sessions":128,"fps_mean":71.4,"fps_low1":52,"late_percent":1,"crash_percent":8},
		    "com.example.attic":{"sessions":7,"fps_mean":59.6,"fps_low1":31,"late_percent":4,"crash_percent":0}}})"));
		m.games[0].package = "com.example.lanterns", m.games[2].package = "com.example.attic";
		return m;
	};
	pages["28-ask"] = [=] { return with({R"({"ok":true})", "END", unasked, "END"}); };
	pages["29-about-reports"] = [=] {
		Model m = said("yes");
		m.about();
		return m;
	};
	pages["30-about-reports-off"] = [=] {
		Model m = said("no");
		m.about();
		return m;
	};
	pages["31-about-never-asked-yes"] = [=] {
		Model m = said("no");
		m.report_id.clear();
		m.about();
		return m;
	};
	pages["32-game-tested-installed"] = [=] {
		Model m = said("yes");
		m.open(0);
		return m;
	};
	pages["33-game-tested"] = [=] {
		Model m = said("no");
		m.open(2);
		m.line(Json::parse(R"({"ok":true,"version":"1.1","bytes":967000000,"free":31200000000})"));
		m.ended();
		return m;
	};
	for (auto &[name, make] : pages) {
		bool wanted = argc <= 4;
		for (int i = 4; i < argc; i++)
			wanted |= name.find(argv[i]) != name.npos;
		if (!wanted)
			continue;
		View v;
		v.cover = [](const Game &g, double) { return made_up(g); };
		v.words.load(argv[2], v.words.words);
		if (name == "5-library")
			v.px = 420, v.py = 300; // the pointer over a game
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
		cairo_t *cr = cairo_create(s);
		v.draw(cr, w, h, make());
		cairo_destroy(cr);
		const std::string file = std::string(argv[1]) + "/" + name + ".png";
		if (cairo_surface_write_to_png(s, file.c_str()) != CAIRO_STATUS_SUCCESS)
			return fprintf(stderr, "gallery: %s\n", file.c_str()), 1;
		cairo_surface_destroy(s);
	}
	return 0;
}
