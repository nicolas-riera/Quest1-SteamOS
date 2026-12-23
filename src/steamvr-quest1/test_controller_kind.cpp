// controller_kind.h: the hand's controller from fakelogd's list, and what SteamVR is told of each, left and right.
#include "controller_kind.h"

#include <cassert>
#include <cstring>

using namespace q1kind;

int main()
{
	const std::string mixed = "0123456789abcdef 1 1 4\nfedcba9876543210 2 1 2\n"; // Quest 2 left, Quest 1 right
	assert(HandType(mixed, 0) == JEDI && HandType(mixed, 1) == LCON);
	const std::string other = "0123456789abcdef 2 0 4\nfedcba9876543210 1 1 2\n"; // the other way round
	assert(HandType(other, 0) == LCON && HandType(other, 1) == JEDI);
	// two paired for one hand, whichever comes first: the connected one (worn, 2026-12-23)
	for (int h = 0; h < 2; h++) {
		const std::string s = h ? " 2 " : " 1 ", o = h ? " 1 " : " 2 ";
		assert(HandType("aa" + s + "0 4\nbb" + s + "1 2\ncc" + o + "1 4\n", h) == LCON);
		assert(HandType("aa" + s + "1 4\nbb" + s + "0 2\ncc" + o + "1 2\n", h) == JEDI);
		assert(HandType("aa" + s + "0 4\nbb" + s + "0 2\n", h) == UNKNOWN); // both off: as it was
		assert(HandType("aa" + s + "0 4\nbb" + s + "0 4\n", h) == JEDI);
	}
	// the Touch controller made up for a WMR one (q1vtouch_model.h), a Quest 1 one to Meta's service, is not the user's
	assert(HandType("51574d5200000001 1 1 2\naa 1 0 4\n", 0) == JEDI && HandType("51574d5200000002 2 1 2\n", 1) == UNKNOWN);
	assert(q1vtouch_tracked(Q1VTOUCH_ID(0)) == 1 && q1vtouch_tracked(0x59aa) == 0 && q1vtouch_tracked(0) == -1);

	// no controller on a hand, a list without types (a fakelogd of before), a type not known
	assert(HandType("", 0) == UNKNOWN && HandType("0123456789abcdef 1 1 4\n", 1) == UNKNOWN);
	assert(HandType("0123456789abcdef 1 1\n", 0) == UNKNOWN);
	assert(HandType("0123456789abcdef 1 1 6\n", 0) == UNKNOWN);
	// without the last newline, and a type must come from its own line
	assert(HandType("0123456789abcdef 2 1 4", 1) == JEDI);
	assert(HandType("0123456789abcdef 1 1\n4\n", 0) == UNKNOWN);

	// the kind goes with the place: a button on the hand's other controller, both ways (worn, 2026-12-23)
	assert(TypeOfTracked(4000) == LCON && TypeOfTracked(7001) == JEDI && TypeOfTracked(0) == UNKNOWN);
	for (int from = LCON; from <= JEDI; from += JEDI - LCON) {
		const int to = LCON + JEDI - from;
		Shown s;
		s.type = from;
		// the list says the new one at once, the old one is still tracked: nothing changes
		assert(!s.Step(10.0, from, to) && s.type == from && s.Drawn(10.0));
		// between the two: the one to come, before it has a place; then drawn once SteamVR has its model
		assert(s.Step(10.5, UNKNOWN, to) && s.type == to && !s.Drawn(10.6));
		assert(!s.Step(10.7, to, to) && !s.Drawn(10.7) && s.Drawn(10.76));
		// no gap seen, or a list that comes late: with the place, and never drawn as the other
		s.type = from;
		assert(!s.Step(20.0, UNKNOWN, from) && s.Step(20.1, to, from) && s.type == to && !s.Drawn(20.2) && s.Drawn(20.4));
		// none tracked, none listed: as it was
		assert(!s.Step(30.0, UNKNOWN, UNKNOWN) && s.type == to && s.Drawn(30.0));
	}

	for (int left = 0; left < 2; left++)
		for (int q2 = 0; q2 < 2; q2++) {
			assert(strstr(ModelNumber(q2, left), left ? "Left" : "Right"));
			assert(strstr(RenderModel(q2, left), left ? "_left" : "_right"));
			assert((strstr(RenderModel(q2, left), "quest2") != nullptr) == (q2 != 0));
		}
	assert(LeftTip(false).rotX == -39.4 && LeftTip(true).rotX == -37.4);

	// a Quest 3 controller (device type 11), left and right, beside the others
	const std::string q3 = "0123456789abcdef 1 1 11\nfedcba9876543210 2 1 11\n";
	assert(HandType(q3, 0) == TOUCHPLUS && HandType(q3, 1) == TOUCHPLUS);
	assert(HandType("aa 1 0 11\nbb 1 1 2\n", 0) == LCON && HandType("aa 2 1 11\nbb 2 0 4\n", 1) == TOUCHPLUS);
	assert(HandType("aa 1 0 11\nbb 1 0 4\n", 0) == UNKNOWN); // both off, of two kinds
	assert(KindOf(TOUCHPLUS) == QUEST3 && KindOf(JEDI) == QUEST2 && KindOf(LCON) == QUEST1 && KindOf(UNKNOWN) == QUEST1);
	for (int left = 0; left < 2; left++) {
		assert(strstr(ModelNumber(QUEST3, left), left ? "Left" : "Right") && strstr(ModelNumber(QUEST3, left), "Quest 3"));
		assert(!strcmp(RenderModel(QUEST3, left), left ? "oculus_quest_plus_controller_left" : "oculus_quest_plus_controller_right"));
		// the bool forms give what they gave
		for (int q2 = 0; q2 < 2; q2++) {
			assert(!strcmp(ModelNumber(q2 != 0, left), ModelNumber(q2 ? QUEST2 : QUEST1, left)));
			assert(!strcmp(RenderModel(q2 != 0, left), RenderModel(q2 ? QUEST2 : QUEST1, left)));
		}
	}
	const Tip t3 = LeftTip(QUEST3), t2 = LeftTip(QUEST2);
	assert(t3.rotX == t2.rotX && t3.x == t2.x && t3.y == t2.y && t3.z == t2.z && LeftTip(QUEST1).rotX == -39.4);
	puts("controller_kind: ok");
	return 0;
}
