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
	// three columns, or four (the device type); garbage is left out
	auto v = Read({"1111111111111111 1 1\n", "2222222222222222 2 0 2\n", "3333 1 1\n", "4444444444444444 3 1\n", ""});
	CHECK(v.size() == 2);
	CHECK(v[0].left && v[0].connected && !v[1].left && !v[1].connected);
	CHECK(v[0].type == 0 && v[1].type == 2);

	auto ids = ParsePaired("aaaaaaaaaaaaaaaa\n2222222222222222\nresult 0\n");
	CHECK(ids.size() == 2);
	auto file = Read({"AAAAAAAAAAAAAAAA 1 1", "1111111111111111 2 1"});
	CHECK(StillPaired(file, true, ids).size() == 1);              // the forgotten one is gone, whatever the case
	CHECK(StillPaired(file, false, ids).size() == 2);             // no answer: the file as it is
	CHECK(StillPaired(file, true, Serials()).empty());               // the HAL has none left

	// the Touch controllers made up for Meta's tracking (q1vtouch_model.h) are in no list of ours, whatever the case
	CHECK(Read({"51574d5200000001 1 1 2", "51574D5200000002 2 1 2", "5157000000000001 1 0 2"}).size() == 1);
	CHECK(ParsePaired("51574d5200000001 WMR-LEFT\n51574d5200000002 -\naaaaaaaaaaaaaaaa -\n").size() == 1);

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

	// our settings page: each one separately, left first, the connected one of a hand first; no id, and no charge for
	// one that is off (its last one stays in the file)
	Keys keys("w");
	std::map<std::string, int> charge;
	const Serials serials = {{"2222222222222222", "1ABCDEFGHJ2345"}, {"1111111111111111", ""}, {"3333333333333333", "1\"}"}};
	for (const char *l : {"11111111 100\n", "22222222 80\n", "33333333 101\n", "rubbish\n"})
		ParseCharge(l, charge);
	const std::string k2 = keys.Of(two[1]);
	const std::string json = TouchControllersJson({two[2], two[0], two[1]}, charge, serials, keys);
	CHECK(json == "{\"type\":\"touch_controllers\",\"controllers\":["
		      "{\"key\":\"w-1\",\"hand\":\"left\",\"connected\":true,\"battery\":80,\"model\":\"Quest 2\",\"serial\":\"1ABCDEFGHJ2345\"},"
		      "{\"key\":\"w-2\",\"hand\":\"left\",\"connected\":false,\"battery\":null,\"model\":\"Quest 1\",\"serial\":null},"
		      "{\"key\":\"w-3\",\"hand\":\"right\",\"connected\":true,\"battery\":null,\"model\":\"Quest 1\",\"serial\":null}]}");
	// one whose firmware is too old says it, the others nothing
	std::map<std::string, std::string> old;
	for (const char *l : {"33333333 1.14.2\n", "22222222\n", "44444444 \"}\n"})
		ParseFirmware(l, old);
	CHECK(old.size() == 1);
	CHECK(TouchControllersJson({two[0], two[1], two[2]}, charge, serials, keys, old).find("\"model\":\"Quest 1\",\"serial\":null,\"oldFirmware\":\"1.14.2\"}]}") != std::string::npos);
	// each one's version, and whether it is too old: what the HAL knows, or the library's log
	const auto versions = ParseVersions("2222222222222222 1ABCDEFGHJ2345 1.17.2 -\n3333333333333333 - 1.14.2 1.17.2\n4444444444444444 - 1.18.0 1.17.2\n1111111111111111 - - -\nrubbish\n");
	CHECK(versions.size() == 3 && !versions.at("2222222222222222").old && versions.at("3333333333333333").old && !versions.at("4444444444444444").old);
	const std::string both = TouchControllersJson({two[1], two[2]}, charge, serials, keys, {}, versions);
	CHECK(both.find("\"firmware\":\"1.17.2\"}") != std::string::npos && both.find("\"oldFirmware\":\"1.14.2\"}") != std::string::npos);
	CHECK(ParsePaired("2222222222222222 1ABCDEFGHJ2345 1.17.2 -\n").at("2222222222222222") == "1ABCDEFGHJ2345");
	// a key stays its controller's when another one comes or goes, whatever the case of the id
	CHECK(k2 == "w-1" && keys.Of(two[1]) == k2 && keys.Of(Read({"AAAAAAAAAAAAAAAA 1 1"})[0]) == keys.Of(Read({"aaaaaaaaaaaaaaaa 1 0"})[0]));
	CHECK(TouchControllersJson({}, charge, serials, keys) == "{\"type\":\"touch_controllers\",\"controllers\":[]}");

	// serial numbers: the HAL's for a connected controller, remembered while it is paired; a calibration file's
	ids = ParsePaired("AAAAAAAAAAAAAAAA 1ABCDEFGHJ2345\nbbbbbbbbbbbbbbbb -\ncccccccccccccccc (no serial)\ndddddddddddddddd\nq1 1ABCDEFGHJ2345\n");
	CHECK(ids.size() == 4 && ids["aaaaaaaaaaaaaaaa"] == "1ABCDEFGHJ2345");
	CHECK(ids["bbbbbbbbbbbbbbbb"].empty() && ids["cccccccccccccccc"].empty() && ids["dddddddddddddddd"].empty());
	const Serials before = {{"bbbbbbbbbbbbbbbb", "1ZZZZZZZZZ0001"}, {"eeeeeeeeeeeeeeee", "1ZZZZZZZZZ0002"}};
	CHECK(Remember(before, ids) == Serials({{"aaaaaaaaaaaaaaaa", "1ABCDEFGHJ2345"}, {"bbbbbbbbbbbbbbbb", "1ZZZZZZZZZ0001"}}));
	CHECK(Remember(before, Serials()).empty()); // forgotten controllers: nothing of them is kept
	CHECK(CalibrationSerial("{\"TrackedObject\": {\"SerialNumber\" : \"1ABCDEFGHJ2345\", \"x\": 1}}") == "1ABCDEFGHJ2345");
	CHECK(CalibrationSerial("{\"TrackedObject\": {\"FlsVersion\": \"1.0.16\"}}").empty());
	CHECK(CalibrationSerial("{\"SerialNumber\": 5}").empty() && CalibrationSerial("\"SerialNumber\"").empty() &&
	      CalibrationSerial("\"SerialNumber\":\"1ABC").empty());

	CHECK(PlainMailbox("quest1_touch/ab-1.2") && !PlainMailbox("") && !PlainMailbox("a b") && !PlainMailbox("a\n{"));

	printf(fails ? "pair list: %d failed\n" : "pair list: ok\n", fails);
	return fails != 0;
}
