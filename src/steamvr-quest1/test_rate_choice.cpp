// Unit test of rate_choice.h: the rate chosen stays through everything that is no choice.
// Build: g++ -std=c++17 -O2 test_rate_choice.cpp -o test_rate_choice
#include "rate_choice.h"

#include <cstdio>
#include <initializer_list>

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

//! The driver twice a second, over a SteamVR's setting; how often it wrote it
struct Steam
{
	q1rate::Choice c;
	uint32_t set = 72;
	double now = 100;
	int writes = 0;
	bool worn = false, takes90 = true;
	void Run(double seconds)
	{
		for (double end = now + seconds; now < end; now += 0.5) {
			const uint32_t is = c.Read(takes90 || set != 90 ? set : 0, takes90 || c.chosen != 90, worn, now, 72);
			if (is != set) { // (the driver says 0 for a rate the panels do not take)
				set = is;
				writes++;
			}
		}
	}
};

int main()
{
	// what the last session left is the choice, worn or not
	for (int worn = 0; worn < 2; worn++) {
		Steam s;
		s.set = 90;
		s.worn = worn;
		s.Run(60);
		CHECK(s.set == 90 && s.writes == 0);
	}
	Steam s;
	s.worn = true;
	s.Run(10);
	// somebody goes through the list: each is taken, and nothing is ever written against them
	for (uint32_t hz : {104u, 90u, 80u, 60u, 90u}) {
		s.set = hz;
		s.Run(1);
		CHECK(s.set == hz);
	}
	CHECK(s.writes == 0);
	// chosen, and the headset taken off at once
	s.set = 80;
	s.worn = false;
	s.Run(1);
	s.worn = true;
	s.Run(1);
	s.set = 90;
	s.Run(1);
	CHECK(s.set == 90 && s.writes == 0);
	// two minutes on the table, and something writes 72 (2026-12-25): 90 again within half a second, however often it tries
	s.worn = false;
	s.Run(120);
	for (int i = 0; i < 5; i++) {
		s.set = 72;
		s.Run(1);
		CHECK(s.set == 90 && s.writes == i + 1);
	}
	s.worn = true;
	s.Run(3600);
	CHECK(s.set == 90 && s.writes == 5);
	// no rate of the panels, worn or not
	s.set = 0;
	s.Run(1);
	CHECK(s.set == 90 && s.writes == 6);
	// 90 does not hold: 72, once, and it can be chosen again when it is back
	s.takes90 = false;
	s.Run(10);
	CHECK(s.set == 72 && s.writes == 7);
	s.takes90 = true;
	s.set = 90;
	s.Run(10);
	CHECK(s.set == 90 && s.writes == 7);
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
