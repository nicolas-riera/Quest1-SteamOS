// The controller list of q1pairing (docs/controller-pairing.md): what /run/q1track/controllers says, which of those
// the sensors HAL still has paired, and which ones a request to forget means. No I/O here (test_pair_list.cpp).
#pragma once

#include "../q1wmr/q1vtouch_model.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

struct Ctl
{
	std::string hexId; //!< Meta's controller id: never printed (the log only says left/right)
	bool left = false;
	bool connected = false;
	int type = 0; //!< 2 a Quest 1 controller, 4 a Quest 2 one, 0 not said
	std::string Serial() const { return left ? "QUEST1-Touch-Left" : "QUEST1-Touch-Right"; }
};

//! The Touch controller a WMR one is for Meta's tracking (q1vtouch_model.h): in the HAL's lists, but nobody's controller. Not
//! shown, not counted, never asked to be forgotten.
inline bool MadeUp(const std::string &hexId) { return q1vtouch_is_id(strtoull(hexId.c_str(), nullptr, 16)); }

//! One "<16 hex id> <1 left | 2 right> [<1 connected | 0 not yet> [<type>]]" line of the controller file.
inline bool ParseController(const char *line, Ctl &c)
{
	char hex[32];
	int sub, conn = 1, type = 0;
	if (sscanf(line, "%16s %d %d %d", hex, &sub, &conn, &type) < 2 || strlen(hex) != 16 || (sub != 1 && sub != 2) ||
	    MadeUp(hex))
		return false;
	c.hexId = hex;
	c.left = sub == 1;
	c.connected = conn != 0;
	c.type = type;
	return true;
}

inline std::string LowerHex(std::string s)
{
	for (char &ch : s)
		ch = (char)tolower((unsigned char)ch);
	return s;
}

//! A serial number as Meta writes them (letters and digits); anything else, "(no serial)" included, is none.
inline bool IsSerial(const std::string &s)
{
	return s.size() >= 6 && s.size() <= 16 &&
	       std::all_of(s.begin(), s.end(), [](char ch) { return isalnum((unsigned char)ch) != 0; });
}

//! Controllers by id (lower case), each with its serial number, "" when it is not known.
using Serials = std::map<std::string, std::string>;

//! What `q1-pair-hal paired --serial` prints, "<id> <serial number, - when the HAL has none>" a line (the id alone
//! without --serial). The remembered serial numbers are kept the same way.
inline Serials ParsePaired(const std::string &out)
{
	Serials ids;
	std::string line;
	for (char ch : out + "\n") {
		if (ch != '\n') {
			line += ch;
			continue;
		}
		const std::string id = line.substr(0, line.find(' '));
		if (id.size() == 16 && id.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos && !MadeUp(id)) {
			const std::string serial = line.size() > 17 ? line.substr(17) : "";
			ids[LowerHex(id)] = IsSerial(serial) ? serial : "";
		}
		line.clear();
	}
	return ids;
}

//! The serial number in a controller's calibration file (its TrackedObject's "SerialNumber"): a Quest 2 controller's
//! has it, a Quest 1 one's does not (2026-12-23).
inline std::string CalibrationSerial(const std::string &text)
{
	const std::string name = "\"SerialNumber\"";
	size_t at = text.find(name);
	if (at == std::string::npos)
		return "";
	at = text.find_first_not_of(" \t\r\n:", at + name.size());
	if (at == std::string::npos || text[at] != '"')
		return "";
	const size_t end = text.find('"', at + 1);
	const std::string serial = end == std::string::npos ? "" : text.substr(at + 1, end - at - 1);
	return IsSerial(serial) ? serial : "";
}

//! What to remember from now on: only paired controllers, with the serial number the HAL gives now or gave before.
inline Serials Remember(const Serials &before, const Serials &paired)
{
	Serials now;
	for (const auto &p : paired) {
		const auto old = before.find(p.first);
		const std::string serial = !p.second.empty() ? p.second : old != before.end() ? old->second : "";
		if (!serial.empty())
			now[p.first] = serial;
	}
	return now;
}

//! The file keeps a controller after it is forgotten (fakelogd only adds what the HAL logs): leave out what the HAL
//! no longer has paired. known = false (the HAL was not asked, or did not answer): all of the file.
inline std::vector<Ctl> StillPaired(const std::vector<Ctl> &file, bool known, const Serials &paired)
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

//! The names our own settings page knows the controllers by (a hand can have two, and the ids stay in this process):
//! a number for each id met, after a word made at each start, so that a page left open over a restart names none.
class Keys
{
public:
	explicit Keys(const std::string &word) : word(word) {}
	std::string Of(const Ctl &c)
	{
		const int n = numbers.emplace(LowerHex(c.hexId), (int)numbers.size() + 1).first->second;
		return word + "-" + std::to_string(n);
	}

private:
	std::string word;
	std::map<std::string, int> numbers;
};

//! One "<first 8 hex of the id> <percent>" line of /run/q1track/ctlbattery.
inline void ParseCharge(const char *line, std::map<std::string, int> &charge)
{
	char hex[16];
	int percent;
	if (sscanf(line, "%8s %d", hex, &percent) == 2 && strlen(hex) == 8 && percent >= 0 && percent <= 100)
		charge[LowerHex(hex)] = percent;
}

//! One "<first 8 hex of the id> <version>" line of /run/q1track/ctlfirmware: a controller that Meta's library takes no data from (issue #267).
inline void ParseFirmware(const char *line, std::map<std::string, std::string> &old)
{
	char hex[16], version[24];
	if (sscanf(line, "%8s %15[0-9.]", hex, version) == 2 && strlen(hex) == 8)
		old[LowerHex(hex)] = version;
}

//! The answer to our settings page: the left ones first, then the connected one of a hand. The last charge stays in the
//! file once a controller is off: only that of a connected one is given. The serial number is for the page alone: this
//! text is never logged.
inline std::string TouchControllersJson(std::vector<Ctl> v, const std::map<std::string, int> &charge,
                                        const Serials &serials, Keys &keys, const std::map<std::string, std::string> &old = {})
{
	std::stable_sort(v.begin(), v.end(), [](const Ctl &a, const Ctl &b) {
		return a.left != b.left ? a.left : a.connected && !b.connected;
	});
	std::string s = "{\"type\":\"touch_controllers\",\"controllers\":[";
	for (size_t i = 0; i < v.size(); i++) {
		const Ctl &c = v[i];
		const auto level = charge.find(LowerHex(c.hexId.substr(0, 8)));
		const auto serial = serials.find(LowerHex(c.hexId));
		const auto version = old.find(LowerHex(c.hexId.substr(0, 8)));
		s += std::string(i ? "," : "") + "{\"key\":\"" + keys.Of(c) + "\",\"hand\":\"" + (c.left ? "left" : "right") +
		     "\",\"connected\":" + (c.connected ? "true" : "false") + ",\"battery\":" +
		     (c.connected && level != charge.end() ? std::to_string(level->second) : "null") + ",\"model\":" +
		     (c.type == 2 ? "\"Quest 1\"" : c.type == 4 ? "\"Quest 2\"" : "null") + ",\"serial\":" +
		     (serial != serials.end() && IsSerial(serial->second) ? "\"" + serial->second + "\"" : "null") +
		     (version != old.end() ? ",\"oldFirmware\":\"" + version->second + "\"" : "") + "}";
	}
	return s + "]}";
}

//! A mailbox a page gave for the answer: it goes in a command, so nothing but a plain name.
inline bool PlainMailbox(const std::string &name)
{
	if (name.empty() || name.size() > 128)
		return false;
	for (char ch : name)
		if (!isalnum((unsigned char)ch) && !strchr("_-./", ch))
			return false;
	return true;
}
