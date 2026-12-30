// test_app_frames.cpp: the window that is looked at and its pictures' times (app_frames.h), and the windows that wait (nameless.h)
#undef NDEBUG
#include "app_frames.h"
#include "nameless.h"

#include <cassert>
#include <cstdio>

int main()
{
	char path[] = "/tmp/test_app_frames_XXXXXX";
	close(mkstemp(path));
	const uint64_t ms = 1000000;

	AppFramesReader r;
	assert(r.Now(path).overlay.empty() && r.Frames().empty()); // an empty file: nobody writes yet

	AppFramesWriter w;
	assert(w.Open(path));
	assert(r.Now(path).overlay.empty());
	w.Frame(5 * ms); // nothing is looked at
	w.Look("quest1.app.0", 42, 1280, 720);
	auto a = r.Now(path);
	assert(a.overlay == "quest1.app.0" && a.pid == 42 && a.w == 1280 && a.h == 720 && r.Frames().empty());
	w.Frame(1000 * ms), w.Frame(1001 * ms), w.Frame(1040 * ms), w.Frame(1060 * ms); // the second is a piece of the first
	auto f = r.Frames();
	assert(f.size() == 2 && f[0] == 40 * ms && f[1] == 20 * ms);
	assert(r.Frames().empty());
	w.Frame(1090 * ms);
	f = r.Frames();
	assert(f.size() == 1 && f[0] == 30 * ms); // from the last one of before

	w.Look("quest1.app.0", 42, 1280, 720); // the same: goes on
	assert(r.Now(path).change == a.change);
	for (int i = 1; i <= 1000; i++) // more than the page holds
		w.Frame((1090 + 10 * i) * ms);
	f = r.Frames();
	assert(f.size() > 100 && f.size() < AppFramesPage::kRing);
	for (uint64_t x : f)
		assert(x == 10 * ms);

	w.Look("quest1.app.1", 43, 1280, 720); // another window: its pictures from the first on, whatever their clock
	a = r.Now(path);
	assert(a.overlay == "quest1.app.1" && r.Frames().empty());
	w.Frame(10 * ms), w.Frame(24 * ms);
	f = r.Frames();
	assert(f.size() == 1 && f[0] == 14 * ms);
	w.Look("", 0, 0, 0);
	assert(r.Now(path).overlay.empty() && r.Frames().empty());

	AppFramesWriter again; // q1apps started again
	assert(again.Open(path) && r.Now(path).overlay.empty());
	again.Look("quest1.app.0", 7, 1280, 720);
	assert(r.Now(path).pid == 7);
	unlink(path);

	{ // the overlay's picture for a window
		const std::string hud = std::string(path) + "-hud";
		AppHudReader in;
		assert(!in.Look(4, hud));
		const uint32_t row[3] = {1, 2, 3}, two[2][4] = {{1, 2, 3, 99}, {4, 5, 6, 99}};
		{
			AppHudWriter out;
			assert(out.Put(nullptr, 0, 0, 0, 0, 0, 0, hud)); // none was shown: no file for it
			assert(access(hud.c_str(), F_OK) && !out.Put(nullptr, 0, 1281, 720, 0, 0, 4, hud));
			assert(out.Put((const uint8_t *)two, 16, 3, 2, 10, 20, 4, hud));
			assert(in.Look(4, hud) && in.w == 3 && in.h == 2 && in.x == 10 && in.y == 20 && in.px[3] == 4 && in.px[5] == 6);
			assert(!in.Look(4, hud));                     // the same
			assert(in.Look(6, hud) && !in.w && !in.Look(6, hud)); // another window is looked at: not its
			assert(in.Look(4, hud) && in.w == 3);
			assert(out.Put((const uint8_t *)row, 12, 3, 1, 0, 0, 4, hud) && in.Look(4, hud) && in.h == 1);
		}
		assert(in.Look(4, hud) && !in.w); // q1-perfhud ended
		unlink(hud.c_str());
	}

	Nameless<int> n;
	assert(!n.Waits(1, true, 0) && !n.Any());                  // an application's window
	assert(n.Waits(2, false, 10) && n.Any() && n.Waits(2, false, 12)); // Proton's: gone after 2 s
	n.Gone(2);
	assert(!n.Any());
	assert(n.Waits(3, false, 20) && !n.Waits(3, true, 20.2) && !n.Any()); // its name came
	assert(n.Waits(4, false, 30) && !n.Waits(4, false, 33.1) && !n.Any()); // it stays
	n.Next(5, 40), n.Next(5, 41);
	assert(n.Any() && n.since[5] == 40 && !n.Waits(5, true, 40.1) && !n.Any());

	assert(NothingToShow(1, 1, true));                                    // Wine's
	assert(!NothingToShow(1, 1, false) && !NothingToShow(200, 30, true)); // a main window, made to fill the screen; a menu

	struct Win {
		int group, w, h;
		bool override_redirect;
	};
	{ // a menu opened in Proton's window without a name, which goes before it had a panel: the menu leads what is left
		std::map<int, Win> wins = {{1, {1, 1280, 720, false}}, {2, {1, 200, 300, true}}, {3, {1, 90, 40, true}}, {4, {4, 640, 480, false}}};
		Lead(wins, 2);
		assert(wins[2].group == 1 && wins[3].group == 1); // it is there still
		wins.erase(1);
		Lead(wins, 2);
		assert(wins[2].group == 2 && wins[3].group == 2 && wins[4].group == 4);
	}
	{ // in the group of Wine's window that never shows anything
		std::map<int, Win> wins = {{1, {1, 1, 1, true}}, {2, {1, 400, 200, true}}};
		Lead(wins, 1);
		assert(wins[1].group == 1 && wins[2].group == 1);
		Lead(wins, 2);
		assert(wins[1].group == 1 && wins[2].group == 2);
	}
	puts("app_frames: the window looked at, its pictures, and who waits");
	return 0;
}
