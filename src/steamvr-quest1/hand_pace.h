// hand_pace.h: when the driver's loop runs in the hands mode: at its own rate, and at once on a new hand sample
// (src/q1track/q1hands_wake.h). An update made for a sample takes the place of the next one when that is close, and the own
// rate is a little lower than the controllers' 90 a second (but over the display's 72), so that the loop runs as often as
// before: 88 times a second with 21 samples a second in the hand simulator, which runs this too. Standard C++ only.
#pragma once

#include <algorithm>

namespace q1hand {

struct HandPace
{
	static constexpr double kClose = 0.4; //!< of a period: the next update that close to a sample's is skipped
	static constexpr double kPeriod = 1 / 76.0; //!< s
	double due = 0; //!< the next update without a sample (s, monotonic)

	//! An update starts now, `woken` by a sample or due.
	void Ran(double now, bool woken)
	{
		if (woken && due - now > kClose * kPeriod)
			return; // the next one stays where it was
		due = std::max(due, now - kPeriod) + kPeriod;
		due = std::min(due, now + 2 * kPeriod);
	}
};

} // namespace q1hand
