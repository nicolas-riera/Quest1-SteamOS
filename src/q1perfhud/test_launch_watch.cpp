// LaunchWatch (launch_watch.h): a launch whose process died without connecting to SteamVR is ended, once; a game that
// runs, is replaced by its real process, or was cleared by SteamVR itself is left alone.
#include "launch_watch.h"

#include <cstdio>
#include <set>

static int fails;
#define CHECK(c) ((c) ? (void)0 : (void)(fails++, printf("line %d: %s\n", __LINE__, #c)))

int main()
{
	const std::string app = "steam.app.1", none;
	uint32_t vr = 0; // the pid SteamVR has
	std::set<uint32_t> run;
	int asked = 0;
	auto pid_of = [&](const std::string &) { asked++; return vr; };
	auto alive = [&](uint32_t p) { return run.count(p) > 0; };

	LaunchWatch w; // the user's case: the launch wrapper dies, SteamVR keeps "Starting" and its pid
	CHECK(!w.Step(none, pid_of, alive) && asked == 0); // nothing launched: SteamVR is not asked anything
	CHECK(!w.Step(app, pid_of, alive)); // starting, no pid yet
	vr = 10, run = {10};
	CHECK(!w.Step(app, pid_of, alive) && !w.Step(app, pid_of, alive));
	run.clear();
	CHECK(!w.Step(app, pid_of, alive)); // seen dead once: SteamVR may be clearing it
	CHECK(w.Step(app, pid_of, alive));
	uint32_t pid = w.pid;
	CHECK(pid == 10 && w.key.empty());

	w = {}; // no longer "Starting" (the user pressed close) but still with the dead pid
	run = {10};
	w.Step(app, pid_of, alive);
	run.clear();
	CHECK(!w.Step(none, pid_of, alive) && w.Step(none, pid_of, alive));

	w = {}; // a game that connects: its own pid replaces the wrapper's, which ends; then it quits and SteamVR clears it
	vr = 20, run = {20, 21};
	w.Step(app, pid_of, alive);
	vr = 21, run = {21};
	for (int i = 0; i < 5; i++)
		CHECK(!w.Step(none, pid_of, alive));
	asked = 0;
	CHECK(!w.Step(none, pid_of, alive) && asked == 0); // running: no call to SteamVR
	run.clear();
	CHECK(!w.Step(none, pid_of, alive)); // its process ended just before SteamVR noticed
	vr = 0;
	CHECK(!w.Step(none, pid_of, alive) && w.key.empty());

	w = {}; // another launch right after a failed one is followed from its own start
	vr = 30, run = {};
	CHECK(!w.Step(app, pid_of, alive));
	vr = 31, run = {31};
	CHECK(!w.Step("steam.app.2", pid_of, alive) && w.pid == 31 && w.dead == 0);
	printf(fails ? "%d failed\n" : "ok\n", fails);
	return fails != 0;
}
