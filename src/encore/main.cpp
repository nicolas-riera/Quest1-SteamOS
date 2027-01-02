// encore: the app for the Quest games one owns (docs/quest-games.md). A window on Steam's X display, which q1apps shows in VR;
// drawn only when something changes. It holds no account and speaks to no server: encore-cli does (src/questgames, a program
// of its own under the GPL), a process per question, and this one reads its lines. Closed, nothing of it runs.
#include "art.h"
#include "picture.h"
#include "view.h" // before Xlib, whose Bool and None are macros

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>

#include <fcntl.h>
#include <malloc.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <set>

extern char **environ;

static std::string env(const char *name, const std::string &otherwise)
{
	const char *v = getenv(name);
	return v && *v ? v : otherwise;
}
static const std::string Lib = env("ENCORE_LIB", "/usr/local/lib/encore");
//! Started as the window "Meta PC games" (src/metapc): its programs are in ENCORE_LIB under the same names
static const bool Pc = !env("ENCORE_PC", "").empty();

//! One program: its lines come through `out`, `in` closed means "stop" to it.
struct Child {
	pid_t pid = 0;
	int in = -1, out = -1;
	std::string text;

	bool start(const std::vector<std::string> &args)
	{
		int i[2], o[2];
		if (pipe2(i, O_CLOEXEC) || pipe2(o, O_CLOEXEC))
			return false;
		std::vector<char *> argv;
		for (auto &a : args)
			argv.push_back(const_cast<char *>(a.c_str()));
		argv.push_back(nullptr);
		posix_spawn_file_actions_t f;
		posix_spawn_file_actions_init(&f);
		posix_spawn_file_actions_adddup2(&f, i[0], 0);
		posix_spawn_file_actions_adddup2(&f, o[1], 1);
		const int e = posix_spawnp(&pid, argv[0], &f, nullptr, argv.data(), environ);
		posix_spawn_file_actions_destroy(&f);
		close(i[0]), close(o[1]);
		if (e) {
			close(i[1]), close(o[0]);
			pid = 0;
			return false;
		}
		in = i[1], out = o[0];
		text.clear();
		return true;
	}
	void stop()
	{
		if (in >= 0)
			close(in);
		in = -1;
		if (pid)
			kill(pid, SIGTERM);
	}
	//! False at the end.
	template <class F> bool read_lines(F line)
	{
		char b[8192];
		const ssize_t n = read(out, b, sizeof(b));
		if (n < 0 && errno == EINTR)
			return true;
		if (n > 0) {
			text.append(b, size_t(n));
			for (size_t at; (at = text.find('\n')) != text.npos; text.erase(0, at + 1))
				line(text.substr(0, at));
			return true;
		}
		close(out);
		out = -1;
		if (in >= 0)
			close(in);
		in = -1;
		waitpid(pid, nullptr, 0);
		pid = 0;
		return false;
	}
};

//! The games' pictures. Only those on the page are read, a small copy each, one at a time between two drawings; those that were not
//! drawn lately leave the memory. encore-cli fetches what is missing, for as long as something is: then it is gone.
struct Covers {
	struct One {
		cairo_surface_t *s = nullptr;
		bool read = false; // from the storage: there may have been none
		unsigned drawn = 0;
	};
	static const size_t Kept = 24;
	size_t kept = Kept; // while a game runs: none but what the page shows, the headset has 4 GB
	std::map<std::pair<std::string, bool>, One> all; // a game, for its page (large) or a tile
	std::vector<std::pair<std::string, bool>> wanted;
	std::set<std::string> asked;
	std::vector<std::string> asks;
	std::string folder;
	unsigned now = 0, waiting = 0;
	Child cli;

	void begin() { now++, wanted.clear(); }
	//! Meta gave new addresses: the pictures that did not come are looked at, and asked for, once more.
	void due()
	{
		asked.clear();
		for (auto &[key, one] : all)
			one.read = false;
	}
	cairo_surface_t *get(const Game &g, double w)
	{
		const auto key = std::make_pair(g.id, w > 460);
		auto &one = all[key];
		one.drawn = now;
		if (!one.read && !folder.empty())
			wanted.push_back(key);
		if (!one.s && key.second) // the tile's meanwhile
			if (auto i = all.find({g.id, false}); i != all.end())
				return i->second.s;
		return one.s;
	}
	//! After a drawing: reads one, asks for one. True when the page is to be drawn again.
	bool next()
	{
		const size_t before = all.size();
		while (all.size() > kept) {
			auto old = std::min_element(all.begin(), all.end(), [](auto &a, auto &b) { return a.second.drawn < b.second.drawn; });
			if (old->second.drawn == now)
				break;
			cairo_surface_destroy(old->second.s);
			all.erase(old);
		}
		if (!kept && all.size() < before)
			malloc_trim(0); // back to the system, not kept for the next pictures
		if (wanted.empty())
			return false;
		const auto key = wanted.front();
		wanted.erase(wanted.begin());
		auto &one = all[key];
		one.read = true;
		cairo_surface_destroy(one.s), one.s = nullptr;
		for (auto kind : tile_kinds())
			if ((one.s = picture_load(folder + "/" + key.first + "/" + kind, key.second ? 800 : 400, key.second ? 450 : 225)))
				break;
		if ((!one.s || access((folder + "/" + key.first + "/" + tile_kinds()[0]).c_str(), R_OK)) && asked.insert(key.first).second)
			ask(key.first);
		return one.s || !wanted.empty();
	}
	void ask(const std::string &id)
	{
		asks.push_back(id);
		if (cli.pid && cli.in < 0)
			return; // the last one is ending: ended() goes on
		if (!cli.pid && !cli.start({Lib + "/encore-run", "art"}))
			return asks.clear();
		for (auto &a : asks) {
			const std::string line = a + "\n";
			if (write(cli.in, line.data(), line.size()) > 0)
				waiting++;
		}
		asks.clear();
	}
	void ended()
	{
		waiting = 0;
		if (!asks.empty()) {
			const std::string last = asks.back();
			asks.pop_back(), ask(last);
		}
	}
	bool line(const Json &j)
	{
		if (j.has("looked") && waiting && !--waiting && cli.in >= 0)
			close(cli.in), cli.in = -1; // nothing more to fetch: it ends
		if (!j.has("art"))
			return false;
		again(j["art"].text);
		return true;
	}
	//! From the storage once more, the picture it has meanwhile.
	void again(const std::string &id)
	{
		for (bool large : {false, true})
			if (auto i = all.find({id, large}); i != all.end())
				i->second.read = false;
	}
};

static std::vector<std::string> program(const std::vector<std::string> &args)
{
	std::vector<std::string> v;
	if (args[0] == "setup")
		v = {"python3", Lib + "/encore-setup.py"};
	else
		v = {Lib + "/encore-run"};
	v.insert(v.end(), args.begin() + 1, args.end());
	return v;
}

//! --art NAME FROM TO: the pictures of an entry in Steam's library (encore-setup.py), in the folder TO, from the game's own in FROM;
//! FROM empty: Encore's.
static int art(const std::string &name, const std::string &from, const std::string &to)
{
	Game g;
	g.name = name;
	View v;
	v.name = window_name(Pc);
	for (auto &slot : steam_slots()) {
		cairo_surface_t *picture = nullptr;
		bool titled = true;
		for (auto kind : slot.from)
			if (!from.empty() && (picture = picture_load(from + "/" + kind, slot.w, slot.h))) {
				titled = strcmp(kind, "hero") != 0;
				break;
			}
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, slot.w, slot.h);
		cairo_t *cr = cairo_create(s);
		v.art(cr, slot.w, slot.h, from.empty() ? nullptr : &g, picture, titled);
		cairo_destroy(cr);
		const std::string file = to + "/" + slot.file;
		if (strstr(slot.file, ".jpg") ? !picture_save_jpeg(s, file) : cairo_surface_write_to_png(s, file.c_str()) != CAIRO_STATUS_SUCCESS)
			return 1;
		cairo_surface_destroy(s);
		cairo_surface_destroy(picture);
	}
	// the logo as it is, with what is transparent in it; without one, Steam writes the name
	const std::string file = to + "/logo.png";
	unlink(file.c_str());
	if (cairo_surface_t *s = from.empty() ? nullptr : picture_load(from + "/logo", 640, 360)) {
		cairo_surface_write_to_png(s, file.c_str());
		cairo_surface_destroy(s);
	}
	return 0;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (argc == 5 && !strcmp(argv[1], "--art"))
		return art(argv[2], argv[3], argv[4]);
	Display *dpy = XOpenDisplay(nullptr);
	if (!dpy) {
		fprintf(stderr, "encore: no display\n");
		return 1;
	}
	int w = 1280, h = 800;
	const Window win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, w, h, 0, 0, 0x1b2838);
	XStoreName(dpy, win, window_name(Pc));
	XClassHint cls{const_cast<char *>(Pc ? "metapc" : "encore"), const_cast<char *>(Pc ? "MetaPC" : "Encore")};
	XSetClassHint(dpy, win, &cls);
	const long pid = getpid();
	XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_PID", False), XA_CARDINAL, 32, PropModeReplace,
			reinterpret_cast<const unsigned char *>(&pid), 1);
	{ // its picture in the dashboard's bar: q1apps takes the window's
		constexpr int S = 256;
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, S, S);
		cairo_t *cr = cairo_create(s);
		View().art(cr, S, S, nullptr, nullptr, true);
		cairo_destroy(cr);
		cairo_surface_flush(s);
		std::vector<unsigned long> icon{S, S}; // longs, whatever their size: Xlib's rule for format 32
		for (int y = 0; y < S; y++) {
			const auto *row = reinterpret_cast<const uint32_t *>(cairo_image_surface_get_data(s) + y * cairo_image_surface_get_stride(s));
			icon.insert(icon.end(), row, row + S);
		}
		XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_ICON", False), XA_CARDINAL, 32, PropModeReplace,
				reinterpret_cast<const unsigned char *>(icon.data()), int(icon.size()));
		cairo_surface_destroy(s);
	}
	Atom close_atom = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	XSetWMProtocols(dpy, win, &close_atom, 1);
	XSelectInput(dpy, win, ExposureMask | StructureNotifyMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
			       LeaveWindowMask | KeyPressMask);
	XMapWindow(dpy, win);
	cairo_surface_t *screen = cairo_xlib_surface_create(dpy, win, DefaultVisual(dpy, DefaultScreen(dpy)), w, h);

	Model m;
	m.pc = Pc;
	View v;
	const std::string filter_file = env("XDG_DATA_HOME", env("HOME", "/home/steamos") + "/.local/share") + (Pc ? "/meta-pc/filter" : "/encore/filter");
	m.filter = load_filter(filter_file);
	Covers covers;
	Child child, browser, steam, front, summary;
	double summarised = -1; // when everybody's reports were last asked for
	bool again = false, steam_free = false; // its entries are done, it only fetches pictures
	v.cover = [&](const Game &g, double w) { return covers.get(g, w); };
	v.words.load(env("ENCORE_WORDS", "/usr/local/lib/q1lang/lang/en.json"), v.words.words);
	v.words.load("/usr/local/lib/q1lang/lang/en.json", v.words.english);
	bool dirty = true, quit = false;
	std::string page; // Meta's page of this sign-in, once it was opened

	auto run = [&](Command c) {
		if (c.stop)
			child.stop();
		while (!c.args.empty() && !child.start(program(c.args)))
			c = m.ended();
		dirty = true;
	};
	// Meta's page is in a browser; the address it ends on comes back here and goes to encore-cli, and nowhere else
	auto open_page = [&] {
		if (browser.pid)
			browser.stop(), again = true; // the user asks for the page once more: when this one is gone
		else if (!m.url.empty())
			browser.start({"python3", Lib + "/encore-setup.py", "browse", m.url});
	};
	auto act = [&](const Hit &hit) {
		switch (hit.act) {
		case Act::GetEngine: run(m.get_engine()); break;
		case Act::SignIn: page.clear(), run(m.sign_in()); break;
		case Act::Page: open_page(); break;
		case Act::SignOut: run(m.sign_out()); break;
		case Act::Refresh: run(m.refresh()); break;
		case Act::Open: run(m.open(hit.arg)); break;
		case Act::Install: run(m.install()); break;
		case Act::Play: run(m.play()); break;
		case Act::Remove: run(m.remove()); break;
		case Act::Cancel: run(m.cancel()); break;
		case Act::Leave: // of those that wait for the download under way
			if (hit.arg >= 0 && hit.arg < int(m.games.size()))
				m.leave(m.games[hit.arg].id);
			break;
		case Act::Back: m.back(); break;
		case Act::AddApk: run(m.pick()); break;
		case Act::Downloads: m.show_downloads(); break;
		case Act::OpenDownload: run(m.open_download(hit.arg)); break;
		case Act::Pick: run(m.add(hit.arg)); break;
		case Act::About: m.about(); break;
		case Act::Answer: run(m.answer(hit.arg != 0)); break;
		case Act::Reports: run(m.send_reports(hit.arg != 0)); break;
		case Act::Filter:
			m.filter = Filter(hit.arg), v.scroll = 0;
			save_filter(filter_file, m.filter);
			break;
		default: return;
		}
		dirty = true;
	};
	if (const std::string show = env("ENCORE_SHOW", ""); show.find(' ') != show.npos)
		m.show_id = show.substr(0, show.find(' ')), m.show_error = show.substr(show.find(' ') + 1);
	run(m.start());

	// the page as it is; `moving` alone: only the places where something turns, the rest of the window stays
	auto seconds = [] {
		timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		return t.tv_sec + t.tv_nsec / 1e9;
	};
	auto draw = [&](bool moving) {
		v.now = seconds();
		covers.folder = m.art;
		covers.kept = m.busy == "play" ? 0 : Covers::Kept;
		if (m.pictures_due)
			m.pictures_due = false, covers.due();
		covers.begin();
		cairo_t *cr = cairo_create(screen);
		if (moving) {
			for (auto &s : v.spins)
				cairo_rectangle(cr, s.x, s.y, s.w, s.h);
			cairo_clip(cr);
		}
		cairo_push_group(cr); // at once, without a flicker
		v.draw(cr, w, h, m);
		cairo_pop_group_to_source(cr);
		cairo_paint(cr);
		cairo_destroy(cr);
		cairo_surface_flush(screen);
		XFlush(dpy);
	};

	Hit down{0, 0, 0, 0, Act::Nothing, 0};
	Pull pull;
	Glide glide;
	const double Frame = 1.0 / 60;
	double stepped = 0; // when the glide was last moved on
	Places places;
	while (!quit) {
		while (XPending(dpy)) {
			XEvent e;
			XNextEvent(dpy, &e);
			switch (e.type) {
			case Expose: dirty = true; break;
			case ConfigureNotify:
				if (e.xconfigure.width != w || e.xconfigure.height != h) {
					w = e.xconfigure.width, h = e.xconfigure.height;
					cairo_xlib_surface_set_size(screen, w, h);
					dirty = true;
				}
				break;
			case MotionNotify: {
				const Hit a = v.at(v.px, v.py), b = v.at(e.xmotion.x, e.xmotion.y);
				v.px = e.xmotion.x, v.py = e.xmotion.y;
				if (const double s = pull.move(e.xmotion.y, v.scroll, v.scroll_max); s != v.scroll)
					v.scroll = s, dirty = true;
				dirty |= a.x != b.x || a.y != b.y || a.act != b.act; // drawn again only when it changes what is lit
				break;
			}
			case LeaveNotify: v.px = v.py = -1, dirty = true; break;
			case ButtonPress:
				if (e.xbutton.button == 1) {
					glide.stop(); // a hand on the page holds it
					down = v.at(e.xbutton.x, e.xbutton.y), pull.press(e.xbutton.y, v.scroll);
				} else if (e.xbutton.button == 4 || e.xbutton.button == 5) {
					const bool still = !glide.on;
					glide.push(v.scroll, e.xbutton.button == 4 ? -90 : 90, v.scroll_max);
					if (still && glide.on)
						stepped = seconds() - Frame; // it moves in the very next drawing
				}
				break;
			case ButtonRelease:
				if (e.xbutton.button == 1) {
					const Hit up = v.at(e.xbutton.x, e.xbutton.y);
					if (pull.release() && up.act == down.act && up.arg == down.arg)
						act(up);
				}
				break;
			case KeyPress: {
				const KeySym k = XLookupKeysym(&e.xkey, 0);
				if (k == XK_Escape)
					act({0, 0, 0, 0, Act::Back, 0});
				break;
			}
			case ClientMessage: quit |= Atom(e.xclient.data.l[0]) == close_atom; break;
			}
		}
		if (quit) // nothing else may come: the poll below would hold the closed window until the pointer moves
			break;
		if (int(m.page) != places.page) { // another page has its own place
			v.scroll = places.turn(int(m.page), int(Page::Library), v.scroll);
			glide.stop(), dirty = true;
		}
		if (glide.on) {
			if (const double now = seconds(); now - stepped >= Frame * .9) {
				v.scroll = glide.step(v.scroll, now - stepped);
				stepped = now, dirty = true;
			}
		}
		if (dirty) {
			dirty = false;
			draw(false);
			dirty = covers.next();
		}
		// Steam's library follows what is installed; nothing here waits for it
		if (m.steam_due && !steam.pid)
			m.steam_due = steam_free = false, steam.start({"python3", Lib + "/encore-setup.py", "steam"});
		else if (m.steam_due && steam_free && steam.in >= 0)
			steam.stop(); // a game came or went: its entry does not wait for the others' pictures
		// SteamVR closed the dashboard as the game was to start
		if (m.front_due && !front.pid)
			m.front_due = false, front.start({"python3", Lib + "/encore-setup.py", "front"});
		// What everybody's reports say of the games, only after a yes (encore-cli keeps it, and asks it once an hour at
		// most): in a program of its own, which nothing here waits for
		if (m.reports == "yes" && !summary.pid && m.busy != "play" &&
		    (summarised < 0 || (m.page == Page::Game && seconds() - summarised > 3600)))
			summarised = seconds(), summary.start({Lib + "/encore-run", "reports", "summary"});
		pollfd p[7] = {{ConnectionNumber(dpy), POLLIN, 0}, {child.out, POLLIN, 0}, {covers.cli.out, POLLIN, 0},
			       {browser.out, POLLIN, 0}, {steam.out, POLLIN, 0}, {front.out, POLLIN, 0},
			       {summary.out, POLLIN, 0}};
		if (XPending(dpy))
			continue;
		// a page that glides is drawn 60 times a second and a spinner 20; with neither, nothing wakes this program
		int wait = v.spins.empty() ? -1 : 50;
		if (glide.on)
			wait = std::max(1, int((stepped + Frame - seconds()) * 1000));
		if (!poll(p, 7, dirty ? 0 : wait) && !dirty && !glide.on)
			draw(true);
		if (p[1].revents) {
			if (!child.read_lines([&](const std::string &s) { m.line(Json::parse(s)); }))
				run(m.ended());
			if (!m.url.empty() && page != m.url)
				page = m.url, open_page();
			if (m.url.empty() && browser.pid)
				browser.stop();
			dirty = true;
		}
		if (p[3].revents && !browser.read_lines([&](const std::string &s) {
			    std::string address = Json::parse(s)["address"].text + "\n";
			    if (address.size() > 1 && m.busy == "sign-in" && child.in >= 0 &&
				write(child.in, address.data(), address.size()) < 0)
				    fprintf(stderr, "encore: encore-cli takes no address\n");
		    }) && again)
			again = false, open_page();
		if (p[5].revents)
			front.read_lines([](const std::string &) {});
		if (p[6].revents)
			summary.read_lines([&](const std::string &s) { m.summary(Json::parse(s)), dirty = true; });
		if (p[4].revents)
			steam.read_lines([&](const std::string &s) { steam_free |= bool(Json::parse(s)["entries"]); });
		if (p[2].revents && !covers.cli.read_lines([&](const std::string &s) { dirty |= covers.line(Json::parse(s)); }))
			covers.ended();
	}
	// a download goes on at the next start from what it has; a game that runs goes on
	if (m.busy != "play")
		child.stop();
	browser.stop();
	covers.cli.stop();
	summary.stop();
	return 0;
}
