// The floor finder (floor_height.h) on rooms of boxes, ray cast into the depth grid's 64 x 48 directions with the noise,
// the gaps and the wrong matches of a stereo depth. The errors printed are the decided floor's against the room's.
#include "floor_height.h"

#include <stdio.h>
#include <string>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok_ = (cond); \
		printf("%s: %s\n", ok_ ? "ok" : "FAILED", what); \
		failed += !ok_; \
	} while (0)

struct Rng
{
	uint64_t s = 88172645463325252ull;
	double U()
	{
		s ^= s << 13, s ^= s >> 7, s ^= s << 17;
		return (s >> 11) * (1.0 / 9007199254740992.0);
	}
	double G() { return sqrt(-2 * log(U() + 1e-12)) * cos(6.2831853 * U()); }
};

struct Box
{
	double lo[3], hi[3];
};
// a box of w x d metres standing on the floor, its centre at (x, z), its top at `top`
static Box Block(double x, double z, double w, double d, double top, double bottom = 0)
{
	return {{x - w / 2, bottom, z - d / 2}, {x + w / 2, top, z + d / 2}};
}

struct World
{
	std::vector<Box> boxes;
	double noise = 0.012;  //!< range noise, as a share of the range per metre
	double measured = 0.5; //!< share of the cells with a depth
	double carried = 0;    //!< share of those without one now that had one before
	double wrong = 0.01;   //!< share of those at any distance
	double under = 0;      //!< share of those farther than what is there: under the floor
	double gloss = 0;      //!< share of the floor's cells that see what it mirrors
	double plain = 0;      //!< share of the floor's cells that stay without depth (a floor with no texture)
	double room = 2.5;     //!< walls this far each way; the floor is at y = 0, the ceiling at 2.6

	double Cast(const double o[3], const double d[3], bool *floor = nullptr) const
	{
		double best = 1e9;
		if (floor)
			*floor = false;
		if (d[1] < -1e-9)
			best = -o[1] / d[1], floor ? *floor = true : false;
		if (d[1] > 1e-9)
			best = (2.6 - o[1]) / d[1];
		for (int a = 0; a < 3; a += 2)
			if (fabs(d[a]) > 1e-9) {
				const double t = ((d[a] > 0 ? room : -room) - o[a]) / d[a];
				if (t > 0 && t < best)
					best = t, floor ? *floor = false : false;
			}
		for (const Box &b : boxes) {
			double t0 = 0, t1 = best;
			bool in = true;
			for (int a = 0; a < 3 && in; a++) {
				if (fabs(d[a]) < 1e-12) {
					in = o[a] >= b.lo[a] && o[a] <= b.hi[a];
					continue;
				}
				double ta = (b.lo[a] - o[a]) / d[a], tb = (b.hi[a] - o[a]) / d[a];
				if (ta > tb)
					std::swap(ta, tb);
				t0 = std::max(t0, ta), t1 = std::min(t1, tb);
				in = t0 <= t1;
			}
			if (in && t0 > 0 && t0 < best)
				best = t0, floor ? *floor = false : false;
		}
		return best;
	}
};

struct Grid
{
	static constexpr int C = 64, R = 48;
	double dirs[C * R][3];
	float depth[C * R];
	bool fresh[C * R], known[C * R];
	Grid()
	{
		for (int r = 0; r < R; r++)
			for (int c = 0; c < C; c++) {
				const double az = (-70 + 140 * (c + 0.5) / C) * M_PI / 180, el = (60 - 145 * (r + 0.5) / R) * M_PI / 180;
				double *d = dirs[r * C + c];
				d[0] = sin(az) * cos(el), d[1] = sin(el), d[2] = -cos(az) * cos(el);
			}
	}
	int Cols() const { return C; }
	int Rows() const { return R; }
	const double *Direction(int i) const { return dirs[i]; }
	float Depth(int i) const { return depth[i]; }
	bool Fresh(int i) const { return fresh[i]; }
	bool Known(int i) const { return known[i]; }
};

// yaw: degrees to the left of -z; pitch: degrees, down negative
struct Look
{
	double yaw, pitch;
};

struct User
{
	const World &w;
	floorheight::Finder &finder;
	Rng rng;
	Grid g;
	floorheight::Result found;
	int decisions = 0, updates = 0;
	floorheight::Result guess; //!< the first one before a decision, and how many
	int guesses = 0, guessedAt = 0;
	double offset = 0; //!< the tracking's origin above the floor: the finder sees the head without it

	User(const World &w, floorheight::Finder &f) : w(w), finder(f) {}
	//! `n` depth updates, the head at (x, eyes, z) swaying a little, looking around between two directions
	void Watch(double x, double eyes, double z, Look from, Look to, int n, double roll = 0)
	{
		for (int k = 0; k < n; k++, updates++) {
			// back and forth between the two, five times as fast in pitch: the area between them is seen
			const double a = fabs(fmod(updates * 0.045, 2.0) - 1), b = fabs(fmod(updates * 0.23, 2.0) - 1);
			const double yaw = (from.yaw + (to.yaw - from.yaw) * a) * M_PI / 180 + 0.02 * rng.G();
			const double pitch = (from.pitch + (to.pitch - from.pitch) * b) * M_PI / 180 + 0.02 * rng.G(), ro = roll * M_PI / 180;
			const double cy = cos(yaw), sy = sin(yaw), cp = cos(pitch), sp = sin(pitch), cr = cos(ro), sr = sin(ro);
			const double head[3] = {x + 0.03 * rng.G(), eyes + 0.01 * rng.G(), z + 0.03 * rng.G()};
			// Ry(yaw) Rx(pitch) Rz(roll)
			double pose[12] = {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp, head[0],
			                   cp * sr, cp * cr, -sp, head[1] - offset,
			                   -sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp, head[2]};
			double patch[13][17]; // wrong by the same amount over neighbouring cells, as a matcher is
			for (auto &row : patch)
				for (double &v : row)
					v = rng.G();
			for (int i = 0; i < Grid::C * Grid::R; i++) {
				const double *d = g.dirs[i];
				double wd[3];
				for (int r = 0; r < 3; r++)
					wd[r] = pose[r * 4] * d[0] + pose[r * 4 + 1] * d[1] + pose[r * 4 + 2] * d[2];
				bool floor = false;
				double t = w.Cast(head, wd, &floor);
				if (floor && rng.U() < w.gloss) { // the mirrored ray from the floor: its image lies under it
					double o2[3] = {head[0] + wd[0] * t, 1e-6, head[2] + wd[2] * t}, d2[3] = {wd[0], -wd[1], wd[2]};
					t += w.Cast(o2, d2);
				}
				const double err = w.noise * t * (0.7 * patch[i / Grid::C / 4][i % Grid::C / 4] + 0.7 * rng.G());
				double z2 = t * (1 + err);
				if (rng.U() < w.wrong)
					z2 = 0.35 + 3 * rng.U();
				else if (rng.U() < w.under)
					z2 = t * (1.15 + 0.7 * rng.U());
				g.depth[i] = (float)z2;
				g.fresh[i] = rng.U() < w.measured && z2 > 0.25 && !(floor && rng.U() < w.plain);
				g.known[i] = g.fresh[i] || (w.carried > 0 && z2 > 0.25 && rng.U() < w.carried);
			}
			floorheight::Result r = found;
			if (finder.Add(pose, g, r)) {
				if (r.guess) {
					CHECK("no guess once decided", !decisions);
					guess = r, guessedAt = guesses++ ? guessedAt : r.views;
				} else {
					found = r, decisions++;
				}
			}
		}
	}
	double ErrorCm() const { return (found.y + offset) * 100; }
	std::string Say() const
	{
		char s[160];
		if (!decisions)
			return "undecided";
		snprintf(s, sizeof(s), "floor %+.1f cm, head %.2f m, %.1f m2, after %d views%s", ErrorCm(), found.head, found.area, found.views,
		         found.refined ? " (corrected)" : "");
		return s;
	}
};

static void Right(const char *what, const User &u, double cm)
{
	printf("  %s: %s\n", what, u.Say().c_str());
	CHECK(what, u.decisions && fabs(u.ErrorCm()) < cm);
}
static void NotWrong(const char *what, const User &u, double cm)
{
	printf("  %s: %s\n", what, u.Say().c_str());
	CHECK(what, !u.decisions || fabs(u.ErrorCm()) < cm);
}
static void Waits(const char *what, const User &u)
{
	printf("  %s: %s\n", what, u.Say().c_str());
	CHECK(what, !u.decisions);
}

int main()
{
	{
		World w;
		floorheight::Finder f;
		User u(w, f);
		u.offset = 1.6; // the tracking's origin at head height, as at a fresh install
		u.Watch(0, 1.65, 0, {-60, -5}, {60, -55}, 80);
		Right("standing in an empty room", u, 4);
		CHECK("within seconds", u.found.views <= 40);
	}
	{ // seated close to a desk, 0.74 m high: only the desk and the wall behind it, the floor hardly at all
		World w;
		w.boxes = {Block(0, -0.65, 1.4, 0.7, 0.74, 0.70), Block(-0.65, -0.65, 0.05, 0.6, 0.70), Block(0.65, -0.65, 0.05, 0.6, 0.70)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.18, 0, {-25, -10}, {25, -55}, 200);
		NotWrong("seated at a desk, looking at it", u, 5);
		u.Watch(0, 1.18, 0, {60, -40}, {300, -60}, 200);
		u.Watch(0, 1.18, 0, {-180, -30}, {180, -65}, 200);
		Right("then looking down around the chair", u, 4);
	}
	{
		World w;
		w.boxes = {Block(0, -0.6, 1.6, 0.8, 0.75, 0.71), Block(-0.75, -0.6, 0.05, 0.7, 0.71), Block(0.75, -0.6, 0.05, 0.7, 0.71),
		           Block(0, -0.95, 1.5, 0.03, 0.71)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.65, 0, {-20, -35}, {20, -65}, 200);
		NotWrong("standing right at a desk, looking at it", u, 5);
		u.Watch(0, 1.65, 0, {-150, -20}, {150, -60}, 150);
		Right("then looking around", u, 4);
	}
	for (double plain : {1.0, 0.98}) { // a floor with no texture to match, never or hardly ever measured
		World w;
		w.plain = plain;
		w.boxes = {Block(0, -0.6, 1.6, 0.8, 0.75, 0.71)};
		floorheight::Finder f, f2, f3;
		User standing(w, f);
		standing.Watch(0, 1.65, 0, {-20, -35}, {20, -65}, 200);
		standing.Watch(0, 1.65, 0, {-180, -20}, {180, -60}, 300);
		Waits(plain == 1 ? "standing at a desk, the floor unseen" : "standing at a desk, the floor hardly seen", standing);
		User seated(w, f2);
		seated.Watch(0, 1.18, 0, {-180, -10}, {180, -65}, 500);
		Waits(plain == 1 ? "seated at a desk, the floor unseen" : "seated at a desk, the floor hardly seen", seated);
		w.boxes = {Block(0, -1.35, 2.0, 1.6, 0.50)};
		User bed(w, f3);
		bed.Watch(0, 1.65, 0, {-180, -20}, {180, -60}, 500);
		Waits(plain == 1 ? "standing by a bed, the floor unseen" : "standing by a bed, the floor hardly seen", bed);
	}
	{
		World w;
		w.boxes = {Block(0, -1.35, 2.0, 1.6, 0.50)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.65, 0, {-25, -30}, {25, -55}, 200);
		NotWrong("standing at a bed, looking at it", u, 5);
		u.Watch(0, 1.65, 0, {90, -30}, {270, -60}, 150);
		Right("then turning round", u, 4);
	}
	{ // sitting on a sofa: its seat all around, a coffee table in front
		World w;
		w.boxes = {Block(0, 0.05, 2.0, 0.8, 0.45), Block(0, 0.55, 2.0, 0.25, 0.9), Block(0, -0.9, 1.0, 0.55, 0.42, 0.37)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.15, 0, {-60, -15}, {60, -60}, 250);
		NotWrong("sitting on a sofa, looking ahead", u, 5);
		u.Watch(0, 1.15, 0, {-140, -25}, {140, -65}, 300);
		NotWrong("sitting on a sofa, looking around", u, 5);
		u.Watch(0, 1.68, -0.45, {-180, -20}, {180, -60}, 200);
		Right("then standing up", u, 4);
	}
	{ // a rug the user stands on and a 17 cm step beside
		World w;
		w.boxes = {Block(0, -0.4, 2.0, 2.0, 0.012), Block(1.6, -1.0, 1.0, 1.0, 0.17)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.66, 0, {-90, -15}, {90, -60}, 100);
		Right("a rug and a step (the floor, not the step)", u, 4);
	}
	{
		World w;
		w.noise = 0.025, w.wrong = 0.06, w.under = 0.04;
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.65, 0, {-90, -10}, {90, -60}, 200);
		Right("noisy depth, wrong matches under the floor", u, 6);
	}
	{ // minutes of a noisy depth, as a worn first setup: the tail of the noise under the floor showed as wide as a floor
		for (double noise : {0.025, 0.04, 0.06}) {
			World w;
			w.noise = noise, w.wrong = 0.06;
			floorheight::Finder f;
			User u(w, f);
			u.Watch(0, 1.65, 0, {-60, -5}, {60, -55}, 1500);
			char what[80];
			snprintf(what, sizeof(what), "a long look, noise %.3f: not taken under the floor", noise);
			NotWrong(what, u, 4);
			if (noise < 0.05)
				CHECK("and decided", u.decisions);
		}
		World w;
		w.noise = 0.025, w.plain = 0.9;
		w.boxes = {Block(0, -0.6, 1.6, 0.8, 0.75, 0.71)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.65, 0, {-20, -35}, {20, -65}, 600);
		u.Watch(0, 1.65, 0, {-180, -20}, {180, -60}, 900);
		NotWrong("a long look at a desk, noisy, the floor hardly seen", u, 10);
	}
	{ // why there is no floor yet, for the log
		World w;
		w.plain = 1;
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.65, 0, {-180, -20}, {180, -60}, 100);
		printf("  %s, %.1f m2\n", f.LastWhy().Text(), f.LastWhy().area);
		CHECK("a floor never measured: no level wide enough", f.LastWhy().reason == floorheight::Why::kNoLevel);
		w.boxes = {Block(0, -1.35, 2.0, 1.6, 0.50)};
		floorheight::Finder g;
		User v(w, g);
		v.Watch(0, 1.65, 0, {-25, -30}, {25, -55}, 100);
		printf("  %s, %.1f m2, %d sides, head %.2f\n", g.LastWhy().Text(), g.LastWhy().area, g.LastWhy().sides, g.LastWhy().head);
		CHECK("a bed looked at from one side, the floor unseen: the reason says so, with its size",
		      !v.decisions && g.LastWhy().reason > floorheight::Why::kNoLevel && g.LastWhy().area > 0);
	}
	{ // the standing height before a floor is seen (first start, 2026-12-23: taken from a headset not yet on the head)
		floorheight::StandingHeight s;
		double base = 1.65;
		double now = 40;
		auto run = [&](double seconds, bool worn, double from, double to) {
			for (double t = 0; t < seconds; t += 0.014, now += 0.014)
				s.Update(worn, from + (to - from) * t / seconds, 1.65, now, base);
		};
		run(4, false, 0.6, 0.6); // on the table
		CHECK("a headset not worn places nothing", !s.Placed() && base == 1.65);
		run(1.5, true, 0.9, 1.6); // lifted onto the head
		run(8, true, 1.6, 1.6);
		printf("  the head %.2f m above the floor\n", base + 1.6);
		CHECK("the worn, still head is at the eye height", fabs(base + 1.6 - 1.65) < 0.02);
		const double kept = base;
		run(20, true, 1.1, 1.1); // sits down
		CHECK("then it stays", base == kept);
		floorheight::StandingHeight q;
		s = q, base = 1.65;
		run(1, true, 0.6, 0.6);
		run(1, false, 0.6, 0.6); // put down again before it settled
		run(10, true, 1.6, 1.6);
		CHECK("put down before it settled: taken again", fabs(base + 1.6 - 1.65) < 0.02);
		s = q;
		for (int i = 0; i < 4000; i++, now += 0.014) // a head never still
			s.Update(true, 1.6 + 0.05 * (i % 140 < 70), 1.65, now, base);
		CHECK("a head never still: followed 30 s, no longer", !s.Update(true, 0.5, 1.65, now, base));
	}
	{
		World w;
		w.gloss = 0.2;
		w.boxes = {Block(0.3, -1.2, 1.2, 0.7, 0.75, 0.71)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.65, 0, {-90, -15}, {90, -60}, 200);
		Right("a glossy floor, standing", u, 4);
		floorheight::Finder f2;
		User s(w, f2);
		s.Watch(0, 1.2, 0, {-180, -15}, {180, -65}, 500);
		NotWrong("a glossy floor, seated", s, 5);
	}
	{ // the owner's first start (2026-12-23): on a chair, little of the floor measured in the evening's light
		World w;
		w.measured = 0.05, w.carried = 0.35;
		w.boxes = {Block(0, -0.65, 1.4, 0.7, 0.74, 0.70), Block(0, 0.05, 0.5, 0.5, 0.48)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.15, 0, {-100, -5}, {100, -60}, 60);
		printf("  %s, %.1f m2, %d sides, head %.2f\n", f.LastWhy().Text(), f.LastWhy().area, f.LastWhy().sides, f.LastWhy().head);
		Right("on a chair, 5 % of the depth measured, a minute", u, 5);
	}
	{ // the third one: on a chair, looking ahead only, the floor on 2 sides for three minutes
		World w;
		w.measured = 0.05, w.carried = 0.35;
		w.boxes = {Block(0.9, -1.2, 0.8, 0.5, 0.74, 0.70), Block(0, 0.05, 0.5, 0.5, 0.48)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.25, 0, {-10, -5}, {40, -60}, 60);
		printf("  %s, %.1f m2, %d sides; %d guesses, the last %+.1f cm, the first after %d views\n", f.LastWhy().Text(), f.LastWhy().area,
		       f.LastWhy().sides, u.guesses, (u.guess.y + u.offset) * 100, u.guessedAt);
		CHECK("on a chair, looking ahead: a guess within seconds, a little under the floor",
		      u.guesses >= 1 && u.guessedAt <= 30 && u.guess.y < 0 && u.guess.y > -0.2);
		CHECK("before it is decided", !u.decisions || u.guessedAt < u.found.views);
		u.Watch(0, 1.25, 0, {-180, -10}, {180, -65}, 120);
		Right("then looking around", u, 5);
	}
	{ // a desk is never guessed to be the floor: too near the head, or the floor shows under it
		World w;
		w.boxes = {Block(0, -0.6, 1.6, 0.8, 0.75, 0.71)};
		floorheight::Finder f, f2;
		User standing(w, f), seated(w, f2);
		standing.Watch(0, 1.65, 0, {-60, -15}, {60, -65}, 60);
		CHECK("standing at a desk: no guess off the floor", !standing.guesses || fabs(standing.guess.y) < 0.2);
		seated.Watch(0, 1.18, 0, {-60, -10}, {60, -65}, 60);
		CHECK("seated at a desk: no guess off the floor", !seated.guesses || fabs(seated.guess.y) < 0.2);
	}
	{ // a first start: placed in the engine's temporary frame, then the map is saved and its frame is used
		const double temporary = 1.65 - 0.05, saved = 1.65 - 1.45; // the tracking's origin above the floor in each
		CHECK("no playspace: the head stays at its height", floorheight::BaseAfterCarry(false, temporary, saved) == saved);
		CHECK("a saved playspace: back to what it was measured against", floorheight::BaseAfterCarry(true, temporary, saved) == temporary);
	}
	{ // a head sideways: the grid's rows stand upright, walls must still be no floor
		World w;
		w.room = 1.2;
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.65, 0, {-90, -5}, {90, -40}, 150, 70);
		NotWrong("a small room, the head on its side", u, 5);
	}
	{
		World w;
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.65, 0, {0, -40}, {0, -40}, 1);
		const Grid still = u.g;
		double pose[12] = {1, 0, 0, 0, 0, 1, 0, 1.65, 0, 0, 1, 0};
		int n = 0;
		for (int i = 0; i < 500; i++)
			n += f.Add(pose, still, u.found);
		CHECK("a headset that does not move decides nothing", n == 0);
	}
	{ // a floor seen only later, under a table taken for it
		World w;
		w.boxes = {Block(0, 0, 4.9, 4.9, 0.30)};
		floorheight::Finder f;
		User u(w, f);
		u.Watch(0, 1.95, 0, {-90, -15}, {90, -60}, 100);
		CHECK("a wide platform is taken at first", u.decisions == 1);
		World bare;
		User v(bare, f);
		v.found = u.found, v.updates = u.updates;
		v.Watch(0, 1.95, 0, {90, -15}, {270, -70}, 200);
		Right("and corrected when the floor under it shows, once", v, 4);
		CHECK("nothing after", v.decisions == 1 && f.Done());
	}
	{
		auto saved = [](const char *universe) {
			const std::string text = std::string("{\"jsonid\":\"chaperone_info\",\"universes\":[") + universe + "],\"version\":5}";
			q1json::Json root;
			q1json::JsonParser p{text.c_str(), text.c_str() + text.size()};
			if (!p.Value(root))
				return -1;
			return floorheight::NothingSaved(root) ? 0 : 1;
		};
#define ZERO "{\"translation\":[0,0,0],\"yaw\":0}"
#define UNI(bounds, standing, seated) \
	"{\"universeID\":\"2\",\"collision_bounds\":" bounds ",\"play_area\":[0,0],\"standing\":" standing ",\"seated\":" seated "}"
		CHECK("the default universe: nothing saved", saved(UNI("[]", ZERO, ZERO)) == 0);
		CHECK("Clear playspace's 1 x 1 m square: nothing saved",
		      saved(UNI("[[[0.5,0,0.5],[0.5,2.4,0.5],[0.5,2.4,-0.5],[0.5,0,-0.5]]]", ZERO, ZERO)) == 0);
		CHECK("a floor height: saved", saved(UNI("[]", "{\"translation\":[0,-0.31,0],\"yaw\":0}", ZERO)) == 1);
		CHECK("a recenter: saved", saved(UNI("[]", ZERO, "{\"translation\":[0.2,0,0.1],\"yaw\":1.2}")) == 1);
		CHECK("bounds: saved", saved(UNI("[[[1.5,0,1],[1.5,2.4,1],[1.5,2.4,-1],[1.5,0,-1]]]", ZERO, ZERO)) == 1);
		CHECK("another universe with a height: saved",
		      saved(UNI("[]", ZERO, ZERO) "," UNI("[]", "{\"translation\":[0,1,0],\"yaw\":0}", ZERO)) == 1);
		q1json::Json none;
		CHECK("nothing readable: saved, so that nothing moves", !floorheight::NothingSaved(none));
	}
	{ // the gate between the finder and the driver's offset
		floorheight::Gate gate;
		double to = 0;
		CHECK("shut until the chaperone file is read", !gate.Open());
		gate.Decide(1, 0);
		CHECK("nothing moves with a saved playspace", !gate.Take(0, false, true, 100, to));
		gate.Saved(false);
		gate.Decide(1.5, 100);
		CHECK("a big move waits while the dashboard is up", !gate.Take(1, true, true, 101, to));
		CHECK("until it closes", gate.Take(1, false, true, 102, to) && to == 1.5);
		gate.Decide(1.55, 200);
		CHECK("a small one does not wait", gate.Take(1.5, true, true, 200, to));
		gate.Decide(2, 300);
		CHECK("nor a big one for ever", gate.Take(1, true, true, 304.5, to));
		bool guess = false;
		gate.Decide(2, 350, true);
		CHECK("a guess is told from a decision", gate.Take(2, false, true, 350, to, &guess) && guess);
		gate.Decide(2, 360);
		CHECK("and a decision from a guess", gate.Take(2, false, true, 360, to, &guess) && !guess);
		const unsigned before = gate.generation;
		gate.Decide(1, 400);
		gate.Saved(true);
		CHECK("a playspace saved in the middle: the decided height is dropped", !gate.Take(2, false, true, 401, to));
		CHECK("and what was measured with it", gate.generation != before);
		for (int i = 0; i < 100; i++) { // 2026-12-23 (user): the height is not to be set again over a chaperone already made
			gate.Decide(-0.5 + 0.01 * i, 402 + i, i % 2);
			CHECK("a guess or a floor seen with a playspace saved: nothing moves", !gate.Take(2, false, i % 3 != 0, 402 + i, to));
		}
		gate.Saved(false);
		CHECK("cleared again: open", gate.Open() && !gate.Take(2, false, true, 503, to));
		gate.Decide(1, 500);
		gate.Stale();
		CHECK("a floor seen in another frame of the tracking is dropped", !gate.Take(0, false, true, 500, to));
		gate.RoomSetup();
		CHECK("a room setup shuts it for the session", !gate.Open());
	}
	return failed ? 1 : 0;
}
