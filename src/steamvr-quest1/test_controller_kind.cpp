// controller_kind.h: the hand's controller from fakelogd's list, and what SteamVR is told of each, left and right.
#include "controller_kind.h"

#include <cassert>

using namespace q1kind;

int main()
{
	const std::string mixed = "0123456789abcdef 1 1 4\nfedcba9876543210 2 1 2\n"; // Quest 2 left, Quest 1 right
	assert(HandType(mixed, 0) == JEDI && HandType(mixed, 1) == LCON);
	const std::string other = "0123456789abcdef 2 0 4\nfedcba9876543210 1 1 2\n"; // the other way round
	assert(HandType(other, 0) == LCON && HandType(other, 1) == JEDI);
	// no controller on a hand, a list without types (a fakelogd of before), a type not known
	assert(HandType("", 0) == UNKNOWN && HandType("0123456789abcdef 1 1 4\n", 1) == UNKNOWN);
	assert(HandType("0123456789abcdef 1 1\n", 0) == UNKNOWN);
	assert(HandType("0123456789abcdef 1 1 6\n", 0) == UNKNOWN);
	// without the last newline, and a type must come from its own line
	assert(HandType("0123456789abcdef 2 1 4", 1) == JEDI);
	assert(HandType("0123456789abcdef 1 1\n4\n", 0) == UNKNOWN);

	for (int left = 0; left < 2; left++)
		for (int q2 = 0; q2 < 2; q2++) {
			assert(strstr(ModelNumber(q2, left), left ? "Left" : "Right"));
			assert(strstr(RenderModel(q2, left), left ? "_left" : "_right"));
			assert((strstr(RenderModel(q2, left), "quest2") != nullptr) == (q2 != 0));
		}
	assert(LeftTip(false).rotX == -39.4 && LeftTip(true).rotX == -37.4);
	puts("controller_kind: ok");
	return 0;
}
