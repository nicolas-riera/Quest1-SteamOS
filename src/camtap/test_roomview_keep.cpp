// roomview::Keep (roomview_keep.h): the room view must not go black for a late picture. vrcompositor's part is played as its disassembly has it
// (2.19.3, 2026-12-25): what it takes and frees at each of its frames, and that it draws nothing once it took no picture for 0.2 s.
#include "roomview_keep.h"

#include <algorithm>
#include <cstdio>
#include <vector>

static int failed;
#define CHECK(what, cond) \
	do { \
		bool ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

static const int kN = 4;
struct Block
{
	uint32_t state[2][kN] = {};
	int picture[kN] = {}; // what is drawn in each record (the two cameras' together)
};
static uint32_t *StateOf(void *b, int c, int k) { return &((Block *)b)->state[c][k]; }

struct Compositor
{
	Block &b;
	int shown[2] = {0, 0};
	double took = 0, appeared = 0;
	std::vector<std::pair<double, int>> gpu; // records its frames still read, and until when

	void Frame(double now, double gpuS)
	{
		gpu.erase(std::remove_if(gpu.begin(), gpu.end(), [&](auto &g) { return g.first <= now; }), gpu.end());
		bool any = false;
		for (int c = 0; c < 2; c++) {
			for (int k = 0; k < kN; k++)
				if (b.state[c][k] == 1) {
					b.state[c][k] = 2, shown[c] = k, any = true;
					break;
				}
			for (int k = 0; k < kN; k++) // one older record a frame
				if (k != shown[c] && b.state[c][k] == 2 && !Reads(k)) {
					b.state[c][k] = 0;
					break;
				}
		}
		if (any) {
			took = now;
			if (appeared == 0)
				appeared = now;
		}
		gpu.push_back({now + gpuS, shown[0]});
	}
	bool Reads(int k) const
	{
		return std::any_of(gpu.begin(), gpu.end(), [&](auto &g) { return g.second == k; });
	}
	//! 0 black .. 1
	double Drawn(double now)
	{
		if (took + 0.2 <= now)
			appeared = 0;
		return appeared == 0 ? 0 : std::min(1.0, 4 * (now - appeared));
	}
};

struct Result
{
	int dark = 0, again = 0, overwritten = 0, backwards = 0, pictures = 0, stuck = 0;
};

//! 6 s: the cameras' pictures every 33 ms, vrcompositor's frames every `frame` s with their work on the GPU for gpuS; a picture takes 20 ms from the
//! cameras to its record, and `late` s when it starts in the second that follows each whole two.
static Result Run(bool keepOn, double frame, double gpuS, double late)
{
	Block b;
	roomview::Keep keep(StateOf, &b);
	Compositor comp{b};
	Result r;
	int slot[2] = {0, 0}, target[2] = {-1, -1}, number = 0, last = 0;
	double camera = 0, done = -1, nextFrame = 0.05;
	for (int ms = 0; ms < 6000; ms++) {
		const double now = 1 + ms * 1e-3;
		if (done < 0 && now >= camera) { // the provider's thread takes the newest set, and waits for its picture
			keep.Look();
			camera = now + 0.033;
			if (keep.Targets(slot, kN, target)) {
				if (target[0] == comp.shown[0] && comp.took > 0)
					r.overwritten++;
				r.overwritten += comp.Reads(target[0]);
				slot[0] = target[0], slot[1] = target[1];
				b.picture[slot[0]] = ++number;
				done = now + (ms / 1000 % 3 == 2 ? late : 0.02);
			} else {
				r.stuck++;
			}
		}
		if (done >= 0 && now >= done) {
			for (int c = 0; c < 2; c++) {
				keep.Publish(c, slot[c]);
				slot[c] = (slot[c] + 1) % kN;
			}
			done = -1, r.pictures++;
		}
		if (keepOn && ms % (int)(roomview::kLookNs / 1000000) == 0)
			r.again += keep.Again((int64_t)(now * 1e9));
		if (now >= 1 + nextFrame) {
			nextFrame += frame;
			comp.Frame(now, gpuS);
			const int p = b.picture[comp.shown[0]];
			r.backwards += p < last;
			last = std::max(last, p);
			if (now > 2) // (the opening's own fade)
				r.dark += comp.Drawn(now) < 1;
		}
	}
	return r;
}

int main()
{
	// in time: nothing is done, with it or without
	const Result fine = Run(true, 1 / 72.0, 0.010, 0.02);
	CHECK("pictures in time: none offered again", fine.again == 0);
	CHECK("pictures in time: never dark", fine.dark == 0);

	CHECK("the reason for it: a picture 230 ms late is black without it", Run(false, 0.035, 0.050, 0.230).dark > 0);
	for (double frame : {1 / 104.0, 1 / 72.0, 0.035, 0.055, 0.080, 0.110, 0.180, 0.300})
		for (double late : {0.090, 0.150, 0.230, 0.500, 1.500}) {
			const Result r = Run(true, frame, frame * 1.6, late);
			char what[128];
			snprintf(what, sizeof(what), "a frame every %.0f ms, pictures %.0f ms late: %d dark, %d again, %d drawn over, %d back, %d without a record", frame * 1e3,
			         late * 1e3, r.dark, r.again, r.overwritten, r.backwards, r.stuck);
			CHECK(what, r.dark == 0 && r.overwritten == 0 && r.backwards == 0 && r.pictures > 6);
		}

	{ // offered again, then overtaken before vrcompositor looked: it is still the one on the panels
		Block b;
		roomview::Keep keep(StateOf, &b);
		Compositor comp{b};
		int from[2] = {0, 0}, target[2];
		keep.Targets(from, kN, target);
		keep.Publish(0, 0), keep.Publish(1, 0);
		comp.Frame(1, 0.01);
		CHECK("taken", keep.Look() == roomview::Keep::Taken);
		keep.Again(1), keep.Again(1 + roomview::kAgainNs);
		CHECK("offered again", b.state[0][0] == 1 && b.state[1][0] == 1 && keep.Look() == roomview::Keep::Nothing);
		keep.Publish(0, 1), keep.Publish(1, 1);
		CHECK("overtaken: vrcompositor's again, not free", b.state[0][0] == 2 && b.state[1][0] == 2);
		comp.Frame(1.1, 0.01);
		CHECK("and freed by it when it has the next one", b.state[0][0] == 0 && b.state[0][1] == 2);
	}
	{ // every record in use and the newest offered again: it is not drawn over
		Block b;
		roomview::Keep keep(StateOf, &b);
		int from[2] = {0, 0}, target[2];
		keep.Publish(0, 0), keep.Publish(1, 0);
		for (int c = 0; c < 2; c++)
			for (int k = 0; k < kN; k++)
				b.state[c][k] = 2;
		keep.Again(1), keep.Again(1 + roomview::kAgainNs);
		CHECK("no record for the next picture", !keep.Targets(from, kN, target) && b.state[0][0] == 1 && b.state[1][0] == 1);
	}
	{ // one camera without a record: the other keeps its picture
		Block b;
		roomview::Keep keep(StateOf, &b);
		int from[2] = {1, 1}, target[2];
		keep.Publish(0, 0), keep.Publish(1, 0);
		b.state[0][1] = b.state[0][2] = b.state[0][3] = 2;
		b.state[1][0] = b.state[1][1] = b.state[1][2] = b.state[1][3] = 2;
		CHECK("one camera without a record: nothing changes", !keep.Targets(from, kN, target) && b.state[0][0] == 1);
		b.state[1][2] = 0;
		CHECK("the untaken one is drawn over", keep.Targets(from, kN, target) && target[0] == 0 && target[1] == 2 && b.state[0][0] == 0);
	}
	{ // vrcompositor clears every record as its room view starts
		Block b;
		roomview::Keep keep(StateOf, &b);
		keep.Publish(0, 0), keep.Publish(1, 0);
		b.state[0][0] = b.state[1][0] = 0;
		CHECK("freed, said once", keep.Look() == roomview::Keep::Freed && keep.Look() == roomview::Keep::Nothing);
		CHECK("and not offered again", !keep.Again(1) && !keep.Again(1000000000) && b.state[0][0] == 0);
	}
	printf(failed ? "%d FAILED\n" : "all passed\n", failed);
	return failed != 0;
}
