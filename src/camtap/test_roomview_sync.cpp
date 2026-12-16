// How the two room view states follow each other (roomview_sync.h), without SteamVR: a small vrcompositor that obeys the
// orders and sends the button to one state or the other by what is on screen, as 2.19.3 does.
#include "roomview_sync.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

struct Vr
{
	roomview::State s;
	roomview::Sync sync;
	double now = 100;
	int orders = 0;
	bool deaf = false; //!< the orders are lost

	void Run(double seconds)
	{
		for (double end = now + seconds; now < end; now += 0.05) {
			roomview::Order o = sync.Update(s, now);
			if (o.what == roomview::Order::None)
				continue;
			orders++;
			if (deaf)
				continue;
			if (o.what == roomview::Order::SetScene || s.shown) // "set_camera_roomview_enabled" too, with an app shown
				s.scene = o.on;
			else
				s.grid = o.on;
		}
	}
	void Button() { (s.shown ? s.scene : s.grid) ^= 1; }
	void Start() { s.app = true, s.shown = false, s.scene = false; }
	void End() { s.app = s.shown = s.scene = false; }
	bool Visible() const { return s.shown ? s.scene : s.grid; }
};

int main()
{
	{ // worn on 2026-12-16: on in the grid, then the stream, then the PC's game freezes
		Vr v;
		v.s.grid = true;
		v.Run(5);
		v.Start();
		v.Run(3);
		CHECK("the app starts: the grid keeps its room view", v.Visible() && v.orders == 0);
		v.s.shown = true;
		v.Run(60);
		CHECK("the app shows: no room view, nothing sent", !v.Visible() && v.orders == 0);
		v.s.shown = false;
		v.Run(0.1);
		CHECK("a freeze: the room view does not come back", !v.Visible());
		v.Run(2);
		v.s.shown = true;
		v.Run(60);
		v.s.shown = false;
		v.Run(0.1);
		CHECK("the second freeze: nor then, and nothing to send", !v.Visible() && v.orders == 1);
		v.s.shown = true;
		v.Run(5);
		v.End();
		v.Run(1);
		CHECK("the app ended: the grid has its room view back", v.Visible());
	}
	{ // the first report of issue #9: toggled during a freeze, then undone by each later one
		Vr v;
		v.Start();
		v.s.shown = true;
		v.Run(5);
		v.s.shown = false;
		v.Run(1);
		v.Button();
		v.Run(1);
		CHECK("turned on during a freeze: on", v.Visible());
		v.s.shown = true;
		v.Run(1);
		CHECK("and still on once the app is back", v.Visible());
		v.s.shown = false;
		v.Run(1);
		CHECK("and through the next freeze", v.Visible());
		v.Button();
		v.Run(1);
		v.s.shown = true;
		v.Run(1);
		CHECK("turned off during a freeze: off once the app is back", !v.Visible());
		v.Button();
		v.Run(1);
		v.s.shown = false;
		v.Run(0.1);
		CHECK("turned on in the app: the grid shows it at the next freeze", v.Visible());
		v.End();
		v.Run(1);
		CHECK("the app ended: the grid's own state, off", !v.Visible());
	}
	{ // an app left for good (the PC's game quit, its grid shows): what is toggled there is the grid's
		Vr v;
		v.Start();
		v.s.shown = true;
		v.Run(5);
		v.s.shown = false;
		v.Run(60);
		v.Button();
		v.Run(5);
		v.s.shown = true;
		v.Run(5);
		CHECK("the next app starts without the room view", !v.Visible());
		v.End();
		v.Run(1);
		CHECK("and the grid keeps what was chosen in it", v.Visible());
	}
	{ // no app at all, and orders that get lost
		Vr v;
		v.Run(5);
		v.Button();
		v.Run(60);
		CHECK("the grid alone: the button is left alone", v.Visible() && v.orders == 0);
		v.deaf = true;
		v.Start();
		v.s.shown = true;
		v.Run(5);
		v.s.shown = false;
		v.Run(60);
		CHECK("orders that are never obeyed are given up", v.orders == roomview::kMaxTries);
	}
	return failed != 0;
}
