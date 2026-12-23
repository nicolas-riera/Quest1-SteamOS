// The controller list q1pairing gives Steam and what a Forget unpairs (q1pair_list.h). Made-up ids.
#include "q1pair_list.h"

#include <cstdio>

static int fails;
#define CHECK(x) \
	do { \
		if (!(x)) { \
			printf("FAILED line %d: %s\n", __LINE__, #x); \
			fails++; \
		} \
	} while (0)

static std::vector<Ctl> Read(std::initializer_list<const char *> lines)
{
	std::vector<Ctl> v;
	Ctl c;
	for (const char *l : lines)
		if (ParseController(l, c))
			v.push_back(c);
	return v;
}

int main()
{
	// three columns, or four (the device type, not used here); garbage is left out
	auto v = Read({"1111111111111111 1 1\n", "2222222222222222 2 0 2\n", "3333 1 1\n", "4444444444444444 3 1\n", ""});
	CHECK(v.size() == 2);
	CHECK(v[0].left && v[0].connected && !v[1].left && !v[1].connected);

	auto ids = ParsePaired("aaaaaaaaaaaaaaaa\n2222222222222222\nresult 0\n");
	CHECK(ids.size() == 2);
	auto file = Read({"AAAAAAAAAAAAAAAA 1 1", "1111111111111111 2 1"});
	CHECK(StillPaired(file, true, ids).size() == 1);              // the forgotten one is gone, whatever the case
	CHECK(StillPaired(file, false, ids).size() == 2);             // no answer: the file as it is
	CHECK(StillPaired(file, true, std::set<std::string>()).empty()); // the HAL has none left

	// two left controllers, one connected: Forget on the page means that one
	auto two = Read({"1111111111111111 1 0 2", "2222222222222222 1 1 4", "3333333333333333 2 1 2"});
	auto t = UnpairTargets(two, "unpair_controller", "QUEST1-Touch-Left");
	CHECK(t.size() == 1 && t[0].hexId == "2222222222222222");
	t = UnpairTargets(two, "unpair_disconnected_controllers", "");
	CHECK(t.size() == 1 && t[0].hexId == "1111111111111111");
	CHECK(UnpairTargets(two, "unpair_all_controllers", "").size() == 3);
	// none of that hand connected: both
	auto off = Read({"1111111111111111 1 0", "2222222222222222 1 0"});
	CHECK(UnpairTargets(off, "unpair_controller", "QUEST1-Touch-Left").size() == 2);
	CHECK(UnpairTargets(two, "unpair_controller", "").empty());
	CHECK(UnpairTargets(two, "start_pairing", "").empty());

	printf(fails ? "pair list: %d failed\n" : "pair list: ok\n", fails);
	return fails != 0;
}
