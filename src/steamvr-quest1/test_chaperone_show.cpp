// When the play area's bounds are hidden (chaperone_show.h), without SteamVR or a headset.
#include "chaperone_show.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

int main()
{
	using namespace chaperone;

	{ // the worn session of 2026-12-16: 40 s of "bad" with the anchors 0 mm from the correction in use
		Show s;
		bool shown = true;
		for (double t = 100; t < 140; t += 1)
			shown = shown && s.Update("bad", RoomConfirmed(1, 2, 0, 0.1f), t);
		CHECK("bad, the anchors hold the room: never hidden", shown);
	}
	{ // no anchor: as before, hidden after 4 s and shown at once when the map tracks again
		Show s;
		CHECK("bad without an anchor: still shown at first", s.Update("bad", false, 100) && s.Update("bad", false, 103));
		CHECK("bad without an anchor: hidden after 4 s", !s.Update("bad", false, 104));
		CHECK("an anchor again: shown", s.Update("bad", true, 105));
		CHECK("a short gap of the anchors does not hide them", s.Update("bad", false, 106) && s.Update("bad", true, 108) &&
		                                                          s.Update("bad", false, 109) && s.Update("bad", false, 112));
		CHECK("tracking: shown", s.Update("tracking", false, 120));
	}
	{ // the engine's frame is not the room's: the anchors do not count
		Show s;
		CHECK("lost: hidden at once", !s.Update("lost", true, 100));
		CHECK("relocalizing: hidden at once", !s.Update("relocalizing", true, 101));
		CHECK("unknown: hidden at once", !s.Update("unknown", true, 102));
		CHECK("no map state (q1anchord not running): shown", s.Update("", false, 103));
	}
	CHECK("carried through a frame jump: not confirmed", !RoomConfirmed(2, 0, 0, 0));
	CHECK("the saved map's frame, no anchor: not confirmed", !RoomConfirmed(3, 0, 0, 0));
	CHECK("anchors 10 cm away: not confirmed", !RoomConfirmed(1, 2, 0.10f, 0));
	CHECK("anchors 5 degrees away: not confirmed", !RoomConfirmed(1, 2, 0, 5));
	CHECK("an error that is not a number: not confirmed", !RoomConfirmed(1, 2, NAN, 0));
	return failed ? 1 : 0;
}
