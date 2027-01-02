// view.cpp: see view.h.
#include "view.h"

#include "art.h"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace {
// the colours of our PC app's dark theme (app/ui/theme.slint)
enum : unsigned {
	Bg = 0x1b2838, Deep = 0x111a26, Panel = 0x24364b, Hover = 0x2e4560, Border = 0x46617f, Accent = 0x5bb8ff,
	AccentHover = 0x86caff, OnAccent = 0x0c1622, Text = 0xe6edf4, Dim = 0xa7b8ca, Good = 0x7ed492, Bad = 0xff9486,
};
const double Margin = 40, Head = 88;

void color(cairo_t *cr, unsigned c, double a = 1)
{
	cairo_set_source_rgba(cr, (c >> 16 & 255) / 255.0, (c >> 8 & 255) / 255.0, (c & 255) / 255.0, a);
}
void rounded(cairo_t *cr, double x, double y, double w, double h, double r)
{
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}
PangoLayout *layout(cairo_t *cr, const std::string &s, double size, bool bold)
{
	PangoLayout *l = pango_cairo_create_layout(cr);
	PangoFontDescription *d = pango_font_description_new();
	pango_font_description_set_family(d, "Noto Sans, sans-serif");
	pango_font_description_set_absolute_size(d, size * PANGO_SCALE);
	pango_font_description_set_weight(d, bold ? PANGO_WEIGHT_SEMIBOLD : PANGO_WEIGHT_NORMAL);
	pango_layout_set_font_description(l, d);
	pango_font_description_free(d);
	pango_layout_set_text(l, s.c_str(), int(s.size()));
	return l;
}
std::string percent(uint64_t done, uint64_t total)
{
	return total ? std::to_string(std::min<uint64_t>(100, done * 100 / total)) + " %" : "";
}
} // namespace

void Words::load(const std::string &file, std::map<std::string, std::string> &into)
{
	std::ifstream f(file);
	std::stringstream s;
	s << f.rdbuf();
	for (auto &[k, v] : Json::parse(s.str()).fields)
		if (k.rfind("encore.", 0) == 0)
			into[k.substr(7)] = v.text;
}

std::string Words::operator()(const std::string &key, const std::string &arg) const
{
	auto i = words.find(key);
	if (i == words.end())
		i = english.find(key);
	std::string s = i == english.end() ? key : i->second;
	if (size_t at = s.find("{0}"); at != s.npos)
		s.replace(at, 3, arg);
	return s;
}

Hit View::at(double x, double y) const
{
	for (auto i = hits.rbegin(); i != hits.rend(); ++i)
		if (i->has(x, y))
			return *i;
	return {0, 0, 0, 0, Act::Nothing, 0};
}

double View::text_width(const std::string &s, double size, bool bold)
{
	PangoLayout *l = layout(cr, s, size, bold);
	int w;
	pango_layout_get_pixel_size(l, &w, nullptr);
	g_object_unref(l);
	return w;
}

//! align 0: from x, 1: centred on x, 2: ends at x. Cut with an ellipsis at `width` after `lines`. Returns its height.
double View::text(double x, double y, const std::string &s, double size, unsigned c, double width, bool bold, int align, int lines)
{
	PangoLayout *l = layout(cr, s, size, bold);
	if (width > 0) {
		pango_layout_set_width(l, int(width * PANGO_SCALE));
		pango_layout_set_height(l, -lines);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
		pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
		pango_layout_set_alignment(l, align == 1 ? PANGO_ALIGN_CENTER : align == 2 ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
	}
	int w, h;
	pango_layout_get_pixel_size(l, &w, &h);
	const double full = width > 0 ? width : w;
	cairo_move_to(cr, align == 1 ? x - full / 2 : align == 2 ? x - full : x, y);
	color(cr, c);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	return h;
}

void View::box(double x, double y, double w, double h, double r, unsigned c)
{
	rounded(cr, x, y, w, h, r);
	color(cr, c);
	cairo_fill(cr);
}

double View::button(double x, double y, const std::string &label, Act act, int kind, double width, bool on, int arg)
{
	const double h = 52, w = std::max(width, text_width(label, 20, true) + 48);
	const bool over = on && px >= x && px < x + w && py >= y && py < y + h;
	const unsigned back = kind == 1 && on ? (over ? AccentHover : Accent) : over ? Hover : Panel;
	box(x, y, w, h, 8, back);
	if (kind != 1 || !on) {
		rounded(cr, x + .5, y + .5, w - 1, h - 1, 8);
		color(cr, over ? Accent : Border);
		cairo_set_line_width(cr, 1);
		cairo_stroke(cr);
	}
	text(x + w / 2, y + 12, label, 20, !on ? Dim : kind == 1 ? OnAccent : kind == 2 ? Bad : Text, 0, true, 1);
	if (on)
		hits.push_back({x, y, w, h, act, arg});
	return w;
}

void View::bar(double x, double y, double w, double part)
{
	box(x, y, w, 10, 5, Deep);
	if (part > 0)
		box(x, y, std::max(10.0, w * std::min(1.0, part)), 10, 5, Accent);
}

void View::spinner(double cx, double cy, double r)
{
	const double at = std::fmod(now * 5, 2 * M_PI);
	cairo_set_line_width(cr, r / 4);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	color(cr, Border);
	cairo_new_sub_path(cr);
	cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
	cairo_stroke(cr);
	color(cr, Accent);
	cairo_arc(cr, cx, cy, r, at, at + M_PI * .7);
	cairo_stroke(cr);
	const double reach = r * 1.25 + 1;
	spins.push_back({cx - reach, cy - reach, 2 * reach, 2 * reach});
}

void View::waiting(double cx, double y, const std::string &word)
{
	const double r = 26, gap = 24, w = text_width(word, 30, true), all = 2 * r + gap + w;
	spinner(cx - all / 2 + r, y + 32, r);
	text(cx - all / 2 + 2 * r + gap, y + 11, word, 30, Text, 0, true);
}

//! Encore's sign: a play mark, and the arrow that goes round again (encore.svg)
void View::mark(double x, double y, double s)
{
	cairo_save(cr);
	cairo_translate(cr, x + s / 2, y + s / 2);
	cairo_scale(cr, s / 64, s / 64);
	color(cr, Accent);
	cairo_set_line_width(cr, 6);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_arc(cr, 0, 0, 26, -M_PI * 0.30, M_PI * 1.44);
	cairo_stroke(cr);
	cairo_move_to(cr, 1, -34), cairo_line_to(cr, 17, -25), cairo_line_to(cr, 2, -14);
	cairo_close_path(cr);
	cairo_fill(cr);
	color(cr, Text);
	cairo_move_to(cr, -8, -12), cairo_line_to(cr, 14, 1), cairo_line_to(cr, -8, 14);
	cairo_close_path(cr);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	cairo_set_line_width(cr, 4);
	cairo_fill_preserve(cr), cairo_stroke(cr);
	cairo_restore(cr);
}

//! `s` in the place, as art.h says. What it leaves free has the same picture behind, large and dark.
void View::placed(cairo_surface_t *s, double x, double y, double w, double h)
{
	const double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
	const Place p = place(iw, ih, w, h), all = place(iw, ih, w, h, 1);
	auto paint = [&](const Place &at) {
		cairo_save(cr);
		cairo_translate(cr, x + at.x, y + at.y);
		cairo_scale(cr, at.w / iw, at.h / ih);
		cairo_set_source_surface(cr, s, 0, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	};
	cairo_save(cr);
	cairo_rectangle(cr, x, y, w, h);
	cairo_clip(cr);
	color(cr, Deep);
	cairo_paint(cr);
	if (p.whole) {
		paint(all);
		color(cr, Deep, .75);
		cairo_paint(cr);
	}
	paint(p);
	cairo_restore(cr);
}

void View::picture(const Game &g, double x, double y, double w, double h, double r)
{
	cairo_save(cr);
	rounded(cr, x, y, w, h, r);
	cairo_clip(cr);
	cairo_surface_t *s = cover ? cover(g, w) : nullptr;
	if (s) {
		placed(s, x, y, w, h);
	} else {
		// no picture: a colour of the game's own, and its name
		unsigned hash = 2166136261u;
		for (unsigned char c : g.name)
			hash = (hash ^ c) * 16777619u;
		const unsigned tones[] = {0x31506f, 0x3f4a7a, 0x2f5f63, 0x5a4870, 0x6a4a52, 0x4d5d3d};
		color(cr, tones[hash % 6]);
		cairo_paint(cr);
		cairo_restore(cr);
		const double size = std::min(w / 14, h / 7);
		text(x + w / 2, y + h / 2 - size * .7, g.name, size, Text, w - size, true, 1, 2);
		return;
	}
	cairo_restore(cr);
}

void View::head(const Model &m)
{
	double x = Margin;
	if (m.page == Page::Game || m.page == Page::About || m.page == Page::Downloads || (m.page == Page::Files && m.busy != "add")) {
		x += button(x, 18, words("back"), Act::Back) + 24;
	} else {
		mark(x, 20, 48);
		x += 64;
	}
	const std::string title = m.page == Page::About ? words("about") : m.page == Page::Files ? words("add")
				  : m.page == Page::Downloads ? words("downloads") : m.page == Page::Game ? "" : m.name();
	text(x, 23, title, 30, Text, 0, true);
	if (m.page == Page::Downloads || m.page == Page::Ask)
		return;
	double right = W - Margin;
	if (m.page != Page::About && m.page != Page::Files) {
		const std::string label = words("about");
		right -= text_width(label, 20, true) + 48;
		button(right, 18, label, Act::About);
		right -= 16;
	}
	if (m.page != Page::Start && m.page != Page::Engine) { // the downloads are one press away from wherever one is
		std::string label = words("downloads");
		double width = 0;
		if (!m.downloads.empty() && m.downloads.front().state == Download::Active) {
			if (const int more = m.waiting())
				label += " (" + std::to_string(1 + more) + ")";
			width = text_width(label + "  100 %", 20, true) + 48; // it does not move as the number grows
			label += "  " + percent(m.downloads.front().done, m.downloads.front().total);
		}
		width = std::max(width, text_width(label, 20, true) + 48);
		right -= width;
		button(right, 18, label, Act::Downloads, 0, width);
	}
	if (m.page != Page::Library || (m.account.empty() && m.games.empty()))
		return; // signed out with nothing installed: both ways in are in the middle
	const bool in = !m.account.empty();
	const std::string again = !in ? words("signIn") : m.busy == "library" ? words("loading") : words("refresh");
	right -= text_width(again, 20, true) + 48 + 16;
	button(right, 18, again, in ? Act::Refresh : Act::SignIn, 0, 0, m.busy.empty());
	if (!m.pc) {
		const std::string add = words("add");
		right -= text_width(add, 20, true) + 48 + 16;
		button(right, 18, add, Act::AddApk, 0, 0, m.busy.empty());
	}
	if (in) { // in what is left beside the name
		const double room = right - 24 - (Margin + 64 + text_width(m.name(), 30, true) + 24);
		if (room > 60)
			text(right - 24, 31, m.account, 20, Dim, std::min(280.0, room), false, 2);
	}
}

//! The pages with one thing to do: the engine, the account
void View::middle(const Model &m)
{
	const double x = W / 2;
	double y = H / 2 - 190;
	mark(x - 60, y, 120);
	y += 156;
	const bool engine = m.page == Page::Engine;
	if (m.page == Page::Start) {
		if (const char *wait = m.loading())
			waiting(x, y, words(wait));
		return;
	}
	if (!m.error.empty())
		text(x, y + 160, words("error." + m.error), 22, Bad, W - 2 * Margin, false, 1, 2);
	if (engine && m.busy == "engine") {
		if (const char *wait = m.loading())
			waiting(x, y - 16, words(wait));
		else
			text(x, y, words("engineRun"), 26, Text, 0, true, 1);
		bar(x - 260, y + 56, 520, m.total ? double(m.done) / m.total : 0);
		text(x, y + 78, percent(m.done, m.total), 20, Dim, 0, false, 1);
		const std::string c = words("cancel");
		button(x - (text_width(c, 20, true) + 48) / 2, y + 124, c, Act::Cancel, 0, 0, !m.stopping);
	} else if (engine) {
		const std::string get = words("engineGet");
		button(x - (text_width(get, 20, true) + 48) / 2, y + 40, get, Act::GetEngine, 1);
	} else if (m.busy == "sign-in" && !m.url.empty()) {
		text(x, y, words("signInWait"), 26, Text, W - 2 * Margin, true, 1, 2);
		const std::string a = words("signInPage"), c = words("cancel");
		const double wa = text_width(a, 20, true) + 48, wc = text_width(c, 20, true) + 48, all = wa + 16 + wc;
		button(x - all / 2, y + 84, a, Act::Page);
		button(x - all / 2 + wa + 16, y + 84, c, Act::Cancel, 0, 0, !m.stopping);
	} else if (const char *wait = m.loading()) {
		waiting(x, y, words(wait));
	} else {
		const std::string in = words("signIn");
		button(x - (text_width(in, 20, true) + 48) / 2, y + 40, in, Act::SignIn, 1, 0, m.busy.empty());
	}
}

void View::library(const Model &m)
{
	const double gap = 24, top = Head + 16;
	const int across = std::max(2, int((W - 2 * Margin + gap) / (290 + gap)));
	const double w = (W - 2 * Margin - gap * (across - 1)) / across, ph = std::floor(w * 9 / 16), h = ph + 78;
	double y0 = top;
	if (!m.error.empty()) {
		text(Margin, y0 + 14, words("error." + m.error), 20, Bad, W - 2 * Margin - 260, false, 0, 2);
		const std::string again = words("retry");
		button(W - Margin - text_width(again, 20, true) - 48, y0, again, Act::Refresh, 0, 0, m.busy.empty());
		y0 += 76;
	}
	const char *wait = m.loading();
	if (m.games.empty() && m.account.empty() && !wait) {
		mark(W / 2 - 60, H / 2 - 190, 120);
		const std::string in = words("signIn"), add = words("add");
		const double wi = text_width(in, 20, true) + 48, wa = text_width(add, 20, true) + 48, all = m.pc ? wi : wi + 16 + wa;
		button(W / 2 - all / 2, H / 2 - 20, in, Act::SignIn, 1, 0, m.busy.empty());
		if (!m.pc)
			button(W / 2 - all / 2 + wi + 16, H / 2 - 20, add, Act::AddApk, 0, 0, m.busy.empty());
		return;
	}
	if (m.games.empty()) {
		if (wait) {
			waiting(W / 2, H / 2 - 50, words(wait));
			if (m.busy == "library" && m.total) // the first time, each game is asked for
				bar(W / 2 - 260, H / 2 + 34, 520, double(m.done) / m.total);
		} else if (m.says_what_is_listed()) {
			text(W / 2, H / 2 - 20, words("empty"), 24, Dim, W - 2 * Margin, false, 1);
		}
		return;
	}
	// the filters stay at the top while the games scroll under them
	double fx = Margin;
	const char *filters[] = {"filterAll", "filterInstalled", "filterNotInstalled"};
	for (int i = 0; i < 3; i++)
		fx += button(fx, y0, words(filters[i]), Act::Filter, int(m.filter) == i ? 1 : 0, 180, true, i) + 12;
	y0 += 76;
	const std::vector<int> shown = m.shown();
	if (shown.empty() && !wait && m.listed) // before Meta answers, only what is installed is known
		text(W / 2, H / 2 - 20, words("filterNone"), 24, Dim, W - 2 * Margin, false, 1);
	const int rows = (int(shown.size()) + across - 1) / across;
	scroll_max = std::max(0.0, y0 + rows * (h + gap) - gap + Margin - H);
	scroll = std::clamp(scroll, 0.0, scroll_max);
	cairo_save(cr);
	cairo_rectangle(cr, 0, y0 - 8, W, H - y0 + 8);
	cairo_clip(cr);
	for (int n = 0; n < int(shown.size()); n++) {
		const int i = shown[n];
		const auto &g = m.games[i];
		const double x = Margin + n % across * (w + gap), y = y0 + n / across * (h + gap) - std::round(scroll); // whole pixels: text and pictures do not shimmer
		if (y > H || y + h < y0)
			continue;
		const bool over = py >= y0 && px >= x && px < x + w && py >= y && py < y + h;
		box(x, y, w, h, 10, over ? Hover : Panel);
		picture(g, x, y, w, ph, 10);
		if (over) {
			rounded(cr, x + 1, y + 1, w - 2, h - 2, 10);
			color(cr, Accent);
			cairo_set_line_width(cr, 2);
			cairo_stroke(cr);
		}
		text(x + 14, y + ph + 10, g.name, 20, Text, w - 28, true);
		const bool now = m.busy_id == g.id && m.busy == "install";
		const std::string state = now ? words("installing") + "  " + percent(m.done, m.total)
				  : m.busy_id == g.id && m.busy == "play" ? words("running")
				  : m.waits(g.id) ? words("downloadWaiting")
				  : g.installed ? words("installed") : g.trial ? words("trial") : "";
		text(x + 14, y + ph + 40, state, 17, g.installed && !now ? Good : Dim, w - 28);
		const double from = std::max(y, y0 - 8);
		hits.push_back({x, from, w, y + h - from, Act::Open, i});
	}
	cairo_restore(cr);
	if (wait) { // over the games that are there already: a card in the middle of the view
		const double cw = std::max(420.0, text_width(words(wait), 30, true) + 160), ch = 120, cx = (W - cw) / 2, cy = (H - ch) / 2;
		box(cx, cy, cw, ch, 14, Deep);
		rounded(cr, cx + 1, cy + 1, cw - 2, ch - 2, 14);
		color(cr, Accent);
		cairo_set_line_width(cr, 2);
		cairo_stroke(cr);
		waiting(W / 2, cy + (m.total ? 16 : 28), words(wait));
		if (m.total)
			bar(cx + 40, cy + 92, cw - 80, double(m.done) / m.total);
		hits.push_back({cx, cy, cw, ch, Act::Nothing, 0}); // a press on it does not open the game behind
	}
}

void View::game(const Model &m)
{
	if (m.chosen < 0 || m.chosen >= int(m.games.size()))
		return;
	const Game &g = m.games[m.chosen];
	const double w = std::floor((W - 3 * Margin) * 0.56), h = std::floor(w * 9 / 16), y0 = Head + 24;
	picture(g, Margin, y0, w, h, 12);
	const double x = Margin * 2 + w, rw = W - Margin - x;
	double y = y0 + text(x, y0, g.name, 32, Text, rw, true, 0, 3) + 6;
	if (!g.publisher.empty())
		y += text(x, y, g.publisher, 20, Dim, rw) + 4;
	y += 22;
	auto size_text = [&](uint64_t bytes) {
		bool big;
		const std::string n = size_number(bytes, big);
		return words(big ? "gb" : "mb", n);
	};
	auto fact = [&](const char *key, const std::string &value) {
		if (value.empty())
			return;
		text(x, y, words(key), 20, Dim, rw * .55);
		text(x + rw, y, value, 20, Text, rw * .44, false, 2);
		y += 36;
	};
	fact("size", g.installed ? size_text(g.bytes) : g.size ? size_text(g.size) : "");
	fact("free", m.free ? size_text(m.free) : "");
	fact("version", g.installed ? g.version : "");
	if (const Tested *t = m.tested_of(g))
		tested(*t, Margin, y0 + h + 28, w);
	if (g.trial)
		fact("trial", std::to_string((g.trial + 59) / 60) + " min");
	y += 14;

	const bool mine = m.busy_id == g.id, idle = m.busy.empty();
	const char *wait = m.loading();
	if (wait) {
		waiting(x + rw / 2, y, words(wait));
		y += 82;
		if (mine && (m.busy == "install" || m.busy == "play")) {
			button(x, y, words(m.busy == "play" ? "quit" : "cancel"), Act::Cancel, 0, rw, !m.stopping);
			y += 66;
		}
	} else if (mine && m.busy == "install") {
		text(x, y, words("installing"), 20, Text, rw * .6, true);
		text(x + rw, y, percent(m.done, m.total), 20, Dim, 0, false, 2);
		bar(x, y + 36, rw, m.total ? double(m.done) / m.total : 0);
		button(x, y + 66, words("cancel"), Act::Cancel, 0, rw, !m.stopping);
		y += 132;
	} else if (mine && m.busy == "play") {
		text(x, y, words("running"), 20, Text, rw, true);
		button(x, y + 42, words("quit"), Act::Cancel, 0, rw, !m.stopping);
		y += 108;
	} else if (g.installed) {
		button(x, y, words("play"), Act::Play, 1, rw, idle);
		button(x, y + 66, words(m.sure ? "removeSure" : "remove"), Act::Remove, 2, rw, idle);
		y += 132;
	} else if (m.waits(g.id)) {
		text(x, y, words("downloadWaiting"), 20, Text, rw, true);
		button(x, y + 42, words("cancel"), Act::Leave, m.chosen, rw);
		y += 108;
	} else {
		button(x, y, words(g.partial ? "resume" : "install"), Act::Install, 1, rw, m.can_install(g));
		y += 66;
		if (g.partial) {
			button(x, y, words(m.sure ? "removeSure" : "remove"), Act::Remove, 2, rw, idle);
			y += 66;
		}
	}
	if (!g.error.empty())
		text(x, y + 6, words("error." + g.error), 20, Bad, rw, false, 0, 3);
}

void View::tested(const Tested &t, double x, double y, double width)
{
	text(x, y, words("tested"), 24, Text, width, true);
	auto number = [](double v) { return std::to_string(long(std::lround(v))); };
	const std::pair<const char *, std::string> facts[] = {
	    {"testedSessions", number(t.sessions)},
	    {"testedFps", t.fps < 0 ? "" : number(t.fps)},
	    {"testedLow", t.low < 0 ? "" : number(t.low)},
	    {"testedCrashes", t.crashes < 0 ? "" : number(t.crashes) + " %"},
	};
	const double column = std::min(width, 440.0); // one column: the longest labels, in any language, have their room
	double fy = y + 40;
	for (auto &[key, value] : facts) {
		if (value.empty())
			continue;
		text(x, fy, words(key), 20, Dim, column - 90);
		text(x + column, fy, value, 20, Text, 80, false, 2);
		fy += 34;
	}
}

//! The question of the first start: two buttons alike, neither of them the page's main one
void View::ask(const Model &m)
{
	const double x = W / 2, width = std::min(W - 2 * Margin, 860.0);
	double y = Head + 40;
	y += text(x, y, words("askTitle"), 32, Text, width, true, 1, 3) + 36;
	y += text(x, y, words("askSent"), 22, Text, width, false, 1, 5) + 24;
	y += text(x, y, words("askPrivacy"), 22, Text, width, false, 1, 4) + 48;
	if (const char *wait = m.loading()) {
		waiting(x, y, words(wait));
		return;
	}
	const std::string yes = words("askYes"), no = words("askNo");
	const double both = std::max({280.0, text_width(yes, 20, true) + 48, text_width(no, 20, true) + 48});
	button(x - both - 12, y, yes, Act::Answer, 0, both, m.busy.empty(), 1);
	button(x + 12, y, no, Act::Answer, 0, both, m.busy.empty(), 0);
}

void View::reports(const Model &m, double y)
{
	const bool idle = m.busy.empty();
	if (const char *wait = m.busy == "reports" ? m.loading() : nullptr) {
		waiting(W / 2, y, words(wait));
		return;
	}
	const bool on = m.reports == "yes";
	const std::string label = words("reportsTitle"), yes = words("reportsOn"), no = words("reportsOff");
	const double each = std::max({100.0, text_width(yes, 20, true) + 48, text_width(no, 20, true) + 48}), label_width = text_width(label, 20, false) + 24;
	double x = (W - label_width - 2 * each - 12) / 2;
	text(x, y + 13, label, 20, Text);
	x += label_width;
	x += button(x, y, yes, Act::Reports, on ? 1 : 0, each, idle, 1) + 12;
	button(x, y, no, Act::Reports, on ? 0 : 1, each, idle, 0);
	if (m.report_id.empty())
		return;
	y += 72;
	y += text(W / 2, y, words("reportsId") + "  " + grouped(m.report_id), 20, Text, W - 2 * Margin, false, 1) + 12;
	text(W / 2, y, words("reportsRemoval", "\ngithub.com/nicolas-riera/Quest1-SteamOS"), 20, Text, W - 4 * Margin, false, 1, 4); // the address on a line of its own
}

//! The APKs and ZIPs that are on the headset, newest first: one press installs
void View::files(const Model &m)
{
	const double x = Margin, w = W - 2 * Margin;
	double y0 = Head + 16;
	if (m.busy == "add") {
		const double cx = W / 2;
		text(cx, H / 2 - 90, m.adding, 24, Text, w, true, 1, 2);
		if (const char *wait = m.loading()) {
			waiting(cx, H / 2 - 40, words(wait));
		} else {
			text(cx, H / 2 - 20, words("installing") + "  " + percent(m.done, m.total), 20, Dim, 0, false, 1);
			bar(cx - 260, H / 2 + 20, 520, m.total ? double(m.done) / m.total : 0);
		}
		const std::string c = words("cancel");
		button(cx - (text_width(c, 20, true) + 48) / 2, H / 2 + 60, c, Act::Cancel, 0, 0, !m.stopping);
		return;
	}
	if (!m.error.empty())
		y0 += text(x, y0 + 6, words("error." + m.error), 20, Bad, w, false, 0, 3) + 24;
	// where to put a file, said with the list and without it (encore-setup.py also looks elsewhere in the home folder)
	const char *home = std::getenv("HOME");
	const std::string folder = words("apkFolder", std::string(home && *home ? home : "/home/steamos") + "/Downloads");
	if (m.files.empty()) {
		if (const char *wait = m.loading()) {
			waiting(W / 2, H / 2 - 32, words(wait));
		} else {
			double y = H / 2 - 40;
			y += text(W / 2, y, words("noFiles"), 24, Dim, w, false, 1, 2) + 20;
			y += text(W / 2, y, folder, 20, Text, w, false, 1, 3) + 8;
			text(W / 2, y, words("apkUsb"), 20, Dim, w, false, 1, 2);
		}
		return;
	}
	y0 += text(x, y0, folder, 20, Text, w, false, 0, 3) + 4;
	y0 += text(x, y0, words("apkUsb"), 20, Dim, w, false, 0, 2) + 16;
	const double h = 64, gap = 10;
	scroll_max = std::max(0.0, y0 + m.files.size() * (h + gap) - gap + Margin - H);
	scroll = std::clamp(scroll, 0.0, scroll_max);
	cairo_save(cr);
	cairo_rectangle(cr, 0, y0 - 2, W, H - y0 + 2);
	cairo_clip(cr);
	for (int i = 0; i < int(m.files.size()); i++) {
		const auto &f = m.files[i];
		const double y = y0 + i * (h + gap) - std::round(scroll);
		if (y > H || y + h < y0)
			continue;
		const bool over = py >= y0 && px >= x && px < x + w && py >= y && py < y + h;
		box(x, y, w, h, 10, over ? Hover : Panel);
		bool big;
		const std::string n = size_number(f.bytes, big), size = words(big ? "gb" : "mb", n);
		text(x + 20, y + 18, f.name, 20, Text, w - 220, true);
		text(x + w - 20, y + 18, size, 20, Dim, 0, false, 2);
		const double from = std::max(y, y0);
		if (y + h > from)
			hits.push_back({x, from, w, y + h - from, Act::Pick, i});
	}
	cairo_restore(cr);
}

//! What was downloaded since the window opened, the one under way first
void View::downloads(const Model &m)
{
	const double x = Margin, w = W - 2 * Margin, y0 = Head + 16, h = 96, gap = 10;
	if (m.downloads.empty()) {
		text(W / 2, H / 2 - 20, words("downloadsNone"), 24, Dim, w, false, 1, 2);
		return;
	}
	scroll_max = std::max(0.0, y0 + m.downloads.size() * (h + gap) - gap + Margin - H);
	scroll = std::clamp(scroll, 0.0, scroll_max);
	cairo_save(cr);
	cairo_rectangle(cr, 0, y0 - 2, W, H - y0 + 2);
	cairo_clip(cr);
	for (int i = 0; i < int(m.downloads.size()); i++) {
		const auto &d = m.downloads[i];
		const double y = y0 + i * (h + gap) - std::round(scroll);
		if (y > H || y + h < y0)
			continue;
		const bool active = d.state == Download::Active, queued = d.state == Download::Waiting;
		bool there = false; // a game of the library has its page to go to
		for (auto &g : m.games)
			there |= g.id == d.id;
		const bool over = there && py >= y0 && px >= x && px < x + w && py >= y && py < y + h;
		box(x, y, w, h, 10, over ? Hover : Panel);
		const double from = std::max(y, y0);
		if (there && y + h > from)
			hits.push_back({x, from, w, y + h - from, Act::OpenDownload, i});
		const std::string c = words("cancel");
		const double wc = std::max(180.0, text_width(c, 20, true) + 48), inner = w - 40 - (active || queued ? wc + 20 : 160);
		text(x + 20, y + 16, d.name, 22, Text, inner, true);
		if (active) {
			const std::string state = words("installing") + "  " + percent(d.done, d.total);
			text(x + 20, y + 50, state, 18, Text, inner);
			bar(x + 20, y + 78, inner, d.total ? double(d.done) / d.total : 0);
			if (y >= y0) // not through the title bar's edge
				button(x + w - 20 - wc, y + 22, c, Act::Cancel, 0, wc, !m.stopping);
			continue;
		}
		const std::string state = d.state == Download::Done ? words("installed")
				  : queued ? words("downloadWaiting")
				  : d.state == Download::Stopped ? words("downloadStopped") : words("error." + d.error);
		if (queued && y >= y0)
			for (int g = 0; g < int(m.games.size()); g++)
				if (m.games[g].id == d.id)
					button(x + w - 20 - wc, y + 22, c, Act::Leave, g, wc);
		text(x + 20, y + 52, state, 18, d.state == Download::Done ? Good : d.state == Download::Failed ? Bad : Dim, w - 40);
		if (d.bytes) {
			bool big;
			const std::string n = size_number(d.bytes, big);
			text(x + w - 20, y + 18, words(big ? "gb" : "mb", n), 20, Dim, 0, false, 2);
		}
	}
	cairo_restore(cr);
}

void View::about(const Model &m)
{
	double y = m.reports.empty() ? H / 2 - 230 : Head + 16; // the reports' switch needs the room
	mark(W / 2 - 60, y, 120);
	text(W / 2, y + 140, m.name(), 34, Text, 0, true, 1);
	y += 206;
	for (const char *key : {"aboutVenture", "aboutSource", "aboutUnofficial"})
		y += text(W / 2, y, words(key), 20, Text, W - 6 * Margin, false, 1, 2) + 14;
	y += 20;
	if (!m.account.empty()) {
		text(W / 2, y, m.account, 20, Dim, 0, false, 1);
		if (const char *wait = m.busy == "sign-out" ? m.loading() : nullptr) {
			waiting(W / 2, y + 32, words(wait));
		} else {
			const std::string out = words("signOut");
			button(W / 2 - (text_width(out, 20, true) + 48) / 2, y + 40, out, Act::SignOut, 0, 0, m.busy.empty());
		}
		y += 120;
	}
	if (!m.reports.empty())
		reports(m, y);
}

void View::draw(cairo_t *c, double w, double h, const Model &m)
{
	cr = c, W = w, H = h;
	hits.clear();
	spins.clear();
	scroll_max = 0;
	color(cr, Bg);
	cairo_paint(cr);
	switch (m.page) {
	case Page::Library: library(m); break;
	case Page::Game: game(m); break;
	case Page::About: about(m); break;
	case Page::Files: files(m); break;
	case Page::Downloads: downloads(m); break;
	case Page::Ask: ask(m); break;
	default: middle(m);
	}
	// over the library's top row, which scrolls under it
	color(cr, Deep);
	cairo_rectangle(cr, 0, 0, W, Head);
	cairo_fill(cr);
	head(m);
}

void View::art(cairo_t *c, double w, double h, const Game *g, cairo_surface_t *s, bool titled)
{
	cr = c, W = w, H = h;
	color(cr, Deep);
	cairo_paint(cr);
	if (!g) {
		const double size = std::min(w, h) * .5;
		mark((w - size) / 2, (h - size) / 2 - (h > w ? h * .06 : 0), size);
		if (h > w)
			text(w / 2, h * .72, name, w / (name.size() > 8 ? 12 : 9), Text, w - 60, true, 1);
		return;
	}
	if (!s) {
		cover = nullptr;
		picture(*g, 0, 0, w, h, 0);
		return;
	}
	placed(s, 0, 0, w, h);
	if (!titled && h > w)
		text(w / 2, h * .74, g->name, w / 13, Text, w - 60, true, 1, 3);
}
