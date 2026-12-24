// view.h: Encore's pages, drawn with cairo and pango (what GTK draws with, already on the headset). One picture of the model
// each time something changed, and the list of what can be pressed on it. No toolkit: the whole program is a few MB.
#pragma once
#include <cairo.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "model.h"

enum class Act { Nothing, GetEngine, SignIn, Page, SignOut, Refresh, Open, Install, Play, Remove, Cancel, Back, About, Close };

struct Hit {
	double x, y, w, h;
	Act act;
	int arg;
	bool has(double px, double py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

//! The words of the headset's language (src/q1lang), "encore." taken off the keys; English for what is missing.
struct Words {
	std::map<std::string, std::string> words, english;
	void load(const std::string &file, std::map<std::string, std::string> &into);
	std::string operator()(const std::string &key, const std::string &arg = "") const;
};

struct View {
	Words words;
	double px = -1, py = -1, scroll = 0; // the pointer; the library's scroll
	bool pressed = false;
	std::function<cairo_surface_t *(const std::string &url)> cover; // its picture, or null while it is not there
	std::vector<Hit> hits;

	void draw(cairo_t *cr, double w, double h, const Model &m);
	//! What is under the pointer.
	Hit at(double x, double y) const;
	double scroll_max = 0;
	//! A picture for Steam's library, w x h: the game's cover, or its name; Encore's own without a game.
	void art(cairo_t *cr, double w, double h, const Game *g);

private:
	cairo_t *cr = nullptr;
	double W = 0, H = 0;

	double text(double x, double y, const std::string &s, double size, unsigned color, double width = 0, bool bold = false,
		    int align = 0, int lines = 1);
	double text_width(const std::string &s, double size, bool bold = false);
	void box(double x, double y, double w, double h, double r, unsigned color);
	//! Its width. kind 0: plain, 1: the page's main one, 2: careful
	double button(double x, double y, const std::string &label, Act act, int kind = 0, double width = 0, bool on = true, int arg = 0);
	void bar(double x, double y, double w, double part);
	void mark(double x, double y, double size);
	void picture(const Game &g, double x, double y, double w, double h, double r);
	void head(const Model &m);
	void middle(const Model &m);
	void library(const Model &m);
	void game(const Model &m);
	void about(const Model &m);
};
