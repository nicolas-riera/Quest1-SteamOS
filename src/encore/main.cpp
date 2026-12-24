// encore: the app for the Quest games one owns (docs/quest-games.md). A window on Steam's X display, which q1apps shows in VR;
// drawn only when something changes. It holds no account and speaks to no server: encore-cli does (src/questgames, a program
// of its own under the GPL), a process per question, and this one reads its lines. Closed, nothing of it runs.
#include "view.h" // before Xlib, whose Bool and None are macros

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstring>
#include <set>
#include <tuple>

extern char **environ;

static std::string env(const char *name, const std::string &otherwise)
{
	const char *v = getenv(name);
	return v && *v ? v : otherwise;
}
static const std::string Lib = env("ENCORE_LIB", "/usr/local/lib/encore");
static const std::string Cache = env("XDG_CACHE_HOME", env("HOME", "/tmp") + "/.cache") + "/encore";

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

//! The games' pictures: asked for once, one at a time, kept on the storage; small copies in memory.
struct Covers {
	std::map<std::string, cairo_surface_t *> pictures; // null: none to be had
	std::set<std::string> wanted;
	Child child;
	std::string now;

	static std::string file(const std::string &url)
	{
		uint64_t h = 14695981039346656037ull;
		for (unsigned char c : url.substr(0, url.find('?'))) // what follows is a signature that changes
			h = (h ^ c) * 1099511628211ull;
		char b[32];
		snprintf(b, sizeof(b), "/%016llx", (unsigned long long)h);
		return Cache + b;
	}
	static cairo_surface_t *load(const std::string &name)
	{
		GdkPixbuf *p = gdk_pixbuf_new_from_file_at_scale(name.c_str(), 720, 720, TRUE, nullptr);
		if (!p)
			return nullptr;
		const int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), n = gdk_pixbuf_get_n_channels(p),
			  from = gdk_pixbuf_get_rowstride(p);
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
		const unsigned char *a = gdk_pixbuf_read_pixels(p);
		unsigned char *b = cairo_image_surface_get_data(s);
		const int to = cairo_image_surface_get_stride(s);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				const unsigned char *q = a + y * from + x * n;
				reinterpret_cast<uint32_t *>(b + y * to)[x] = q[0] << 16 | q[1] << 8 | q[2];
			}
		cairo_surface_mark_dirty(s);
		g_object_unref(p);
		return s;
	}
	cairo_surface_t *get(const std::string &url)
	{
		auto i = pictures.find(url);
		if (i != pictures.end())
			return i->second;
		if (access(file(url).c_str(), R_OK) == 0)
			return pictures[url] = load(file(url));
		if (url.rfind("https://", 0) == 0)
			wanted.insert(url);
		return nullptr;
	}
	void next()
	{
		if (child.pid || wanted.empty())
			return;
		now = *wanted.begin();
		wanted.erase(wanted.begin());
		// the picture's address is public; nothing of the account goes with it
		if (!child.start({"curl", "-fsS", "--proto", "=https", "--max-time", "20", "--max-filesize", "4000000", "-o", file(now) + ".part", now}))
			pictures[now] = nullptr;
	}
	void ended()
	{
		const std::string f = file(now);
		if (rename((f + ".part").c_str(), f.c_str()) == 0)
			pictures[now] = load(f);
		else
			pictures[now] = nullptr;
	}
};

//! GDK's own function for this needs GTK.
static GdkPixbuf *gdk_pixbuf_get_from_surface_rgb(cairo_surface_t *s, int w, int h)
{
	cairo_surface_flush(s);
	GdkPixbuf *p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, w, h);
	for (int y = 0; y < h; y++) {
		auto *from = reinterpret_cast<const uint32_t *>(cairo_image_surface_get_data(s) + y * cairo_image_surface_get_stride(s));
		unsigned char *to = gdk_pixbuf_get_pixels(p) + y * gdk_pixbuf_get_rowstride(p);
		for (int x = 0; x < w; x++, to += 3)
			to[0] = from[x] >> 16 & 255, to[1] = from[x] >> 8 & 255, to[2] = from[x] & 255;
	}
	return p;
}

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

//! --art COVER NAME FOLDER: the pictures of an entry in Steam's library (encore-setup.py). COVER empty: Encore's own.
static int art(const std::string &file, const std::string &name, const std::string &folder)
{
	cairo_surface_t *picture = file.empty() ? nullptr : Covers::load(file);
	Game g;
	g.name = name, g.cover = "x";
	View v;
	v.cover = [&](const std::string &) { return picture; };
	for (auto [to, w, h] : {std::tuple{"portrait.jpg", 600, 900}, {"wide.jpg", 920, 430}, {"hero.jpg", 1920, 620}, {"icon.png", 256, 256}}) {
		cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
		cairo_t *cr = cairo_create(s);
		v.art(cr, w, h, file.empty() ? nullptr : &g);
		cairo_destroy(cr);
		GdkPixbuf *p = gdk_pixbuf_get_from_surface_rgb(s, w, h);
		const bool jpeg = strstr(to, ".jpg");
		gdk_pixbuf_save(p, (folder + "/" + to).c_str(), jpeg ? "jpeg" : "png", nullptr, jpeg ? "quality" : nullptr, "88", nullptr);
		g_object_unref(p);
		cairo_surface_destroy(s);
	}
	return 0;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (argc == 5 && !strcmp(argv[1], "--art"))
		return art(argv[2], argv[3], argv[4]);
	mkdir(env("XDG_CACHE_HOME", env("HOME", "/tmp") + "/.cache").c_str(), 0700);
	mkdir(Cache.c_str(), 0700);
	Display *dpy = XOpenDisplay(nullptr);
	if (!dpy) {
		fprintf(stderr, "encore: no display\n");
		return 1;
	}
	int w = 1280, h = 800;
	const Window win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, w, h, 0, 0, 0x1b2838);
	XStoreName(dpy, win, "Encore");
	XClassHint cls{const_cast<char *>("encore"), const_cast<char *>("Encore")};
	XSetClassHint(dpy, win, &cls);
	const long pid = getpid();
	XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_PID", False), XA_CARDINAL, 32, PropModeReplace,
			reinterpret_cast<const unsigned char *>(&pid), 1);
	Atom close_atom = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
	XSetWMProtocols(dpy, win, &close_atom, 1);
	XSelectInput(dpy, win, ExposureMask | StructureNotifyMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
			       LeaveWindowMask | KeyPressMask);
	XMapWindow(dpy, win);
	cairo_surface_t *screen = cairo_xlib_surface_create(dpy, win, DefaultVisual(dpy, DefaultScreen(dpy)), w, h);

	Model m;
	View v;
	Covers covers;
	Child child, browser, steam;
	bool again = false;
	v.cover = [&](const std::string &url) { return covers.get(url); };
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
		case Act::Back: m.back(); break;
		case Act::About: m.about(); break;
		default: return;
		}
		dirty = true;
	};
	if (const std::string show = env("ENCORE_SHOW", ""); show.find(' ') != show.npos)
		m.show_id = show.substr(0, show.find(' ')), m.show_error = show.substr(show.find(' ') + 1);
	run(m.start());

	Hit down{0, 0, 0, 0, Act::Nothing, 0};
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
				dirty |= a.x != b.x || a.y != b.y || a.act != b.act; // drawn again only when it changes what is lit
				break;
			}
			case LeaveNotify: v.px = v.py = -1, dirty = true; break;
			case ButtonPress:
				if (e.xbutton.button == 1)
					down = v.at(e.xbutton.x, e.xbutton.y);
				else if (e.xbutton.button == 4 || e.xbutton.button == 5) {
					v.scroll = std::clamp(v.scroll + (e.xbutton.button == 4 ? -90 : 90), 0.0, v.scroll_max);
					dirty = true;
				}
				break;
			case ButtonRelease:
				if (e.xbutton.button == 1) {
					const Hit up = v.at(e.xbutton.x, e.xbutton.y);
					if (up.act == down.act && up.arg == down.arg)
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
		if (dirty) {
			dirty = false;
			cairo_t *cr = cairo_create(screen);
			cairo_push_group(cr); // at once, without a flicker
			v.draw(cr, w, h, m);
			cairo_pop_group_to_source(cr);
			cairo_paint(cr);
			cairo_destroy(cr);
			cairo_surface_flush(screen);
			XFlush(dpy);
			covers.next();
		}
		// Steam's library follows what is installed; nothing here waits for it
		if (m.steam_due && !steam.pid)
			m.steam_due = false, steam.start({"python3", Lib + "/encore-setup.py", "steam"});
		pollfd p[5] = {{ConnectionNumber(dpy), POLLIN, 0}, {child.out, POLLIN, 0}, {covers.child.out, POLLIN, 0},
			       {browser.out, POLLIN, 0}, {steam.out, POLLIN, 0}};
		if (XPending(dpy))
			continue;
		poll(p, 5, -1);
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
		if (p[4].revents)
			steam.read_lines([](const std::string &) {});
		if (p[2].revents && !covers.child.read_lines([](const std::string &) {}))
			covers.ended(), dirty = true, covers.next();
	}
	// a download goes on at the next start from what it has; a game that runs goes on
	if (m.busy != "play")
		child.stop();
	browser.stop();
	return 0;
}
