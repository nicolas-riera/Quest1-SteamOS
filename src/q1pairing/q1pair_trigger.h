// When q1pairing looks for controllers in pairing mode while Steam's "Add controllers" page is open (issue #58,
// docs/controller-pairing.md). Standard C++ only: test_pair_trigger.cpp checks it on any PC.
//
// Looking costs the controllers their input: while the sensors HAL's management client is held (q1-pair-hal), the HAL
// stops both controllers' input, and gives it back ~1 s after the client is disposed [V 2026-12-18]. The page stays
// open as long as the user likes, so q1pairing cannot look the whole time: it looks in short bursts, only when one is
// worth it:
//   - each visit of the page (the user opens it, not Steam's own new windows) while a controller is missing: a paired
//     one disconnected, however long ago, or a free slot. On 2026-12-18 the user came back to the page to pair a
//     controller that had dropped before q1pairing was restarted, and nothing looked;
//   - a paired controller dropped in the last k_recent seconds and is still off: what holding a controller's pairing
//     buttons does (it leaves the headset and advertises). The drop counts even if it came while no window was open:
//     Steam ends and reopens its window on each state change, and on 2026-12-18 both drops of the user's test fell in
//     the 0.1 s between two windows;
//   - fewer controllers paired than there are slots: a new controller can't drop, so look now and then (every
//     k_retry seconds), at the price of the connected one's input during the burst.
// The drops a burst itself causes (input stopped, then started again) are not triggers: none during a burst, nor for
// k_settle seconds after it. A drop is looked for once per visit of the page: a burst that found nothing does not
// repeat for it, until the user leaves the page and comes back (Steam's own new windows do not count as a visit).
#ifndef Q1PAIR_TRIGGER_H
#define Q1PAIR_TRIGGER_H

#include <map>
#include <string>
#include <vector>

struct PairTrigger
{
	static constexpr double k_retry = 10.0;  //!< between bursts while a slot is free
	static constexpr double k_settle = 5.0;  //!< after a burst: the HAL gives input back and the controllers reconnect
	static constexpr double k_recent = 60.0; //!< a controller off for longer is off, not in pairing mode
	int slots = 2;

	struct Seen
	{
		std::string id;
		bool connected;
	};

	//! Call every loop with the paired controllers; true: start a burst now.
	bool Update(double now, const std::vector<Seen> &ctls, bool windowOpen, bool burstRunning)
	{
		const bool quiet = burstRunning || now - lastBurstEnd < k_settle; // drops now are the burst's own
		std::map<std::string, bool> cur;
		for (auto &c : ctls) {
			cur[c.id] = c.connected;
			auto it = prev.find(c.id);
			if (c.connected)
				dropAt.erase(c.id);
			else if (it != prev.end() && it->second && !quiet)
				dropAt[c.id] = now;
		}
		prev = cur;
		if (!windowOpen || quiet)
			return false;
		if (visit) {
			visit = false;
			bool missing = (int)ctls.size() < slots;
			for (auto &c : ctls)
				missing = missing || !c.connected;
			if (missing)
				return true;
		}
		for (auto &d : dropAt) {
			auto it = cur.find(d.first);
			if (it != cur.end() && !it->second && d.second > lookedUntil && now - d.second <= k_recent)
				return true;
		}
		return (int)ctls.size() < slots && now - lastBurstEnd >= k_retry;
	}
	//! The burst's helper ended (pass burstRunning = true to Update while it runs).
	void BurstEnded(double now) { lastBurstEnd = lookedUntil = now; }
	//! The user left the page (Steam's stop_pairing): the next window is a new visit.
	void UserLeft() { userLeft = true; }
	//! A new window. Only a new visit looks again for a drop already looked for: Steam also opens a new window each time
	//! one ends while its page stays open, and treating those as visits would let a burst's own drops start the next
	//! burst, over and over.
	void WindowStarted()
	{
		if (userLeft) {
			lookedUntil = -1e9;
			visit = true;
		}
		userLeft = false;
	}

private:
	std::map<std::string, bool> prev;
	std::map<std::string, double> dropAt; //!< when a controller that is off now dropped
	double lastBurstEnd = -1e9; //!< for k_settle and k_retry
	double lookedUntil = -1e9;  //!< drops before this were looked for during this visit
	bool userLeft = true; //!< so the first window is a visit
	bool visit = false;   //!< the window of a new visit: look once if a controller is missing
};

#endif
