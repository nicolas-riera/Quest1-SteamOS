// q1wmr_start.h: a Windows Mixed Reality controller's first commands, and when to try one again that did not start.
//
// 2026-12-27, a reference controller (0x065b) on somebody else's headset: connected over Bluetooth, and "start failed" once a
// second, 139 times in 155 s. Each try waited 0.5 s for the answer to the reset, gave up, and reset the controller again a second
// later, so one that needs longer than that was never left alone long enough to answer; and the log did not say what had failed.
// Now an answer has 3 s, the tries get further apart, and the log says which command failed and what came instead of its answer.
#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

#include "q1wmr_proto.h"

namespace q1wmr {

constexpr int64_t kAnswerNs = 3000000000; //!< how long a command's answer is waited for (~10 ms, but the first can take longer)

//! How a command went, for the log. No contents: a report's number and size only.
struct Exchange
{
	enum Result { kAnswered, kNotSent, kGone, kSilent } result = kSilent;
	int error = 0;           //!< errno, for kNotSent and kGone
	int inputs = 0;          //!< the controller's usual reports (0x01) that came meanwhile
	int others = 0;          //!< other reports, which were not the answer
	int otherId = 0, otherLen = 0; //!< the last of those

	std::string Text() const
	{
		char s[160];
		switch (result) {
		case kAnswered: return "answered";
		case kNotSent: snprintf(s, sizeof(s), "not sent: %s", strerror(error)); break;
		case kGone: snprintf(s, sizeof(s), "the controller went away: %s", strerror(error)); break;
		default:
			if (others)
				snprintf(s, sizeof(s), "no answer (%d usual reports, %d others, the last 0x%02x of %d bytes)", inputs, others, otherId,
				         otherLen);
			else
				snprintf(s, sizeof(s), "no answer (%d usual reports)", inputs);
		}
		return s;
	}
};

//! A firmware command and its answer. `Io` is the controller: Write(data, n) and Read(ms) (as read(2); 0 when nothing came) with
//! errno, buf that Read fills, Now() in ns, Stop().
template <class Io> Exchange Ask(Io &io, uint8_t cmd, uint8_t block, uint32_t addr, uint8_t code, FwAnswer *a)
{
	Exchange x;
	uint8_t out[kCmdSize];
	FwCommand(out, cmd, block, addr);
	errno = 0;
	if (!io.Write(out, sizeof(out))) {
		x.result = Exchange::kNotSent, x.error = errno;
		return x;
	}
	const int64_t end = io.Now() + kAnswerNs;
	while (io.Now() < end && !io.Stop()) {
		errno = 0;
		const int n = io.Read(250);
		if (n < 0) {
			x.result = Exchange::kGone, x.error = errno;
			return x;
		}
		if (n == 0)
			continue;
		if (ParseFwAnswer(io.buf, n, code, cmd, a)) {
			x.result = Exchange::kAnswered;
			return x;
		}
		if (io.buf[0] == 0x01)
			x.inputs++;
		else
			x.others++, x.otherId = io.buf[0], x.otherLen = n;
	}
	return x;
}

//! Monado's start: reset the controller's state, then quiesce/restart its tasks. A controller that does not answer one of them is
//! still asked for its configuration, which is what q1wmrd can't do without; one that can't be written to or went away is not.
//! `log` gets a line for each that failed.
template <class Io, class Log> bool ResetController(Io &io, Log log)
{
	const struct { uint8_t cmd, block; uint32_t addr; const char *name; } steps[] = {
	    {kCmdReset, 0, 0, "reset"}, {kCmdQuiesce, 0xc1, 2, "restart of its tasks"}};
	for (const auto &s : steps) {
		FwAnswer a;
		const Exchange x = Ask(io, s.cmd, s.block, s.addr, 0x06, &a);
		if (x.result == Exchange::kAnswered)
			continue;
		log(s.name, x);
		if (x.result != Exchange::kSilent)
			return false;
	}
	return !io.Stop();
}

//! When a controller that did not start may be tried again: after 1, 2, 4, 8, then every 16 s. By connection (its device in sysfs,
//! whose number changes each time it connects): one that was switched off and on is tried at once.
class Retries
{
public:
	bool Due(const std::string &connection, int64_t now) const
	{
		const auto i = m_failed.find(connection);
		return i == m_failed.end() || now >= i->second.next;
	}
	//! returns the seconds until the next try
	int Failed(const std::string &connection, int64_t now)
	{
		if (m_failed.size() >= 32) // connections of the past
			m_failed.clear();
		Entry &e = m_failed[connection];
		const int s = 1 << (e.count < 4 ? e.count : 4);
		e.count++;
		e.next = now + s * 1000000000ll;
		return s;
	}
	void Started(const std::string &connection) { m_failed.erase(connection); }

private:
	struct Entry
	{
		int count = 0;
		int64_t next = 0;
	};
	std::map<std::string, Entry> m_failed;
};

} // namespace q1wmr
