// The controller list of q1pairing (docs/controller-pairing.md): what /run/q1track/controllers says, which of those
// the sensors HAL still has paired, and which ones a request to forget means. No I/O here (test_pair_list.cpp).
#pragma once

#include <cctype>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

struct Ctl
{
	std::string hexId; //!< Meta's controller id: never printed (the log only says left/right)
	bool left = false;
	bool connected = false;
	std::string Serial() const { return left ? "QUEST1-Touch-Left" : "QUEST1-Touch-Right"; }
};

//! One "<16 hex id> <1 left | 2 right> [<1 connected | 0 not yet> [...]]" line of the controller file.
inline bool ParseController(const char *line, Ctl &c)
{
	char hex[32];
	int sub, conn = 1;
	if (sscanf(line, "%16s %d %d", hex, &sub, &conn) < 2 || strlen(hex) != 16 || (sub != 1 && sub != 2))
		return false;
	c.hexId = hex;
	c.left = sub == 1;
	c.connected = conn != 0;
	return true;
}

inline std::string LowerHex(std::string s)
{
	for (char &ch : s)
		ch = (char)tolower((unsigned char)ch);
	return s;
}

//! The ids `q1-pair-hal paired` prints, one a line.
inline std::set<std::string> ParsePaired(const std::string &out)
{
	std::set<std::string> ids;
	std::string line;
	for (char ch : out + "\n") {
		if (ch != '\n') {
			line += ch;
			continue;
		}
		if (line.size() == 16 && line.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos)
			ids.insert(LowerHex(line));
		line.clear();
	}
	return ids;
}

//! The file keeps a controller after it is forgotten (fakelogd only adds what the HAL logs): leave out what the HAL
//! no longer has paired. known = false (the HAL was not asked, or did not answer): all of the file.
inline std::vector<Ctl> StillPaired(const std::vector<Ctl> &file, bool known, const std::set<std::string> &paired)
{
	if (!known)
		return file;
	std::vector<Ctl> v;
	for (auto &c : file)
		if (paired.count(LowerHex(c.hexId)))
			v.push_back(c);
	return v;
}

//! Which controllers a request of Steam's page unpairs. The page names a controller by the driver's serial, one a
//! hand, but two can be paired for one hand (a Quest 2 one beside the Quest 1 one, 2026-12-23): its Forget button is
//! shown for the connected one, so only that one goes. With none of that hand connected, all of them.
inline std::vector<Ctl> UnpairTargets(const std::vector<Ctl> &all, const std::string &type, const std::string &serial)
{
	std::vector<Ctl> v;
	if (type == "unpair_all_controllers")
		return all;
	bool connected = false;
	for (auto &c : all)
		connected |= c.Serial() == serial && c.connected;
	for (auto &c : all)
		if ((type == "unpair_controller" && c.Serial() == serial && c.connected == connected) ||
		    (type == "unpair_disconnected_controllers" && !c.connected))
			v.push_back(c);
	return v;
}
