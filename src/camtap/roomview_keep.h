// The last camera picture offered to vrcompositor again while the next one is late (q1-ptprovider), so that the room view never goes black.
//
// vrcompositor (2.19.3, read in its disassembly 2026-12-25; docs/passthrough.md, "Black for a late picture") draws the room view only while it took a
// picture within the last 0.2 s: past that, at its next frame, it draws nothing at all (0x1777a8: black, what the room replaces is gone already) and
// forgets when the room view appeared, so the next picture comes in with the fade of an opening, 0.25 s (0x176830). With the GPU full a picture comes
// that late now and then: "when the passthrough lags, black flash" (user, worn, 2026-12-25).
//
// It counts from when it TOOK a picture, not from when the cameras took it. So once a picture has been with it for kAgainNs, its record is marked ready
// again: vrcompositor takes the same one at its next frame, with the same capture pose, and re-projects it to the head's pose of that frame as
// before. Nothing is copied or drawn, and nothing happens while the pictures come in time.
//
// The records' states: 0 free, 1 ready (ours), 2 taken (vrcompositor's: it sets the one it shows to 2, and the older ones to 0 once the GPU has done with
// them). No SteamVR in here: test_roomview_keep.cpp plays its part.
#pragma once

#include <cstdint>
#include <mutex>

namespace roomview
{
//! How long a picture is vrcompositor's before it is offered again. The cameras' come every 20 to 40 ms; with the look every kLookNs, one of vrcompositor's
//! frames finds a picture at most 60 ms, a look and a frame of its own after the last: under its 0.2 s whatever its rate (one slower than that takes one at each).
constexpr int64_t kAgainNs = 60000000;
constexpr int64_t kLookNs = 15000000;

//! The one record per camera that holds the newest picture. Used by the frames' thread and by the one that offers again, which must not wait for a
//! picture being drawn: the lock is held for a few loads and stores.
class Keep
{
public:
	//! state: record k's of camera c
	using StateFn = uint32_t *(*)(void *ctx, int c, int k);
	Keep(StateFn state, void *ctx) : m_state(state), m_ctx(ctx) {}

	enum Seen { Nothing, Taken, Freed };
	//! What vrcompositor did with the newest picture. Freed: it sets every record to 0 as its room view starts.
	Seen Look()
	{
		std::lock_guard<std::mutex> l(m_lock);
		Seen seen = Nothing;
		for (int c = 0; c < 2; c++) {
			if (m_newest[c] < 0)
				continue;
			const uint32_t s = Load(c, m_newest[c]);
			if (s == 0)
				m_newest[c] = -1, seen = Freed;
			else if (s == 2 && seen == Nothing)
				seen = Taken;
		}
		return seen;
	}

	//! A record of each camera to draw the next picture into: a free one from `from` on, else the newest picture's if vrcompositor never took it. false: none
	//! for one of them, and nothing is changed (freeing the other's left that eye without a picture, and the view froze).
	bool Targets(const int from[2], int n, int target[2])
	{
		std::lock_guard<std::mutex> l(m_lock);
		bool reclaimed[2] = {};
		for (int c = 0; c < 2; c++) {
			target[c] = -1;
			for (int i = 0; i < n && target[c] < 0; i++)
				if ((from[c] + i) % n != m_newest[c] && Load(c, (from[c] + i) % n) == 0)
					target[c] = (from[c] + i) % n;
			// (offered again, it is on the panels: not to be drawn over)
			if (target[c] < 0 && m_newest[c] >= 0 && !m_again[c] && Swap(c, m_newest[c], 1, 0))
				target[c] = m_newest[c], reclaimed[c] = true;
		}
		const bool both = target[0] >= 0 && target[1] >= 0;
		for (int c = 0; c < 2; c++)
			if (reclaimed[c] && both)
				m_newest[c] = -1;
			else if (reclaimed[c])
				__atomic_store_n(m_state(m_ctx, c, m_newest[c]), 1u, __ATOMIC_RELEASE);
		return both;
	}

	//! The picture in record k of camera c is ready. true: vrcompositor had taken the one before.
	bool Publish(int c, int k)
	{
		std::lock_guard<std::mutex> l(m_lock);
		__atomic_store_n(m_state(m_ctx, c, k), 1u, __ATOMIC_RELEASE);
		const int old = m_newest[c];
		// The one before is stale: freed, unless vrcompositor took it meanwhile. Offered again, vrcompositor still shows it: back to "taken", and it
		// frees it itself.
		const bool taken = old >= 0 && old != k && !Swap(c, old, 1, m_again[c] ? 2 : 0);
		m_newest[c] = k, m_again[c] = false, m_takenNs = 0;
		return taken;
	}

	//! Every kLookNs, while the room view's data is enabled. true: the last picture was offered again.
	bool Again(int64_t now)
	{
		std::lock_guard<std::mutex> l(m_lock);
		const int64_t before = m_lookedNs ? m_lookedNs : now;
		m_lookedNs = now;
		if (m_newest[0] < 0 || m_newest[1] < 0 || Load(0, m_newest[0]) != 2 || Load(1, m_newest[1]) != 2) {
			m_takenNs = 0; // not taken yet, or free
			return false;
		}
		if (!m_takenNs)
			m_takenNs = before; // at the earliest
		if (now - m_takenNs < kAgainNs)
			return false;
		m_takenNs = 0;
		for (int c = 0; c < 2; c++)
			m_again[c] |= Swap(c, m_newest[c], 2, 1);
		return true;
	}

private:
	uint32_t Load(int c, int k) { return __atomic_load_n(m_state(m_ctx, c, k), __ATOMIC_ACQUIRE); }
	bool Swap(int c, int k, uint32_t is, uint32_t to)
	{
		return __atomic_compare_exchange_n(m_state(m_ctx, c, k), &is, to, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
	}

	StateFn m_state;
	void *m_ctx;
	std::mutex m_lock;
	int m_newest[2] = {-1, -1};   //!< -1: none
	bool m_again[2] = {};         //!< it was offered again: vrcompositor shows it, whatever its state says
	int64_t m_takenNs = 0;        //!< since when vrcompositor may have both (0: it does not)
	int64_t m_lookedNs = 0;       //!< the last Again
};
} // namespace roomview
