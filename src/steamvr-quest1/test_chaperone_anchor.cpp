// Where the head is put while the saved room is not recognized (chaperone_anchor.h), without SteamVR or a headset.
#include "chaperone_anchor.h"
#include "chaperone_show.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

using namespace chaperone;

static void Ry(double a, const double v[3], double o[3])
{
	o[0] = cos(a) * v[0] + sin(a) * v[2], o[1] = v[1], o[2] = -sin(a) * v[0] + cos(a) * v[2];
}
static void ToStanding(const Standing &s, const double raw[3], double o[3])
{
	const double v[3] = {raw[0] + s.t[0], raw[1] + s.t[1], raw[2] + s.t[2]};
	Ry(-s.yaw, v, o);
}
static bool Near(double a, double b, double e = 1e-6) { return fabs(a - b) < e; }

int main()
{
	// the transform and one pose SteamVR gave with it, 2026-12-19: the headset on a table, shown 2.45 m high
	Standing room;
	room.t[0] = 0.689881265, room.t[1] = 1.03885341, room.t[2] = -0.753998697, room.yaw = -2.52316856;
	{
		const double raw[3] = {0.04, 1.41, -0.33};
		double o[3];
		ToStanding(room, raw, o);
		CHECK("the transform is read the way SteamVR applies it", Near(o[0], -1.22, 0.01) && Near(o[1], 2.45, 0.01) &&
		                                                              Near(o[2], 0.46, 0.01));
	}
	const double heads[][3] = {{0, 0, 0}, {-0.04, 0.03, 0.07}, {2, -1.04, -3}};
	const double looks[][2] = {{0, -1}, {1, 0}, {0.3, 0.8}, {-2, -0.1}};
	const Standing rooms[2] = {Standing{}, room};
	for (const Standing &s : rooms)
		for (const auto &h : heads)
			for (const auto &l : looks) {
				const Anchor a = PutInRoom(h, l[0], l[1], 1.65, s);
				double raw[3], o[3], d[3];
				Ry(a.yaw, h, raw);
				for (int i = 0; i < 3; i++)
					raw[i] += a.t[i];
				ToStanding(s, raw, o);
				CHECK("the head in the room: at its centre, 1.65 m high", Near(o[0], 0) && Near(o[1], 1.65) && Near(o[2], 0));
				const double f[3] = {l[0], 0, l[1]};
				Ry(a.yaw, f, raw);
				Ry(-s.yaw, raw, d);
				CHECK("looking at the room's front", Near(d[0], 0) && d[2] < 0);
			}
	// the tracking loses its map and starts another one: the room stays
	{
		const auto raw = [](const Anchor &a, const double p[3], double o[3]) {
			Ry(a.yaw, p, o);
			for (int i = 0; i < 3; i++)
				o[i] += a.t[i];
		};
		FrameWatch w;
		Anchor a = PutInRoom(heads[2], 0.3, 0.8, 1.13, room);
		double now = 100, p[3] = {2, -1.04, -3}, h = atan2(-0.3, -0.8), before[3], after[3];
		bool any = false;
		for (int i = 0; i < 720; i++, now += 1.0 / 72) { // a quick walk and turns in one frame
			p[0] = 2 + 0.6 * sin(i / 72.0 * 3), h += 5.0 / 72;
			any = any || w.NewFrame(p, remainder(h, 2 * M_PI), true, now);
		}
		CHECK("moving is not another frame", !any);
		// nodding across the horizon with the head tilted 20 degrees sideways
		FrameWatch nod;
		bool seen = false;
		for (int i = 0; i < 720; i++) {
			const double yaw = 0.7, pitch = 0.5 * sin(i / 72.0 * 4), roll = 0.35;
			// q = Ry(yaw) * Rx(pitch) * Rz(roll)
			const double cy = cos(yaw / 2), sy = sin(yaw / 2), cp = cos(pitch / 2), sp = sin(pitch / 2), cr = cos(roll / 2),
			             sr = sin(roll / 2);
			const double qw = cy * cp * cr + sy * sp * sr, qy = sy * cp * cr - cy * sp * sr;
			seen = seen || nod.NewFrame(heads[0], Heading(qw, qy), true, i / 72.0);
		}
		CHECK("nor is nodding with the head tilted", !seen);
		raw(a, p, before);
		const double rawHeading = h + a.yaw;
		for (int i = 0; i < 144; i++, now += 1.0 / 72) // 2 s lost, the position left to run away
			any = any || w.NewFrame(heads[0], remainder(h, 2 * M_PI), false, now);
		CHECK("nothing is decided while it is lost", !any);
		const double there[3] = {p[0] + 0.1, p[1], p[2]};
		FrameWatch same = w;
		CHECK("back in the same frame, 10 cm further: left as it is", !same.NewFrame(there, remainder(h, 2 * M_PI), true, now));
		const double fresh[3] = {0.02, 0.01, 0}, h2 = h + 1.2;
		CHECK("back in another one: seen", w.NewFrame(fresh, remainder(h2, 2 * M_PI), true, now));
		a = CarryOver(before, rawHeading, fresh, h2);
		raw(a, fresh, after);
		CHECK("the head stays where it was", Near(after[0], before[0]) && Near(after[1], before[1]) && Near(after[2], before[2]));
		CHECK("and looks the same way", Near(remainder(h2 + a.yaw - rawHeading, 2 * M_PI), 0));
		CHECK("and that is all", !w.NewFrame(fresh, remainder(h2, 2 * M_PI), true, now + 1.0 / 72));
	}
	// 2026-12-21, worn: the tracking lost, the user walked, the engine relocalized in the saved map within a second. The jump
	// was carried over; q1trackd's anchors confirmed the room 3 s later (1/1, 4 mm 0.6 degrees), the map state stayed "bad"
	// for 25 s (the engine's validation). The anchors end the carry; nothing else that is not the saved frame does.
	{
		CHECK("carry: lost, q1trackd carrying (no anchor), map not tracking: holds", !CarryEnds(false, RoomConfirmed(2, 0, 0, 0)));
		CHECK("carry: relocalized, the anchors confirm the room: ends", CarryEnds(false, RoomConfirmed(1, 1, 0.004f, 0.6f)));
		CHECK("carry: anchors located but 30 cm off the correction: holds", !CarryEnds(false, RoomConfirmed(1, 1, 0.30f, 0.6f)));
		CHECK("carry: the saved map tracks: ends", CarryEnds(true, false));
	}
	// putting it on, the head still 35 cm low and coming up in 3 s: at eye height afterwards, and the same the next times
	{
		double frameY = 0, worst = 0;
		for (int n = 0; n < 10; n++) {
			const double low[3] = {0, -0.35 + 0.1 * n, 0}; // Meta's frame may be another one each time
			frameY = PutInRoom(low, 0, -1, 1.13, room).t[1];
			Settle st;
			st.Start();
			double y = low[1];
			for (int i = 0; i < 20 * 72; i++) {
				y = low[1] + 0.35 * fmin(1, i / (3.0 * 72));
				frameY += st.Update(y + frameY, 1.13, room, 1.0 / 72);
			}
			worst = fmax(worst, fabs(y + frameY + room.t[1] - 1.13));
		}
		CHECK("put on bent over it: 1.13 m high once up, ten times in a row", worst < 0.02);
		Settle st;
		st.Start();
		for (int i = 0; i < 8 * 72; i++)
			st.Update(0, 1.13, room, 1.0 / 72);
		CHECK("then the height stays: standing up is seen", st.Update(0.5, 1.13, room, 1.0 / 72) == 0);
	}
	// the eye height: a user who sits, in the frame of 2026-12-19 (raw 0.09 m, the floor 1.04 m under the raw origin)
	{
		EyeHeight e;
		for (int i = 0; i < 9 * 72; i++)
			e.Update(0.09, 1.0 / 72, true);
		CHECK("eye height: not before 10 s worn", e.AboveFloor(room) == 0);
		for (int i = 0; i < 60 * 72; i++)
			e.Update(0.09 + (i % 2 ? 0.05 : -0.05), 1.0 / 72, true);
		CHECK("eye height: sitting, 1.13 m", Near(e.AboveFloor(room), 1.129, 0.005));
		for (int i = 0; i < 120 * 72; i++)
			e.Update(0.61, 1.0 / 72, true);
		CHECK("eye height: then standing, 1.65 m", Near(e.AboveFloor(room), 1.65, 0.02));
		for (int i = 0; i < 120 * 72; i++)
			e.Update(1.65, 1.0 / 72, true);
		CHECK("eye height: 2.69 m is a wrong frame, not learnt", e.AboveFloor(room) == 0);
		e.Reset();
		for (int i = 0; i < 60 * 72; i++)
			e.Update(-0.27, 1.0 / 72, false);
		CHECK("eye height: a headset on the table, the panels still on, teaches nothing", e.AboveFloor(room) == 0);
		e.Update(0.09, 3600, true);
		CHECK("eye height: one pose after a gap is not a minute worn", e.AboveFloor(room) == 0);
	}
	return failed;
}
